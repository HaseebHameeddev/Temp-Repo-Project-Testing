/* Shared client and room tables. One mutex protects all of it, so every
 * member of a room sees messages in the same order. */
#define _GNU_SOURCE
#include "server.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
    char name[NAME_LEN + 1];
    int  members;                  /* 0 means the slot is free */
} room_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static client_t clients[MAX_CLIENTS];   /* fixed size: memory stays flat */
static room_t   rooms[MAX_ROOMS];

void log_err(const char *what, int err)
{
    (void)fprintf(stderr, "chatcore: %s: %s\n", what, strerror(err));
}

void state_lock(void)
{
    int rc = pthread_mutex_lock(&lock);
    if (rc != 0) { log_err("pthread_mutex_lock", rc); abort(); }
}

void state_unlock(void)
{
    int rc = pthread_mutex_unlock(&lock);
    if (rc != 0) { log_err("pthread_mutex_unlock", rc); abort(); }
}

void state_init(void)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
        clients[i].fd = -1;
}

client_t *client_add(int fd, int epfd)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        client_t *c = &clients[i];
        if (c->fd != -1)
            continue;
        c->fd = fd;
        c->epfd = epfd;
        c->dead = 0;
        c->room = -1;
        c->nick[0] = '\0';
        c->in_len = 0;
        c->discarding = 0;
        c->out_len = 0;
        return c;
    }
    return NULL;
}

/* Never close() here: only the owner thread may close. shutdown() makes
 * the owner's epoll_wait report the socket so that it can clean up. */
void client_kill(client_t *c)
{
    if (c->dead)
        return;
    c->dead = 1;
    if (shutdown(c->fd, SHUT_RDWR) == -1 && errno != ENOTCONN)
        log_err("shutdown", errno);
}

static void watch(client_t *c, int want_write)
{
    struct epoll_event ev = {0};
    ev.events = EPOLLIN | (want_write ? EPOLLOUT : 0);
    ev.data.ptr = c;
    if (epoll_ctl(c->epfd, EPOLL_CTL_MOD, c->fd, &ev) == -1) {
        log_err("epoll_ctl(MOD)", errno);
        client_kill(c);
    }
}

/* Non-blocking: sends what the kernel accepts and keeps the rest. */
void client_flush(client_t *c)
{
    size_t off = 0;
    while (!c->dead && off < c->out_len) {
        ssize_t n = send(c->fd, c->out + off, c->out_len - off, MSG_NOSIGNAL);
        if (n >= 0) {
            off += (size_t)n;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else if (errno != EINTR) {
            client_kill(c);        /* EPIPE, ECONNRESET, ... */
        }
    }
    if (c->dead)
        return;
    memmove(c->out, c->out + off, c->out_len - off);
    c->out_len -= off;
    watch(c, c->out_len > 0);
}

void client_send(client_t *c, const char *fmt, ...)
{
    char msg[LINE_MAX_ + 2 * NAME_LEN + 32];
    va_list ap;

    if (c->dead)
        return;
    va_start(ap, fmt);
    int n = vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof msg)
        return;
    if ((size_t)n > OUT_CAP - c->out_len) {   /* reader is too slow */
        client_kill(c);
        return;
    }
    memcpy(c->out + c->out_len, msg, (size_t)n);
    c->out_len += (size_t)n;
    client_flush(c);
}

static void broadcast(int room, const char *fmt, const char *a, const char *b)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].fd != -1 && clients[i].room == room)
            client_send(&clients[i], fmt, rooms[room].name, a, b);
}

static void leave_room(client_t *c)
{
    int r = c->room;
    if (r == -1)
        return;
    c->room = -1;
    rooms[r].members--;
    if (rooms[r].members > 0)
        broadcast(r, "EVENT LEAVE %s %s%s\n", c->nick, "");
}

void client_remove(client_t *c)
{
    leave_room(c);
    if (close(c->fd) == -1)        /* also removes it from epoll */
        log_err("close(client)", errno);
    c->fd = -1;
}

