/* Stress test: 8 threads share ONE room ("lobby").
   Phase 1: every thread joins 20 unique fds      -> count must be 160
   Phase 2: every thread leaves its 20 fds        -> count must be 0
   Phase 3: churn (join+leave 1000x per thread)   -> count must be 0
   Without locks, updates are lost and the counts come out wrong. */
#define _GNU_SOURCE
#include "../rooms.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define THREADS 8
#define PER_THREAD 20
#define ROUNDS  1000

static void *join_worker(void *arg)
{
    int base = (int)(long)arg * 1000;       /* unique fake fds per thread */
    for (int i = 0; i < PER_THREAD; i++) room_join("lobby", base + i);
    return NULL;
}

static void *leave_worker(void *arg)
{
    int base = (int)(long)arg * 1000;
    for (int i = 0; i < PER_THREAD; i++) room_leave("lobby", base + i);
    return NULL;
}

static void *churn_worker(void *arg)
{
    int base = (int)(long)arg * 1000;
    for (int i = 0; i < ROUNDS; i++) {
        int fd = base + (i % PER_THREAD);
        room_join("lobby", fd);
        room_leave("lobby", fd);
    }
    return NULL;
}

static void run_threads(void *(*fn)(void *))
{
    pthread_t t[THREADS];
    for (long i = 0; i < THREADS; i++)
        assert(pthread_create(&t[i], NULL, fn, (void *)(i + 1)) == 0);
    for (int i = 0; i < THREADS; i++) pthread_join(t[i], NULL);
}

static void test_errors(void)
{
    assert(room_join(NULL, 5)  == ROOM_ERR_INVALID);
    assert(room_join("", 5)    == ROOM_ERR_INVALID);
    assert(room_join("x", -1)  == ROOM_ERR_INVALID);
    assert(room_leave("nope", 5) == ROOM_ERR_NOTFOUND);
    assert(room_broadcast("nope", 1, "hi", 2) == ROOM_ERR_NOTFOUND);
    assert(room_broadcast("x", 1, NULL, 0) == ROOM_ERR_INVALID);
    char big[64]; memset(big, 'a', 63); big[63] = '\0';
    assert(room_join(big, 5) == ROOM_ERR_INVALID);
    assert(room_join("dup", 7) == ROOM_OK);
    assert(room_join("dup", 7) == ROOM_ERR_EXISTS);
    room_leave("dup", 7);
    puts("error-handling tests: OK");
}

static void test_broadcast(void)
{
    int a[2], b[2], c[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, a) == 0);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, b) == 0);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, c) == 0);
    room_join("chat", a[0]); room_join("chat", b[0]); room_join("chat", c[0]);
    int sent = room_broadcast("chat", a[0], "hello", 5);
    assert(sent == 2);                       /* sender excluded */
    char buf[8] = {0};
    assert(read(b[1], buf, 5) == 5 && strcmp(buf, "hello") == 0);
    memset(buf, 0, sizeof buf);
    assert(read(c[1], buf, 5) == 5 && strcmp(buf, "hello") == 0);
    room_leave_all(a[0]); room_leave_all(b[0]); room_leave_all(c[0]);
    assert(room_count("chat") == 0);
    int fds[] = {a[0],a[1],b[0],b[1],c[0],c[1]};
    for (int i = 0; i < 6; i++) close(fds[i]);
    puts("broadcast tests: OK");
}

int main(void)
{
    int fail = 0;
    assert(rooms_init() == ROOM_OK);
    test_errors();
    test_broadcast();

    run_threads(join_worker);
    int n = room_count("lobby");
    printf("after joins : count = %d (expected %d)\n", n, THREADS * PER_THREAD);
    if (n != THREADS * PER_THREAD) fail = 1;

    run_threads(leave_worker);
    n = room_count("lobby");
    printf("after leaves: count = %d (expected 0)\n", n);
    if (n != 0) fail = 1;

    run_threads(churn_worker);
    n = room_count("lobby");
    printf("final lobby count = %d (expected 0)\n", n);
    if (n != 0) fail = 1;

    rooms_destroy();
    puts(fail ? "RESULT: FAIL (race condition!)" : "RESULT: PASS");
    return fail;
}
