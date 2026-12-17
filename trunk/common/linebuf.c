#include "linebuf.h"

void linebuf_feed(struct linebuf *lb, const char *data, size_t n,
		  void (*cb)(const char *line, void *ctx), void *ctx)
{
	for (size_t i = 0; i < n; i++) {
		char c = data[i];
		if (c == '\r' || c == '\n') {
			if (!lb->dropping && lb->len > 0) {
				lb->buf[lb->len] = '\0';
				cb(lb->buf, ctx);
			}
			lb->len = 0;
			lb->dropping = false;
		} else if (lb->dropping) {
			continue;
		} else if (lb->len >= sizeof lb->buf - 1) {
			lb->dropping = true;
			lb->len = 0;
		} else {
			lb->buf[lb->len++] = c;
		}
	}
}