static int valid_name(const char *s)
{
    size_t n = strlen(s);
    if (n == 0 || n > NAME_LEN)
        return 0;
    return strspn(s, "abcdefghijklmnopqrstuvwxyz"
                     "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == n;
}

static client_t *find_nick(const char *nick)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].fd != -1 && !clients[i].dead &&
            strcmp(clients[i].nick, nick) == 0)
            return &clients[i];
    return NULL;
}

static void cmd_nick(client_t *c, const char *arg)
{
    if (c->nick[0] != '\0') { client_send(c, "ERR nick already set\n"); return; }
    if (!valid_name(arg))   { client_send(c, "ERR invalid nick\n");     return; }
    if (find_nick(arg))     { client_send(c, "ERR nick in use\n");      return; }
    memcpy(c->nick, arg, strlen(arg) + 1);
    client_send(c, "OK nick %s\n", c->nick);
}

static void cmd_join(client_t *c, const char *arg)
{
    int found = -1, empty = -1;

    if (!valid_name(arg)) { client_send(c, "ERR invalid room\n"); return; }
    if (c->room != -1 && strcmp(rooms[c->room].name, arg) == 0) {
        client_send(c, "ERR already in room\n");
        return;
    }
    leave_room(c);
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (rooms[i].members > 0 && strcmp(rooms[i].name, arg) == 0)
            found = i;
        else if (rooms[i].members == 0 && empty == -1)
            empty = i;
    }
    if (found == -1) {
        if (empty == -1) { client_send(c, "ERR too many rooms\n"); return; }
        found = empty;
        memcpy(rooms[found].name, arg, strlen(arg) + 1);
    }
    rooms[found].members++;
    c->room = found;
    broadcast(found, "EVENT JOIN %s %s%s\n", c->nick, "");
}

void handle_line(client_t *c, char *line)
{
    char *arg = strchr(line, ' ');
    if (arg)
        *arg++ = '\0';
    else
        arg = line + strlen(line);       /* empty string, never NULL */

    if (strcmp(line, "QUIT") == 0) {
        client_send(c, "OK bye\n");
        client_kill(c);
    } else if (strcmp(line, "NICK") == 0) {
        cmd_nick(c, arg);
    } else if (c->nick[0] == '\0') {
        client_send(c, "ERR set NICK first\n");
    } else if (strcmp(line, "JOIN") == 0) {
        cmd_join(c, arg);
    } else if (strcmp(line, "LEAVE") == 0) {
        if (c->room == -1) { client_send(c, "ERR not in a room\n"); return; }
        leave_room(c);
        client_send(c, "OK left\n");
    } else if (strcmp(line, "MSG") == 0) {
        if (c->room == -1)     client_send(c, "ERR not in a room\n");
        else if (*arg == '\0') client_send(c, "ERR empty message\n");
        else broadcast(c->room, "MSG %s %s %s\n", c->nick, arg);
    } else if (strcmp(line, "DM") == 0) {
        char *text = strchr(arg, ' ');
        if (!text || text[1] == '\0') {
            client_send(c, "ERR usage: DM nick text\n");
            return;
        }
        *text++ = '\0';
        client_t *to = *arg ? find_nick(arg) : NULL;
        if (!to) { client_send(c, "ERR no such user\n"); return; }
        client_send(to, "DM %s %s\n", c->nick, text);
        client_send(c, "OK sent\n");
    } else if (strcmp(line, "ROOMS") == 0) {
        for (int i = 0; i < MAX_ROOMS; i++)
            if (rooms[i].members > 0)
                client_send(c, "ROOM %s %d\n", rooms[i].name, rooms[i].members);
        client_send(c, "OK end\n");
    } else if (strcmp(line, "WHO") == 0) {
        if (c->room == -1) { client_send(c, "ERR not in a room\n"); return; }
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (clients[i].fd != -1 && clients[i].room == c->room)
                client_send(c, "USER %s\n", clients[i].nick);
        client_send(c, "OK end\n");
    } else {
        client_send(c, "ERR unknown command\n");
    }
}

/* Used at shutdown only: close sockets without sending LEAVE events. */
void client_close_all(void)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].fd == -1)
            continue;
        if (close(clients[i].fd) == -1)
            log_err("close(client)", errno);
        clients[i].fd = -1;
    }
}
