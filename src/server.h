#ifndef SERVER_H
#define SERVER_H

#include <stddef.h>

#define MAX_CLIENTS 1024
#define MAX_ROOMS   128
#define NAME_LEN    20            /* max nickname / room name length   */
#define LINE_MAX_   512           /* max command length incl. newline  */
#define OUT_CAP     (32 * 1024)   /* per-client pending output limit   */

typedef struct {
    int    fd;                    /* -1 means the slot is free         */
    int    epfd;                  /* epoll of the owning worker        */
    int    dead;                  /* must be closed by its owner       */
    int    room;                  /* index into rooms, -1 if none      */
    char   nick[NAME_LEN + 1];    /* empty until NICK succeeds         */
    char   in[LINE_MAX_];         /* touched only by the owner thread  */
    size_t in_len;
    int    discarding;            /* skipping the rest of a long line  */
    char   out[OUT_CAP];
    size_t out_len;
} client_t;

/* All functions below must be called with the state lock held. */
void     state_init(void);
client_t *client_add(int fd, int epfd);
void     client_remove(client_t *c);
void     client_close_all(void);
void     client_send(client_t *c, const char *fmt, ...)
             __attribute__((format(printf, 2, 3)));
void     client_flush(client_t *c);
void     client_kill(client_t *c);
void     handle_line(client_t *c, char *line);

void     state_lock(void);
void     state_unlock(void);
void     log_err(const char *what, int err);

#endif
