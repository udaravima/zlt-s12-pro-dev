/* See reader.h. The headers are read here, and what is too long for r->buf is
 * thrown away here; only a frame that fits is left to as_recv(). */
#include <errno.h>
#include <stdbool.h>
#include <sys/socket.h>
#include "reader.h"

int read_frame(int fd, struct as_rx *r, int *room)
{
	uint8_t junk[512];
	int before, whole;

	while (r->hlen < 3 || r->skip) {
		bool head = r->hlen < 3;
		int want = head ? 3 - r->hlen : r->skip < (int)sizeof junk ? r->skip : (int)sizeof junk;

		if (*room <= 0)
			return 0;
		if (want > *room)
			want = *room;
		int n = (int)recv(fd, head ? r->hdr + r->hlen : junk, (size_t)want, 0);
		if (n <= 0)
			return n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : -1;
		*room -= n;
		if (!head) {
			r->skip -= n;
			if (!r->skip)
				r->hlen = 0;
		} else if ((r->hlen += n) == 3) {
			r->len = r->hdr[1] << 8 | r->hdr[2];
			r->got = 0;
			r->skip = r->len > (int)sizeof r->buf ? r->len : 0;
		}
	}
	before = r->got;
	whole = as_recv(fd, r);
	*room -= r->got - before;
	return whole;
}
