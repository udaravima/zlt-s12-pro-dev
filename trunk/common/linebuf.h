/* Line framing for a byte stream: strips CR/LF, delivers non-empty lines,
 * silently drops lines longer than 1023 bytes. */
#ifndef LINEBUF_H
#define LINEBUF_H
#include <stdbool.h>
#include <stddef.h>

struct linebuf { char buf[1024]; size_t len; bool dropping; };

void linebuf_feed(struct linebuf *lb, const char *data, size_t n,
		  void (*cb)(const char *line, void *ctx), void *ctx);
#endif
