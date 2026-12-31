/* ChatCore: main thread accepts connections, worker threads serve them. */
#define _GNU_SOURCE
#include "server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <unistd.h>

#define WORKERS 4
#define EVENTS  64

typedef struct {
    pthread_t tid;
    int       epfd;
} worker_t;

static int stop_fd = -1;           /* eventfd that wakes all workers */

static void xclose(int fd)
{
    if (fd >= 0 && close(fd) == -1)
        log_err("close", errno);
}

static int watch_fd(int epfd, int fd, void *ptr)
{
    struct epoll_event ev = {0};
    ev.events = EPOLLIN;
    ev.data.ptr = ptr;
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) == -1) {
        log_err("epoll_ctl(ADD)", errno);
        return -1;
    }
    return 0;
}

/* Split received bytes into lines. Lock is held by the caller. */
static void feed(client_t *c, const char *data, size_t n)
{
    for (size_t i = 0; i < n && !c->dead; i++) {
        unsigned char ch = (unsigned char)data[i];
        if (ch == '\n') {
            if (c->discarding) {
                c->discarding = 0;
                client_send(c, "ERR invalid or too long line\n");
            } else {
                if (c->in_len > 0 && c->in[c->in_len - 1] == '\r')
                    c->in_len--;
                c->in[c->in_len] = '\0';
                if (c->in_len == 0)
                    client_send(c, "ERR empty command\n");
                else
                    handle_line(c, c->in);
            }
            c->in_len = 0;
        } else if (!c->discarding) {
            int bad = (ch < 32 && ch != '\t' && ch != '\r') || ch == 127;
            if (bad || c->in_len >= LINE_MAX_ - 1)
                c->discarding = 1;
            else
                c->in[c->in_len++] = (char)ch;
        }
    }
}

static void serve(client_t *c, uint32_t events)
{
    char buf[1024];
    ssize_t n = -1;
    int err = EAGAIN;

    if (events & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
        n = recv(c->fd, buf, sizeof buf, 0);
        err = errno;
    }

    state_lock();
    if (n > 0)
        feed(c, buf, (size_t)n);
    else if (n == 0 || (err != EAGAIN && err != EWOULDBLOCK && err != EINTR))
        c->dead = 1;               /* peer closed or connection error */

    if (!c->dead && (events & EPOLLOUT))
        client_flush(c);
    if (c->dead)
        client_remove(c);
    state_unlock();
}

static void *worker_main(void *arg)
{
    worker_t *w = arg;
    struct epoll_event ev[EVENTS];

    for (;;) {
        int n = epoll_wait(w->epfd, ev, EVENTS, -1);
        if (n == -1) {
            if (errno == EINTR)
                continue;
            log_err("epoll_wait(worker)", errno);
            exit(EXIT_FAILURE);
        }
        for (int i = 0; i < n; i++) {
            if (ev[i].data.ptr == NULL)    /* stop_fd */
                return NULL;
            serve(ev[i].data.ptr, ev[i].events);
        }
    }
}

static int make_listener(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd == -1) { log_err("socket", errno); return -1; }

    int yes = 1;
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    /* localhost only: the web backend is the only intended client */
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) == -1)
        log_err("setsockopt", errno);
    else if (bind(fd, (struct sockaddr *)&addr, sizeof addr) == -1)
        log_err("bind", errno);
    else if (listen(fd, SOMAXCONN) == -1)
        log_err("listen", errno);
    else
        return fd;
    xclose(fd);
    return -1;
}

static void accept_clients(int lfd, int *spare, worker_t *w, unsigned *next)
{
    for (;;) {
        int fd = accept4(lfd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd == -1) {
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            if ((errno == EMFILE || errno == ENFILE) && *spare >= 0) {
                /* free the spare fd to reject the client, avoiding a busy loop */
                xclose(*spare);
                fd = accept(lfd, NULL, NULL);
                if (fd == -1)
                    log_err("accept(reject)", errno);
                xclose(fd);
                *spare = open("/dev/null", O_RDONLY | O_CLOEXEC);
                if (*spare == -1)
                    log_err("open(/dev/null)", errno);
                return;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                log_err("accept4", errno);
            return;
        }
        worker_t *to = &w[(*next)++ % WORKERS];
        state_lock();
        client_t *c = client_add(fd, to->epfd);
        if (!c) {
            static const char full[] = "ERR server full\n";
            if (send(fd, full, sizeof full - 1, MSG_NOSIGNAL) == -1)
                log_err("send(full)", errno);
            xclose(fd);
        } else if (watch_fd(to->epfd, fd, c) == -1) {
            client_remove(c);
        }
        state_unlock();
    }
}

static int parse_port(const char *s, uint16_t *port)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < 1 || v > 65535)
        return -1;
    *port = (uint16_t)v;
    return 0;
}

