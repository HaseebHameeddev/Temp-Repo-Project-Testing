/*
 * rooms.c - shared room table protected by locks (Sprint 1, Part 3)
 *
 * Lock design:
 *   table_lock (mutex)  : protects the rooms[] table (create / lookup)
 *   room->lock (rwlock) : protects one room's member list
 *                         read lock  -> broadcast (many readers at once)
 *                         write lock -> join / leave
 *   Lock ORDER is always: table_lock -> room lock (never the reverse),
 *   so deadlock cannot happen.
 *   send() is never called while a lock is held (snapshot first).
 *
 * Build with -DNO_LOCKS to disable all locking (demo of race conditions).
 */
#define _GNU_SOURCE
#include "rooms.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>

#ifdef NO_LOCKS
#  include <unistd.h>
/* Demo only: yield inside the critical section so the race is reliably visible */
#  define RACE_WINDOW()    usleep(50)
#  define MUTEX_LOCK(m)    ((void)(m))
#  define MUTEX_UNLOCK(m)  ((void)0)
#  define RD_LOCK(l)       ((void)0)
#  define WR_LOCK(l)       ((void)0)
#  define RW_UNLOCK(l)     ((void)0)
#else
#  define RACE_WINDOW()    ((void)0)
#  define MUTEX_LOCK(m)    pthread_mutex_lock(m)
#  define MUTEX_UNLOCK(m)  pthread_mutex_unlock(m)
#  define RD_LOCK(l)       pthread_rwlock_rdlock(l)
#  define WR_LOCK(l)       pthread_rwlock_wrlock(l)
#  define RW_UNLOCK(l)     pthread_rwlock_unlock(l)
#endif

typedef struct {
    int  in_use;
    char name[ROOM_NAME_LEN];
    int  members[MAX_MEMBERS];
    int  count;
    pthread_rwlock_t lock;
} room_t;

static room_t rooms[MAX_ROOMS];
static pthread_mutex_t table_lock = PTHREAD_MUTEX_INITIALIZER;
static int initialised = 0;

static int valid_name(const char *name)
{
    return name && name[0] != '\0' && strlen(name) < ROOM_NAME_LEN;
}

int rooms_init(void)
{
    if (initialised) return ROOM_OK;
    for (int i = 0; i < MAX_ROOMS; i++) {
        rooms[i].in_use = 0;
        rooms[i].count  = 0;
        int rc = pthread_rwlock_init(&rooms[i].lock, NULL);
        if (rc != 0) {
            fprintf(stderr, "rooms_init: rwlock_init: %s\n", strerror(rc));
            for (int j = 0; j < i; j++) pthread_rwlock_destroy(&rooms[j].lock);
            return ROOM_ERR_INVALID;
        }
    }
    initialised = 1;
    return ROOM_OK;
}

void rooms_destroy(void)
{
    if (!initialised) return;
    for (int i = 0; i < MAX_ROOMS; i++) pthread_rwlock_destroy(&rooms[i].lock);
    initialised = 0;
}

/* Caller must hold table_lock. */
static room_t *find_room_locked(const char *name)
{
    for (int i = 0; i < MAX_ROOMS; i++)
        if (rooms[i].in_use && strcmp(rooms[i].name, name) == 0)
            return &rooms[i];
    return NULL;
}

/* Caller must hold table_lock. */
static room_t *create_room_locked(const char *name)
{
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (!rooms[i].in_use) {
            rooms[i].in_use = 1;
            rooms[i].count  = 0;
            strncpy(rooms[i].name, name, ROOM_NAME_LEN - 1);
            rooms[i].name[ROOM_NAME_LEN - 1] = '\0';
            return &rooms[i];
        }
    }
    return NULL;
}

