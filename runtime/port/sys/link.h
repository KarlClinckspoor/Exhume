/* link.h: a link between the running game and another program on this computer, such as an editor that
   shows where the player is (link.c; docs/port.md, "A link to an editor"). */
#ifndef LINK_H
#define LINK_H
#include <stddef.h>

/* Connects to 127.0.0.1:PORT, where the other program listens, and sends TOKEN, by which it knows the
   game it started, or that it may join. From main, before the game's thread; or from the game's thread, while there
   is none or the last one's other end is gone. 0, or -1 (after a message when nothing answers). */
int link_start(int port, const char *token);
int link_on(void);              /* the other end is there */

/* One frame of KIND (a letter of the project's own but T and B): its N bytes, or its parts one after
   another. 0, or -1 if it was dropped: the game never waits, so when the other end is slow what does not
   fit is not sent. Game thread. */
int link_send(char kind, const void *data, size_t n);
typedef struct LinkPart { const void *data; size_t n; } LinkPart;
int link_send_parts(char kind, const LinkPart *parts, int count);

/* The next command, a line of text without its end, or NULL. Game thread; good until the next call. */
const char *link_command(void);

/* Sends what is waiting, for at most a fifth of a second, and closes. From main, when the game ends. */
void link_stop(void);

#endif
