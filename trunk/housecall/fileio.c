/* See fileio.h. */
#define _GNU_SOURCE	/* mkostemp */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "fileio.h"

#define OPEN_AGAIN	100	/* as many as open_locked() in history.c */
#define AT_ONCE		5	/* then with a pause: all could fall into one rename() */

int hc_open_current(const char *path, int flags, struct stat *st)
{
	for (int i = 0; ; i++) {
		int fd = open(path, flags);

		if (fd < 0)
			return -1;
		if (fstat(fd, st)) {
			close(fd);
			return -1;
		}
		if (st->st_nlink || i == OPEN_AGAIN)
			return fd;
		close(fd);
		if (i + 1 >= AT_ONCE)
			nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL);
	}
}

int hc_read_short(const char *path, char *buf, size_t cap)
{
	struct stat st;
	ssize_t n = -1;
	/* O_NONBLOCK: a pipe in place of the file must not hang a call */
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);

	if (fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode))
		n = read(fd, buf, cap);
	if (fd >= 0)
		close(fd);
	if (n < 0 || (size_t)n == cap)
		return -1;
	buf[n] = '\0';
	return (int)n;
}

int hc_write_all(int fd, const char *buf, size_t len)
{
	while (len) {
		ssize_t n = write(fd, buf, len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		buf += n;
		len -= (size_t)n;
	}
	return 0;
}

int hc_put_file(const char *path, mode_t mode, const char *text)
{
	char tmp[PATH_MAX];

	if ((size_t)snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= sizeof tmp)
		return -1;
	int fd = mkostemp(tmp, O_CLOEXEC);
	if (fd < 0)
		return -1;
	bool ok = !fchmod(fd, mode) && !hc_write_all(fd, text, strlen(text));
	if (close(fd))
		ok = false;
	if (ok && !rename(tmp, path))
		return 0;
	unlink(tmp);
	return -1;
}
