/* The history file; see history.h. */
#define _GNU_SOURCE	/* mkostemp */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include "fileio.h"
#include "history.h"

#define FIELDS		6
#define CUT_OVER	(256 * 1024)
#define KEEP_LINES	1000		/* under 110 bytes each, so far below CUT_OVER */
#define TAIL_BYTES	(CUT_OVER + 4096)	/* what is looked at of the file */
#define OPEN_TRIES	100

struct field { size_t at, size; };
#define FIELD(m) { offsetof(struct hist_row, m), sizeof ((struct hist_row *)0)->m }
static const struct field fields[FIELDS] = {
	FIELD(time), FIELD(clock), FIELD(person), FIELD(phone), FIELD(what), FIELD(result)
};

/* printable ASCII without the two signs CSV would need quotes for */
static bool plain(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (s[i] < ' ' || s[i] > '~' || s[i] == ',' || s[i] == '"')
			return false;
	return true;
}

/* The row as a line into out; its length, or -1 if a field isn't allowed. */
static int make_line(const struct hist_row *r, char out[sizeof(struct hist_row) + 1])
{
	size_t len = 0;

	for (int i = 0; i < FIELDS; i++) {
		const char *s = (const char *)r + fields[i].at;
		size_t n = strnlen(s, fields[i].size);

		if (n == fields[i].size || !plain(s, n))
			return -1;
		memcpy(out + len, s, n);
		len += n;
		out[len++] = i < FIELDS - 1 ? ',' : '\n';
	}
	return (int)len;
}

/* 0, or -1 if the n bytes of line aren't a row */
static int parse_line(const char *line, size_t n, struct hist_row *r)
{
	const char *end = line + n;

	memset(r, 0, sizeof *r);
	for (int i = 0; i < FIELDS; i++) {
		const char *comma = memchr(line, ',', (size_t)(end - line));
		size_t len = (size_t)((comma ? comma : end) - line);

		if (!comma != (i == FIELDS - 1) || len >= fields[i].size || !plain(line, len))
			return -1;
		memcpy((char *)r + fields[i].at, line, len);
		line += len + (comma != NULL);
	}
	return 0;
}

/* The end of the file from its first whole line, allocated; *len bytes. */
static char *read_tail(int fd, off_t size, size_t *len)
{
	off_t from = size > TAIL_BYTES ? size - TAIL_BYTES : 0;
	size_t want = (size_t)(size - from), got = 0;
	char *buf = malloc(want + 1);

	if (!buf)
		return NULL;
	while (got < want) {
		ssize_t n = pread(fd, buf + got, want - got, from + (off_t)got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			free(buf);
			return NULL;
		}
		if (!n)
			break;
		got += (size_t)n;
	}
	if (from) {
		char *nl = memchr(buf, '\n', got);
		size_t skip = nl ? (size_t)(nl - buf) + 1 : got;

		memmove(buf, buf + skip, got - skip);
		got -= skip;
	}
	*len = got;
	return buf;
}

/* A regular file of ours with one name. */
static bool stat_safe(const struct stat *st)
{
	return S_ISREG(st->st_mode) && st->st_uid == geteuid() && st->st_nlink == 1;
}

/* Open for adding and locked. A cut replaces the file, so after waiting for
 * the lock it must still be the one that has the name. */
static int open_locked(const char *path, struct stat *st)
{
	for (int i = 0; i < OPEN_TRIES; i++) {
		struct stat named;
		int fd = open(path, O_RDWR | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
		int r;

		if (fd < 0)
			return -1;
		if (fstat(fd, st) || !stat_safe(st)) {
			/* replaced between open and fstat: it has no name left */
			bool gone = !fstat(fd, st) && !st->st_nlink;

			close(fd);
			if (gone)
				continue;
			return -1;
		}
		do
			r = flock(fd, LOCK_EX);
		while (r && errno == EINTR);
		if (r) {
			close(fd);
			return -1;
		}
		if (!lstat(path, &named) && !fstat(fd, st) &&
		    named.st_dev == st->st_dev && named.st_ino == st->st_ino)
			return fd;
		close(fd);
	}
	return -1;
}

/* Keep the newest KEEP_LINES whole lines: new file, then rename. If that
 * fails the old file stays as it is. */
static void cut_down(const char *path, int fd, off_t size)
{
	char tmp[PATH_MAX];
	size_t len, from;
	int lines = 0;
	char *buf = read_tail(fd, size, &len);

	if (!buf)
		return;
	for (from = len; from; from--)
		if (buf[from - 1] == '\n' && lines++ == KEEP_LINES)
			break;
	if ((size_t)snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) < sizeof tmp) {
		int out = mkostemp(tmp, O_CLOEXEC);

		if (out >= 0) {
			bool ok = !fchmod(out, 0600) && !hc_write_all(out, buf + from, len - from) && !fsync(out);

			if (close(out))
				ok = false;
			if (!ok || rename(tmp, path))
				unlink(tmp);
		}
	}
	free(buf);
}

int history_add(const char *path, const struct hist_row *r)
{
	char line[sizeof *r + 1], last = '\n';
	struct stat st;
	int len = make_line(r, line), ret = -1;

	if (len < 0)
		return -1;
	int fd = open_locked(path, &st);
	if (fd < 0)
		return -1;
	if (!fchmod(fd, 0600) && (!st.st_size || pread(fd, &last, 1, st.st_size - 1) == 1)) {
		/* a line that was cut off must not take this one with it */
		if ((last == '\n' || !hc_write_all(fd, "\n", 1)) && !hc_write_all(fd, line, (size_t)len))
			ret = 0;
		else if (ftruncate(fd, st.st_size))
			ret = -1;	/* the half line stays; readers skip it */
	}
	if (!ret && !fstat(fd, &st) && st.st_size > CUT_OVER)
		cut_down(path, fd, st.st_size);
	close(fd);
	return ret;
}

int history_last(const char *path, struct hist_row *out, int max)
{
	struct stat st;
	size_t len = 0;
	char *buf = NULL;
	int n = 0;
	int fd = hc_open_current(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, &st);

	if (fd < 0)
		return 0;
	if (stat_safe(&st))
		buf = read_tail(fd, st.st_size, &len);
	close(fd);
	if (!buf)
		return 0;
	/* what follows the last line end was cut off */
	while (len && buf[len - 1] != '\n')
		len--;
	while (len && n < max) {
		size_t end = len - 1, start = end;

		while (start && buf[start - 1] != '\n')
			start--;
		if (!parse_line(buf + start, end - start, &out[n]))
			n++;
		len = start;
	}
	free(buf);
	return n;
}
