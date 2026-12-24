#define _GNU_SOURCE
#include "t.h"
#include "proc.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/signalfd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static void masked(const char *in, const char *want)
{
	char out[64];
	mask_digits(in, out, sizeof out);
	CHECK_STR(out, want);
}

T(mask_numbers)
{
	masked("RING 0700000001", "RING *******001");
	masked("ATD0700000002;", "ATD*******002;");
	masked("+94700000003 and 0700000004", "+********003 and *******004");
	masked("1234567", "****567");
	masked("123456 ext 100 cause 16", "123456 ext 100 cause 16");
	masked("", "");
}

T(mask_cuts_safely)
{
	char out[6];
	mask_digits("0700000001", out, sizeof out);
	CHECK_STR(out, "*****");
	mask_digits("ab", out, 1);
	CHECK_STR(out, "");
}

static void nokeys(const char *in, const char *want)
{
	char s[128];
	snprintf(s, sizeof s, "%s", in);
	mask_keys(s);
	CHECK_STR(s, want);
}

T(mask_pressed_keys)
{
	nokeys("edge > INDTMF 5", "edge > INDTMF ?");
	nokeys("edge < DTMF #", "edge < DTMF ?");
	nokeys("modem > AT+VTS=5", "modem > AT+VTS=?");
	nokeys("modemaudio (ended call): INDTMF *", "modemaudio (ended call): INDTMF ?");
	nokeys("edge: ignored line: INDTMF 4711 x", "edge: ignored line: INDTMF ? x");
	nokeys("POST channels/x/dtmf?dtmf=7&between=1", "POST channels/x/dtmf?dtmf=?&between=1");
	nokeys("{\"type\":\"ChannelDtmfReceived\",\"digit\":\"5\",\"duration_ms\":90}", "{\"type\":\"ChannelDtmfReceived\",\"digit\":\"?\",\"duration_ms\":90}");
	nokeys("{\"digit\": \"5\"}", "{\"digit\": \"?\"}");
	nokeys("INDTMF 1 INDTMF 2", "INDTMF ? INDTMF ?");
	nokeys("INDTMF ", "INDTMF ");
	nokeys("INDTMF", "INDTMF");
	nokeys("AT+VTS=", "AT+VTS=");
	nokeys("ext 100 cause 16", "ext 100 cause 16");
	nokeys("", "");
}

T(ifstatus_parse)
{
	CHECK(ifstatus_up("{\n\t\"up\": true,\n\t\"pending\": false\n}"));
	CHECK(ifstatus_up("{\"up\":true}"));
	CHECK(ifstatus_up("{ \"up\" :\ttrue }"));
	CHECK(!ifstatus_up("{\n\t\"up\": false,\n}"));
	CHECK(!ifstatus_up("{\"uptime\": 5, \"pending\": true}"));
	CHECK(!ifstatus_up("Interface wwan_4 not found"));
	CHECK(!ifstatus_up(""));
}

T(run_wait_status_and_output)
{
	char out[64];
	const char *pf[] = { "printf", "a%sb", "x y", NULL };
	CHECK(run_wait(pf, out, sizeof out) == 0);
	CHECK_STR(out, "ax yb");
	const char *f[] = { "false", NULL };
	CHECK(run_wait(f, out, sizeof out) == 1);
	CHECK_STR(out, "");
	const char *none[] = { "/nonexistent/mobiled-test", NULL };
	CHECK(run_wait(none, out, sizeof out) == 127);
	CHECK(run_wait(f, NULL, 0) == 1);
}

T(run_wait_long_output_no_deadlock)
{
	char out[8];
	const char *seq[] = { "seq", "1", "200000", NULL };   /* ~1.3 MB, beyond a pipe buffer */
	CHECK(run_wait(seq, out, sizeof out) == 0);
	CHECK_STR(out, "1\n2\n3\n4");
}

T(spawn_reader_reads_and_children_can_be_killed)
{
	int fd, st;
	char buf[64];
	size_t len = 0;
	const char *pf[] = { "printf", "READY 42\n", NULL };
	pid_t pid = spawn_reader(pf, &fd);
	CHECK(pid > 0);
	for (;;) {
		struct pollfd p = { fd, POLLIN, 0 };
		CHECK(poll(&p, 1, 5000) == 1);
		ssize_t k = read(fd, buf + len, sizeof buf - 1 - len);
		if (k < 0 && errno == EAGAIN) continue;
		if (k <= 0) break;
		len += (size_t)k;
	}
	buf[len] = 0;
	close(fd);
	CHECK_STR(buf, "READY 42\n");
	CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);

	/* signals_fd blocks SIGTERM here; a child must still die of it. */
	int sfd = signals_fd();
	CHECK(sfd >= 0);
	const char *sl[] = { "sleep", "10", NULL };
	pid = spawn_reader(sl, &fd);
	CHECK(pid > 0);
	usleep(100000);
	kill(pid, SIGTERM);
	CHECK(waitpid(pid, &st, 0) == pid && WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM);
	close(fd);

	/* ...and the signal reaches the signalfd. */
	struct signalfd_siginfo si;
	raise(SIGUSR1);
	ssize_t k;
	do k = read(sfd, &si, sizeof si);
	while (k == (ssize_t)sizeof si && si.ssi_signo == SIGCHLD);
	CHECK(k == (ssize_t)sizeof si && si.ssi_signo == SIGUSR1);
	close(sfd);
}

T(spawn_bg_runs)
{
	int st;
	const char *t[] = { "true", NULL };
	pid_t pid = spawn_bg(t);
	CHECK(pid > 0);
	CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

/* C1: whatever flow control the port's last owner (ModemManager probes it)
 * left on, mobiled's writes must never stall behind it. */
T(tty_open_raw_clears_flow_control)
{
	struct termios t;
	int m = posix_openpt(O_RDWR | O_NOCTTY), fd;
	const char *name;

	CHECK(m >= 0 && grantpt(m) == 0 && unlockpt(m) == 0);
	name = ptsname(m);
	CHECK(name != NULL);
	if (m < 0 || !name) return;
	fd = open(name, O_RDWR | O_NOCTTY);
	CHECK(fd >= 0 && tcgetattr(fd, &t) == 0);
	t.c_cflag |= CRTSCTS;
	t.c_iflag |= IXON | IXOFF | IXANY;
	CHECK(tcsetattr(fd, TCSANOW, &t) == 0);
	CHECK(tcgetattr(fd, &t) == 0 && (t.c_cflag & CRTSCTS) && (t.c_iflag & IXOFF));   /* the pty keeps them */
	close(fd);

	fd = tty_open_raw(name);
	CHECK(fd >= 0);
	CHECK(tcgetattr(fd, &t) == 0);
	CHECK(!(t.c_cflag & CRTSCTS));
	CHECK(!(t.c_iflag & (IXON | IXOFF | IXANY)));
	CHECK(!(t.c_lflag & ECHO));
	close(fd);
	close(m);
}

int main(void)
{
	RUN(mask_numbers);
	RUN(mask_cuts_safely); RUN(mask_pressed_keys);
	RUN(ifstatus_parse);
	RUN(run_wait_status_and_output);
	RUN(run_wait_long_output_no_deadlock);
	RUN(spawn_reader_reads_and_children_can_be_killed);
	RUN(spawn_bg_runs);
	RUN(tty_open_raw_clears_flow_control);
	return t_exit();
}