int room_join(const char *name, int fd)
{
    if (!valid_name(name) || fd < 0) return ROOM_ERR_INVALID;
    if (!initialised) return ROOM_ERR_INVALID;

    MUTEX_LOCK(&table_lock);
    room_t *r = find_room_locked(name);
    if (!r) r = create_room_locked(name);
    if (!r) { MUTEX_UNLOCK(&table_lock); return ROOM_ERR_FULL; }

    /* lock order: table_lock -> room lock */
    WR_LOCK(&r->lock);
    MUTEX_UNLOCK(&table_lock);

    int rc = ROOM_OK;
    for (int i = 0; i < r->count; i++)
        if (r->members[i] == fd) { rc = ROOM_ERR_EXISTS; break; }
    if (rc == ROOM_OK) {
        if (r->count >= MAX_MEMBERS) rc = ROOM_ERR_FULL;
        else {
            int pos = r->count;
            RACE_WINDOW();
            r->members[pos] = fd;
            r->count = pos + 1;
        }
    }
    RW_UNLOCK(&r->lock);
    return rc;
}

/* Remove fd from r; caller holds r's write lock. Returns 1 if removed. */
static int remove_member_locked(room_t *r, int fd)
{
    for (int i = 0; i < r->count; i++) {
        if (r->members[i] == fd) {
            int last = r->count - 1;
            RACE_WINDOW();
            r->members[i] = r->members[last];  /* swap with last */
            r->count = last;
            return 1;
        }
    }
    return 0;
}

int room_leave(const char *name, int fd)
{
    if (!valid_name(name) || fd < 0) return ROOM_ERR_INVALID;
    if (!initialised) return ROOM_ERR_INVALID;

    MUTEX_LOCK(&table_lock);
    room_t *r = find_room_locked(name);
    if (!r) { MUTEX_UNLOCK(&table_lock); return ROOM_ERR_NOTFOUND; }
    WR_LOCK(&r->lock);
    MUTEX_UNLOCK(&table_lock);

    int removed = remove_member_locked(r, fd);
    RW_UNLOCK(&r->lock);
    return removed ? ROOM_OK : ROOM_ERR_NOTFOUND;
}

void room_leave_all(int fd)
{
    if (fd < 0 || !initialised) return;
    for (int i = 0; i < MAX_ROOMS; i++) {
        MUTEX_LOCK(&table_lock);
        room_t *r = rooms[i].in_use ? &rooms[i] : NULL;
        if (!r) { MUTEX_UNLOCK(&table_lock); continue; }
        WR_LOCK(&r->lock);
        MUTEX_UNLOCK(&table_lock);
        remove_member_locked(r, fd);
        RW_UNLOCK(&r->lock);
    }
}

int room_count(const char *name)
{
    if (!valid_name(name)) return ROOM_ERR_INVALID;
    if (!initialised) return ROOM_ERR_INVALID;

    MUTEX_LOCK(&table_lock);
    room_t *r = find_room_locked(name);
    if (!r) { MUTEX_UNLOCK(&table_lock); return ROOM_ERR_NOTFOUND; }
    RD_LOCK(&r->lock);
    MUTEX_UNLOCK(&table_lock);
    int n = r->count;
    RW_UNLOCK(&r->lock);
    return n;
}

int room_broadcast(const char *name, int from_fd, const char *msg, size_t len)
{
    if (!valid_name(name) || !msg || len == 0) return ROOM_ERR_INVALID;
    if (!initialised) return ROOM_ERR_INVALID;

    MUTEX_LOCK(&table_lock);
    room_t *r = find_room_locked(name);
    if (!r) { MUTEX_UNLOCK(&table_lock); return ROOM_ERR_NOTFOUND; }
    RD_LOCK(&r->lock);
    MUTEX_UNLOCK(&table_lock);

    /* snapshot members under the read lock ... */
    int snap[MAX_MEMBERS];
    int n = r->count;
    memcpy(snap, r->members, (size_t)n * sizeof(int));
    RW_UNLOCK(&r->lock);

    /* ... and send OUTSIDE the lock so a slow client cannot block others */
    int sent = 0;
    for (int i = 0; i < n; i++) {
        if (snap[i] == from_fd) continue;
        ssize_t w = send(snap[i], msg, len, MSG_NOSIGNAL);
        if (w < 0) {
            fprintf(stderr, "room_broadcast: send(fd=%d): %s\n",
                    snap[i], strerror(errno));
            continue;               /* one bad client must not stop the rest */
        }
        sent++;
    }
    return sent;
}