int main(int argc, char **argv)
{
    uint16_t port = 5555;
    worker_t w[WORKERS];
    int started = 0, status = EXIT_FAILURE;
    int lfd = -1, sfd = -1, mfd = -1, spare = -1;
    unsigned next = 0;
    sigset_t set;

    if (argc > 2 || (argc == 2 && parse_port(argv[1], &port) == -1)) {
        (void)fprintf(stderr, "usage: %s [port 1-65535]\n", argv[0]);
        return EXIT_FAILURE;
    }
    for (int i = 0; i < WORKERS; i++)
        w[i].epfd = -1;
    state_init();

    /* Block signals before creating threads; read them through signalfd. */
    if (sigemptyset(&set) == -1 || sigaddset(&set, SIGINT) == -1 ||
        sigaddset(&set, SIGTERM) == -1) {
        log_err("sigset", errno);
        return EXIT_FAILURE;
    }
    int rc = pthread_sigmask(SIG_BLOCK, &set, NULL);
    if (rc != 0) { log_err("pthread_sigmask", rc); return EXIT_FAILURE; }
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        log_err("signal", errno);
        return EXIT_FAILURE;
    }

    if ((lfd = make_listener(port)) == -1) goto out;
    if ((sfd = signalfd(-1, &set, SFD_CLOEXEC)) == -1) {
        log_err("signalfd", errno); goto out;
    }
    if ((stop_fd = eventfd(0, EFD_CLOEXEC)) == -1) {
        log_err("eventfd", errno); goto out;
    }
    if ((mfd = epoll_create1(EPOLL_CLOEXEC)) == -1) {
        log_err("epoll_create1", errno); goto out;
    }
    if ((spare = open("/dev/null", O_RDONLY | O_CLOEXEC)) == -1) {
        log_err("open(/dev/null)", errno); goto out;
    }
    if (watch_fd(mfd, lfd, &lfd) == -1 || watch_fd(mfd, sfd, &sfd) == -1)
        goto out;

    for (; started < WORKERS; started++) {
        worker_t *t = &w[started];
        if ((t->epfd = epoll_create1(EPOLL_CLOEXEC)) == -1) {
            log_err("epoll_create1", errno); goto out;
        }
        if (watch_fd(t->epfd, stop_fd, NULL) == -1)
            goto out;
        if ((rc = pthread_create(&t->tid, NULL, worker_main, t)) != 0) {
            log_err("pthread_create", rc); goto out;
        }
    }

    if (printf("chatcore listening on 127.0.0.1:%u\n", port) < 0 ||
        fflush(stdout) == EOF)
        log_err("stdout", errno);

    for (int running = 1; running;) {
        struct epoll_event ev[2];
        int n = epoll_wait(mfd, ev, 2, -1);
        if (n == -1) {
            if (errno == EINTR)
                continue;
            log_err("epoll_wait", errno);
            goto out;
        }
        for (int i = 0; i < n; i++) {
            if (ev[i].data.ptr == &sfd)
                running = 0;
            else
                accept_clients(lfd, &spare, w, &next);
        }
    }
    status = EXIT_SUCCESS;

out:
    if (started > 0) {
        uint64_t one = 1;
        if (write(stop_fd, &one, sizeof one) != (ssize_t)sizeof one) {
            log_err("write(eventfd)", errno);
            exit(EXIT_FAILURE);
        }
        for (int i = 0; i < started; i++)
            if ((rc = pthread_join(w[i].tid, NULL)) != 0)
                log_err("pthread_join", rc);
    }
    /* all workers are gone: safe to close every remaining client */
    state_lock();
    client_close_all();
    state_unlock();
    for (int i = 0; i < WORKERS; i++)
        xclose(w[i].epfd);
    xclose(spare);
    xclose(mfd);
    xclose(stop_fd);
    xclose(sfd);
    xclose(lfd);
    return status;
}
