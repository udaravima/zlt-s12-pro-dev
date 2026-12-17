#define _GNU_SOURCE
#include "proc.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* In the child, between fork and exec: undo what the parent's signalfd
 * setup and SIGPIPE handling would otherwise pass on through exec. */
static void child_prep(int out_fd)
{
	sigset_t none;
	int null;

	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	null = open("/dev/null", O_RDWR);
	if (null >= 0) dup2(null, 0);
	if (out_fd >= 0) dup2(out_fd, 1);   /* dup2 clears close-on-exec on fd 1 */
	if (null > 2) close(null);
}

static pid_t start(const char *const argv[], int out_fd)
{
	pid_t pid = fork();
	if (pid == 0) {
		child_prep(out_fd);
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}
	return pid;
}

pid_t spawn_reader(const char *const argv[], int *stdout_fd)
{
	int p[2];
	pid_t pid;

	*stdout_fd = -1;
	if (pipe2(p, O_CLOEXEC) < 0) return -1;
	pid = start(argv, p[1]);
	close(p[1]);   /* or EOF never comes */
	if (pid < 0) {
		close(p[0]);
		return -1;
	}
	fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL) | O_NONBLOCK);
	*stdout_fd = p[0];
	return pid;
}

pid_t spawn_bg(const char *const argv[]) { return start(argv, -1); }

int run_wait(const char *const argv[], char *out, size_t n)
{
	int fd, st;
	size_t len = 0;
	char sink[512];
	int64_t end = mono_ms() + RUN_WAIT_MS;
	pid_t pid, w;

	if (out && n) out[0] = 0;
	pid = spawn_reader(argv, &fd);
	if (pid < 0) return -1;

	/* Read to EOF (or the deadline), keeping what fits. */
	for (;;) {
		int64_t left = end - mono_ms();
		struct pollfd p = { fd, POLLIN, 0 };
		ssize_t k;
		if (left <= 0) break;
		if (poll(&p, 1, (int)left) < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (out && len + 1 < n) k = read(fd, out + len, n - 1 - len);
		else k = read(fd, sink, sizeof sink);
		if (k < 0 && (errno == EAGAIN || errno == EINTR)) continue;
		if (k <= 0) break;
		if (out && len + 1 < n) {
			len += (size_t)k;
			out[len] = 0;
		}
	}
	close(fd);

	/* EOF normally means the child has exited or is about to. A child
	 * that closed stdout but keeps running gets until the deadline. */
	while ((w = waitpid(pid, &st, WNOHANG)) == 0 && mono_ms() < end) {
		struct timespec ts = { 0, 10 * 1000000 };
		nanosleep(&ts, NULL);
	}
	if (w == 0) {
		kill(pid, SIGKILL);
		waitpid(pid, &st, 0);
		return -1;
	}
	if (w < 0) return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

int signals_fd(void)
{
	sigset_t s;
	sigemptyset(&s);
	sigaddset(&s, SIGCHLD);
	sigaddset(&s, SIGUSR1);
	sigaddset(&s, SIGUSR2);
	sigaddset(&s, SIGTERM);
	sigaddset(&s, SIGINT);
	if (sigprocmask(SIG_BLOCK, &s, NULL) < 0) return -1;
	return signalfd(-1, &s, SFD_NONBLOCK | SFD_CLOEXEC);
}

int tty_open_raw(const char *path)
{
	struct termios t;
	int e, fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return -1;
	if (tcgetattr(fd, &t) < 0) goto fail;
	cfmakeraw(&t);   /* no echo, no CR/LF mapping, 8N1 */
	t.c_cflag |= CLOCAL | CREAD;
	/* No flow control, whatever the last owner set (cfmakeraw leaves
	 * CRTSCTS, IXOFF and IXANY): a stalled write could drop an ATH (P41). */
	t.c_cflag &= ~CRTSCTS;
	t.c_iflag &= ~(IXON | IXOFF | IXANY);
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	if (cfsetispeed(&t, B115200) < 0 || cfsetospeed(&t, B115200) < 0) goto fail;
	if (tcsetattr(fd, TCSANOW, &t) < 0) goto fail;
	return fd;
fail:
	e = errno;
	close(fd);
	errno = e;
	return -1;
}

int tty_holders(const char *path, pid_t *pids, int max)
{
	char want[PATH_MAX], dir[32], link[64], got[PATH_MAX];
	DIR *proc, *fds;
	struct dirent *p, *f;
	int found = 0;
	pid_t self = getpid();

	if (!realpath(path, want)) return 0;
	proc = opendir("/proc");
	if (!proc) return 0;
	while ((p = readdir(proc))) {
		char *e;
		long pid = strtol(p->d_name, &e, 10);
		if (*e || pid <= 0 || pid == self) continue;
		snprintf(dir, sizeof dir, "/proc/%ld/fd", pid);
		fds = opendir(dir);
		if (!fds) continue;   /* gone, or not ours to read */
		while ((f = readdir(fds))) {
			ssize_t k;
			if (f->d_name[0] == '.') continue;
			snprintf(link, sizeof link, "%s/%.16s", dir, f->d_name);
			k = readlink(link, got, sizeof got - 1);
			if (k <= 0) continue;
			got[k] = 0;
			if (strcmp(got, want)) continue;
			if (found < max) pids[found] = (pid_t)pid;
			found++;
			break;
		}
		closedir(fds);
	}
	closedir(proc);
	return found;
}

bool ifstatus_up(const char *json)
{
	const char *p = strstr(json, "\"up\"");
	if (!p) return false;
	p += 4;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
	if (*p++ != ':') return false;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
	return !strncmp(p, "true", 4);
}
