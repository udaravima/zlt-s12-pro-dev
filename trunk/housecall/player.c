/* The sound of one call; see player.h. */
#define _GNU_SOURCE	/* explicit_bzero */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "asock.h"
#include "hclog.h"
#include "player.h"

#define TOLD_MAX	128	/* clips.txt has fewer */

void player_open(struct player *p)
{
	memset(p, 0, sizeof *p);
	p->fd = -1;
}

void player_stop(struct player *p)
{
	if (p->fd >= 0)
		close(p->fd);
	p->fd = -1;
	p->next = p->say.n = 0;
}

void player_close(struct player *p)
{
	player_stop(p);
	explicit_bzero(p, sizeof *p);
	p->fd = -1;
}

void player_say(struct player *p, const struct say *s)
{
	player_stop(p);
	p->say = *s;
}

bool player_busy(const struct player *p)
{
	return p->fd >= 0 || p->next < p->say.n;
}

static void bad_clip(const char *name)
{
	static const char *told[TOLD_MAX];
	static int n;

	for (int i = 0; i < n; i++)
		if (!strcmp(told[i], name))
			return;
	if (n == TOLD_MAX)
		return;
	told[n++] = name;
	hc_log(LOG_WARNING, "voice clip %s can't be used; it is left out", name);
}

static void next_clip(struct player *p, const char *folder)
{
	const char *name = p->say.clip[p->next++];
	char path[PATH_MAX];
	struct stat st;

	/* O_NONBLOCK: a pipe in place of the file must not hang all calls */
	if ((size_t)snprintf(path, sizeof path, "%s/%s.sln", folder, name) < sizeof path)
		p->fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (p->fd >= 0 && !fstat(p->fd, &st) && S_ISREG(st.st_mode) && st.st_size)
		return;
	if (p->fd >= 0)
		close(p->fd);
	p->fd = -1;
	bad_clip(name);
}

/* 20 ms of the speech, filled up with silence once it is over. */
static void next_sound(struct player *p, const char *folder, uint8_t pcm[PLAYER_BYTES])
{
	size_t n = 0;

	memset(pcm, 0, PLAYER_BYTES);
	while (n < PLAYER_BYTES && player_busy(p)) {
		if (p->fd < 0) {
			next_clip(p, folder);
			continue;
		}
		ssize_t r = read(p->fd, pcm + n, PLAYER_BYTES - n);
		if (r > 0) {
			n += (size_t)r;
			continue;
		}
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			bad_clip(p->say.clip[p->next - 1]);
		close(p->fd);
		p->fd = -1;
		if (n % 2)		/* half a sample at the end of a clip */
			pcm[--n] = 0;
	}
}

/* true once everything in out has gone */
static bool push(struct player *p, int sock)
{
	while (p->sent < p->len) {
		ssize_t n = send(sock, p->out + p->sent, (size_t)(p->len - p->sent), MSG_NOSIGNAL | MSG_DONTWAIT);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;	/* full; or the caller is gone, and the reader sees it */
		p->sent += (int)n;
	}
	return true;
}

static void put(struct player *p, uint8_t kind, const uint8_t *data, int len)
{
	p->out[0] = kind;
	p->out[1] = (uint8_t)(len >> 8);
	p->out[2] = (uint8_t)len;
	if (len)
		memcpy(p->out + 3, data, (size_t)len);
	p->len = 3 + len;
	p->sent = 0;
}

void player_frame(struct player *p, const char *folder, int sock)
{
	uint8_t pcm[PLAYER_BYTES];

	next_sound(p, folder, pcm);
	if (!push(p, sock))
		return;
	put(p, AS_AUDIO, pcm, sizeof pcm);
	push(p, sock);
}

void player_hangup(struct player *p, int sock)
{
	if (!push(p, sock) || p->bye)
		return;
	p->bye = true;
	put(p, AS_HANGUP, NULL, 0);
	push(p, sock);
}
