/* Reading and writing of small files. */
#ifndef FILEIO_H
#define FILEIO_H
#include <stddef.h>
#include <sys/stat.h>

/* open() of a file that others replace by rename, with its stat: opens again if
 * the one it got has lost its name meanwhile. The descriptor, or -1 with errno
 * set. */
int hc_open_current(const char *path, int flags, struct stat *st);
/* A short regular file as a string; its length, or -1 if it can't be read or
 * fills buf. */
int hc_read_short(const char *path, char *buf, size_t cap);
/* All of it, or -1. */
int hc_write_all(int fd, const char *buf, size_t len);
/* A small file in one step: readers see the old one or the new one. Not synced:
 * for folders that a reboot empties. 0, or -1. */
int hc_put_file(const char *path, mode_t mode, const char *text);
#endif
