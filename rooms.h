#ifndef ROOMS_H
#define ROOMS_H

#include <stddef.h>

#define MAX_ROOMS    64
#define MAX_MEMBERS 256
#define ROOM_NAME_LEN 32

/* Return codes */
#define ROOM_OK          0
#define ROOM_ERR_INVALID -1   /* NULL / empty / too-long name, bad fd */
#define ROOM_ERR_FULL    -2   /* room or table is full */
#define ROOM_ERR_NOTFOUND -3  /* room does not exist / fd not a member */
#define ROOM_ERR_EXISTS  -4   /* fd already in room */

/* Call once at server start (before any thread uses rooms). */
int  rooms_init(void);
/* Call once at shutdown (after all threads stopped). */
void rooms_destroy(void);

/* Join room (room is created on first join). */
int  room_join(const char *name, int fd);
/* Leave one room. */
int  room_leave(const char *name, int fd);
/* Remove fd from every room (call on client disconnect). */
void room_leave_all(int fd);
/* Send msg to all members except from_fd (pass -1 to send to everyone).
   Returns number of members the message was sent to, or a negative error. */
int  room_broadcast(const char *name, int from_fd, const char *msg, size_t len);
/* Number of members in room, or negative error. */
int  room_count(const char *name);

#endif
