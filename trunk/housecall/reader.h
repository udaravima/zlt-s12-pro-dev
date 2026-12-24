/* One call's frames from Asterisk, a limited number of bytes at a time. */
#ifndef READER_H
#define READER_H
#include "asock.h"

/* as_recv(), but it takes at most *room bytes, which it counts down, plus what
 * is missing of one frame that fits into r->buf. 0 also when they are used up.
 * as_recv() alone goes on for as long as a peer sends frames that are too long. */
int read_frame(int fd, struct as_rx *r, int *room);
#endif
