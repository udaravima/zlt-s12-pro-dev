/* mobiled's OS plumbing: child processes, the signalfd, the raw tty, the
 * /proc scan and ifstatus output (syslog masking is in common/mask.h,
 * included here). No call logic here.
 *
 * Every child runs with an empty signal mask and SIGPIPE at its default
 * (both survive exec otherwise, and a child with SIGTERM blocked cannot be
 * killed), stdin from /dev/null, and only via execvp of an argv array:
 * nothing here ever builds a shell command line. */
#ifndef PROC_H
#define PROC_H
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include "mask.h"

/* run_wait gives up on a child after this long: SIGKILL, then reap. */
#define RUN_WAIT_MS 10000

/* execvp argv[0] and wait for it. Its stdout goes into out (always
 * NUL-terminated, cut at n-1 bytes; the rest is read and dropped so the
 * child never blocks). out may be NULL when n is 0. Returns the exit status
 * (0..255; 127 = could not exec), or -1 if it could not start, was killed
 * by a signal or ran past RUN_WAIT_MS. */
int run_wait(const char *const argv[], char *out, size_t n);

/* Start argv[0] with stdout on a pipe. *stdout_fd gets the read end
 * (non-blocking, close-on-exec). Returns the pid, or -1. Not waited for:
 * the caller reaps it. */
pid_t spawn_reader(const char *const argv[], int *stdout_fd);

/* Start argv[0] and leave it running (stdout/stderr inherited). Returns the
 * pid, or -1. The caller reaps it. */
pid_t spawn_bg(const char *const argv[]);

/* Blocks SIGCHLD, SIGUSR1, SIGUSR2, SIGTERM and SIGINT and returns a
 * non-blocking close-on-exec signalfd for them, or -1. */
int signals_fd(void);

/* Opens a serial port O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC, raw, 115200
 * baud, no echo, no hardware or software flow control. Returns the fd, or
 * -1 (errno set). */
int tty_open_raw(const char *path);

/* Other processes that hold path open (scan of /proc/<pid>/fd, this
 * process excluded). Fills up to max pids; returns how many were found. */
int tty_holders(const char *path, pid_t *pids, int max);

/* True if ifstatus JSON says "up": true (any whitespace around the colon). */
bool ifstatus_up(const char *json);
#endif
