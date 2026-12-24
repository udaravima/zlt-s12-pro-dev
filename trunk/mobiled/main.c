/* mobiled: the I/O shell around the call machine (call.h).
 *
 * One poll() loop over the signalfd, the edge listener and client, the
 * modem's AT port and the current modemaudio adb child's stdout. Modem
 * lines and edge messages go into the machine; its outputs are carried out
 * strictly in order. Timers are a deadline array (CLOCK_MONOTONIC, ms); with
 * no call and no pending timer poll() waits forever. Children start only via
 * execv/execvp of argv arrays (proc.h); caller data never reaches a shell. */
#define _GNU_SOURCE
#include "call.h"
#include "calllog.h"
#include "edge.h"
#include "linebuf.h"
#include "proc.h"
#include "rules.h"
#include "wan.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define WWAN       "wwan_4"
#define MODEMAUDIO "/mnt/userdata/trunk/modemaudio"
#define PIDFILE_KILL "kill $(cat /run/modemaudio.pid)"   /* fixed; no caller data */
#define DRAIN_MS   200
#define PROBE_MS   2000
#define REOPEN_MS  10000
#define WRITE_MS   1000    /* an AT command the port does not take by then: port lost (P41) */

/* Deadline slots: the machine's TM_* first, then main's own. */
enum { T_PHASE = TM_N, T_REOPEN, T_N };

static struct {
	const char *tty, *adb, *notify, *ifstatus, *ifup, *log, *flag, *dryrun, *conf, *pidfile, *mrlock;
	int port;
	bool to_stderr;   /* MOBILED_STDERR: log to stderr instead of syslog (tests) */
} cfg;

static struct call call;
static struct wan wan;
static enum wan_state wan_sent;   /* last WAN state reported */
static char fibre[33];
static int64_t dl[T_N];           /* deadlines (mono ms), -1 = off */
static int sfd = -1;
static bool quit;

/* Modem port. A new port is drained (200 ms), then probed: AT+CLIP=1,
 * AT+CRC=1, AT+CLCC, until the third final result or 2 s. */
enum phase { PH_DRAIN, PH_PROBE, PH_RUN };
static int tty = -1;
static enum phase phase;
static int probe_finals;
static bool probe_leftover;
static bool started;              /* first startup done: trunkd may connect */
static bool port_lost;            /* pending: run call_on_port_lost */
static bool port_warned;          /* "cannot open" logged for this outage */
static struct linebuf tty_lb;

/* Edge: one trunkd (R9: a new connection replaces the old one). */
static int lsn = -1, cli = -1;
static bool cli_gone;             /* pending: run call_on_trunkd_gone */
static struct linebuf cli_lb;

/* Audio: the adb child of the latest OUT_AUDIO_START (P17/P24), and the
 * one OUT_AUDIO_STOP marked for TM_AUDIO_KILL. A pid is 0 once reaped. */
static struct { pid_t adb; int fd; int ready_pid; bool stopped; struct linebuf lb; } au = { .fd = -1 };
static struct { pid_t adb; int ready_pid; } kill_rec;

/* ---- logging (R15: digit runs of 7+ masked, except the call-log fallback;
 * pressed keys never shown) */

static void vlog(int prio, bool mask, const char *fmt, va_list ap)
{
	char raw[512], msg[512];
	vsnprintf(raw, sizeof raw, fmt, ap);
	if (mask) mask_digits(raw, msg, sizeof msg);
	else memcpy(msg, raw, sizeof msg);
	mask_keys(msg);
	if (cfg.to_stderr) fprintf(stderr, "mobiled: %s\n", msg);
	else syslog(prio, "%s", msg);
}

__attribute__((format(printf, 2, 3)))
static void mlog(int prio, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vlog(prio, true, fmt, ap);
	va_end(ap);
}

/* ---- small helpers -------------------------------------------------------- */

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static struct clk clk_now(void) { return (struct clk){ now_ms(), time(NULL) }; }

static const char *env_or(const char *name, const char *def)
{
	const char *v = getenv(name);
	return v && *v ? v : def;
}

static void mkdir_p(const char *file)   /* creates the directories above file */
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", file);
	for (char *s = p + 1; *s; s++) {
		if (*s != '/') continue;
		*s = 0;
		if (mkdir(p, 0755) < 0 && errno != EEXIST) mlog(LOG_WARNING, "mkdir %s: %m", p);
		*s = '/';
	}
}

/* ---- edge ------------------------------------------------------------------- */

static void edge_send(const char *line)
{
	char buf[160];
	int n = snprintf(buf, sizeof buf, "%s\n", line);
	if (n < 0 || (size_t)n >= sizeof buf) {
		mlog(LOG_WARNING, "edge: oversized line dropped");
		return;
	}
	if (cli < 0 || cli_gone) {
		mlog(LOG_INFO, "edge (no trunkd) > %s", line);
		return;
	}
	mlog(LOG_INFO, "edge > %s", line);
	if (send(cli, buf, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) != n) {
		mlog(LOG_WARNING, "edge: send failed: %m");
		cli_gone = true;
	}
}

static void wan_report(void)
{
	char line[16];
	enum wan_state st = wan_state(&wan, now_ms());
	if (st == wan_sent) return;
	wan_sent = st;
	snprintf(line, sizeof line, "WAN %s", wan_name(st));
	edge_send(line);
}

static bool link_up(const char *iface)
{
	char out[2048];
	const char *argv[] = { cfg.ifstatus, iface, NULL };
	return run_wait(argv, out, sizeof out) == 0 && ifstatus_up(out);
}

/* Re-read the links (the fibre only when asked) and report a change. */
static void wan_read(bool with_fibre)
{
	bool f = with_fibre ? link_up(fibre) : wan.fibre_up;
	wan_set_links(&wan, f, link_up(WWAN), now_ms());
	wan_report();
}

/* ---- modem port --------------------------------------------------------------- */

/* One AT command, all of it or the port counts as lost (P41). The tty is
 * non-blocking: a full buffer (flow control, a stalled port) gets up to
 * WRITE_MS of POLLOUT waits. A dropped command must never pass for a sent
 * one: a lost ATH would leave a paid call up. A lost port ends the call
 * failed, and the reopen's +CLCC check hangs up what the modem still has. */
static void at_write(const char *cmd)
{
	char buf[160];
	int n = snprintf(buf, sizeof buf, "%s\r", cmd), off = 0;
	int64_t end;

	if (n < 0 || (size_t)n >= sizeof buf) {
		mlog(LOG_WARNING, "modem: oversized command dropped");
		return;
	}
	if (tty < 0 || port_lost) {
		mlog(LOG_WARNING, "modem port gone, not sent: %s", cmd);
		port_lost = true;   /* the call cannot go on without the port */
		return;
	}
	mlog(LOG_INFO, "modem > %s", cmd);
	end = now_ms() + WRITE_MS;
	while (off < n) {
		ssize_t k = write(tty, buf + off, (size_t)(n - off));
		struct pollfd p = { tty, POLLOUT, 0 };
		int64_t left;

		if (k > 0) {
			off += (int)k;
			continue;
		}
		if (k < 0 && errno != EAGAIN && errno != EINTR) break;
		left = end - now_ms();
		if (left <= 0) {
			errno = ETIMEDOUT;
			break;
		}
		if (poll(&p, 1, (int)left) < 0 && errno != EINTR) break;
		if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) {
			errno = EIO;
			break;
		}
	}
	if (off < n) {
		mlog(LOG_WARNING, "modem write failed (%d of %d bytes): %m; port treated as lost", off, n);
		port_lost = true;
	}
}

static void tty_open(void)
{
	int fd = tty_open_raw(cfg.tty);
	if (fd < 0) {
		if (!port_warned) mlog(LOG_WARNING, "cannot open %s: %m; retrying every 10 s", cfg.tty);
		port_warned = true;
		dl[T_REOPEN] = now_ms() + REOPEN_MS;
		started = true;   /* trunkd may connect; the line just has no port */
		return;
	}
	mlog(LOG_NOTICE, "modem port %s open", cfg.tty);
	tty = fd;
	port_warned = false;
	dl[T_REOPEN] = -1;
	phase = PH_DRAIN;
	dl[T_PHASE] = now_ms() + DRAIN_MS;
}

static void tty_close(void)
{
	if (tty < 0) return;
	close(tty);
	tty = -1;
	dl[T_PHASE] = -1;
	dl[T_REOPEN] = now_ms() + REOPEN_MS;
	started = true;
	mlog(LOG_WARNING, "modem port lost; reopening on hotplug or every 10 s");
}

static void probe_end(void)
{
	pid_t pids[4];
	int n;

	phase = PH_RUN;
	dl[T_PHASE] = -1;
	started = true;
	n = tty_holders(cfg.tty, pids, 4);
	for (int i = 0; i < n && i < 4; i++)
		mlog(LOG_WARNING, "%s is also open in pid %d", cfg.tty, (int)pids[i]);
}

static void phase_timer(void)
{
	if (phase == PH_DRAIN) {
		memset(&tty_lb, 0, sizeof tty_lb);
		phase = PH_PROBE;
		probe_finals = 0;
		probe_leftover = false;
		dl[T_PHASE] = now_ms() + PROBE_MS;
		at_write("AT+CLIP=1");
		at_write("AT+CRC=1");
		at_write("AT+CLCC");
	} else if (phase == PH_PROBE) {
		probe_end();
	}
}

static void audio_kill(pid_t adb, int ready_pid);

/* A call the modem still has at startup: hang it up and stop its audio.
 * Like any call end it gets the LTE check (R19): the call may have
 * knocked LTE over. */
static void leftover_call(void)
{
	probe_leftover = true;
	mlog(LOG_WARNING, "call left over from before start (+CLCC): hanging up");
	at_write("ATH");
	audio_kill(0, 0);
	if (unlink(cfg.flag) < 0 && errno != ENOENT) mlog(LOG_WARNING, "unlink %s: %m", cfg.flag);
	dl[TM_LTE_CHECK] = now_ms() + CALL_LTE_CHECK_MS;
	mlog(LOG_INFO, "LTE check in %d s", CALL_LTE_CHECK_MS / 1000);
}

static bool final_result(const char *l)
{
	return !strcmp(l, "OK") || !strcmp(l, "ERROR") || !strncmp(l, "+CME ERROR", 10) ||
	       !strncmp(l, "+CMS ERROR", 10);
}

static void exec_outs(const struct outs *o);

static void tty_line(const char *line, void *ctx)
{
	struct at_line l;
	struct outs o;
	(void)ctx;
	if (port_lost) return;
	if (phase == PH_PROBE) {
		if (at_parse(line, &l) == AT_CLCC) {
			if (!probe_leftover) leftover_call();
		} else if (final_result(line) && ++probe_finals >= 3) {
			probe_end();
		}
		return;
	}
	if (phase != PH_RUN || at_parse(line, &l) == AT_NONE) return;
	call_on_at(&call, &l, clk_now(), &o);
	exec_outs(&o);
}

static void tty_readable(short revents)
{
	char buf[512];
	for (;;) {
		ssize_t k = read(tty, buf, sizeof buf);
		if (k < 0 && errno == EINTR) continue;
		if (k < 0 && errno == EAGAIN) break;
		if (k <= 0) {   /* 0 or EIO: the port is gone */
			port_lost = true;
			return;
		}
		if (phase != PH_DRAIN) linebuf_feed(&tty_lb, buf, (size_t)k, tty_line, NULL);
		if (port_lost) return;
	}
	if (revents & (POLLHUP | POLLERR | POLLNVAL)) port_lost = true;
}

/* ---- audio (modemaudio over adb) --------------------------------------------------- */

/* Kill a modemaudio on the modem: by its READY pid, else by its PID file.
 * Then stop the local adb client too, if it is still ours and running. */
static void audio_kill(pid_t adb, int ready_pid)
{
	char pid[16];
	int rc;
	if (ready_pid > 0) {
		snprintf(pid, sizeof pid, "%d", ready_pid);
		const char *argv[] = { cfg.adb, "shell", "kill", pid, NULL };
		rc = run_wait(argv, NULL, 0);
	} else {
		const char *argv[] = { cfg.adb, "shell", PIDFILE_KILL, NULL };
		rc = run_wait(argv, NULL, 0);
	}
	mlog(LOG_INFO, "modemaudio kill (pid %d) exit %d", ready_pid, rc);
	if (adb > 0) kill(adb, SIGTERM);
}

static void audio_start(void)
{
	const char *fwd[] = { cfg.adb, "forward", "tcp:4580", "tcp:4580", NULL };
	const char *ma[] = { cfg.adb, "shell", MODEMAUDIO, "4580", "pcm", "14400", "120", NULL };
	int rc, fd;
	pid_t pid;

	if (au.adb > 0) {   /* P17: the last call's modemaudio is still up */
		mlog(LOG_WARNING, "previous modemaudio still running: killing it");
		audio_kill(au.adb, au.ready_pid);
		if (kill_rec.adb == au.adb) kill_rec.adb = 0;
	}
	if (au.fd >= 0) close(au.fd);   /* its lines are never read again (P24) */
	memset(&au, 0, sizeof au);
	au.fd = -1;

	rc = run_wait(fwd, NULL, 0);
	if (rc != 0) mlog(LOG_WARNING, "adb forward exit %d", rc);
	pid = spawn_reader(ma, &fd);
	if (pid < 0) {
		mlog(LOG_ERR, "cannot start adb: %m");
		return;   /* no READY: the machine's TM_READY ends the call */
	}
	au.adb = pid;
	au.fd = fd;
}

static void audio_line(const char *line, void *ctx)
{
	struct outs o;
	(void)ctx;
	if (!au.stopped && !strncmp(line, "INDTMF ", 7) && line[7] && !line[8] &&
	    strchr("0123456789*#", line[7])) {
		char msg[16];
		snprintf(msg, sizeof msg, "INDTMF %c", line[7]);
		edge_send(msg);
		return;
	}
	if (au.stopped || strncmp(line, "READY", 5) || (line[5] && line[5] != ' ')) {
		mlog(LOG_INFO, "modemaudio%s: %s", au.stopped ? " (ended call)" : "", line);
		return;
	}
	char *e;
	long pid = line[5] ? strtol(line + 6, &e, 10) : 0;
	if (pid <= 0 || pid > INT_MAX || (line[5] && *e)) pid = 0;
	au.ready_pid = (int)pid;
	mlog(LOG_INFO, "modemaudio READY, pid %ld", pid);
	call_on_ready(&call, (int)pid, clk_now(), &o);
	exec_outs(&o);
}

static void audio_readable(void)
{
	char buf[256];
	for (;;) {
		ssize_t k = read(au.fd, buf, sizeof buf);
		if (k < 0 && errno == EINTR) continue;
		if (k < 0 && errno == EAGAIN) return;
		if (k <= 0) {
			close(au.fd);
			au.fd = -1;
			return;
		}
		linebuf_feed(&au.lb, buf, (size_t)k, audio_line, NULL);
		if (au.fd < 0) return;
	}
}

/* ---- machine outputs --------------------------------------------------------------------- */

static void write_log(const struct call_record *r)
{
	char row[256];
	int n = calllog_format(r, row, sizeof row);
	if (n > 0 && calllog_append(cfg.log, row) == 0) return;
	if (n > 0) {
		row[n - 1] = 0;
		mlog(LOG_WARNING, "call-log fallback: %s", row);
	} else {
		mlog(LOG_WARNING, "call-log fallback: %lld,%s,%s,%s,%s,%d,%s,%s", (long long)r->start,
		     r->dir, r->number, r->ext, r->result, r->talk_s, r->cause, r->note);
	}
}

static void send_mail(const struct call_record *r)
{
	char subject[128], body[256];
	const char *argv[7];
	missed_mail(r, subject, sizeof subject, body, sizeof body);
	missed_mail_argv(cfg.notify, subject, body, argv);
	if (spawn_bg(argv) < 0) mlog(LOG_ERR, "cannot start %s: %m", cfg.notify);
	else mlog(LOG_INFO, "missed-call mail queued: %s", subject);
}

static void exec_outs(const struct outs *o)
{
	for (int i = 0; i < o->n; i++) {
		const struct out *v = &o->v[i];
		int fd, tries;
		switch (v->kind) {
		case OUT_AT: at_write(v->text); break;
		case OUT_EDGE: edge_send(v->text); break;
		case OUT_AUDIO_START: audio_start(); break;
		case OUT_AUDIO_STOP:
			kill_rec.adb = au.adb;   /* TM_AUDIO_KILL targets this one only */
			kill_rec.ready_pid = au.ready_pid;
			au.stopped = true;
			break;
		case OUT_FLAG_SET:
			/* Always a new file. Anyone may write to /tmp, and a file found
			 * there (left behind, or planted by another program) would keep its
			 * old time or its owner. lte-standby and modem-restart trust only a
			 * fresh plain file of root's, so they would miss the call. (M9) */
			for (tries = 0, fd = -1; fd < 0 && tries < 3; tries++) {
				if (unlink(cfg.flag) < 0 && errno == EISDIR) {
					char aside[256];	/* a folder: may not be empty, so move it */
					snprintf(aside, sizeof aside, "%s.%lld", cfg.flag, (long long)now_ms());
					if (rename(cfg.flag, aside) == 0)
						mlog(LOG_WARNING, "moved a folder out of the way: %s", aside);
				}
				fd = open(cfg.flag, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
			}
			if (fd < 0) mlog(LOG_WARNING, "create %s: %m; LTE watchdog and modem-restart can't see this call", cfg.flag);
			else close(fd);
			break;
		case OUT_FLAG_CLEAR:
			if (unlink(cfg.flag) < 0 && errno != ENOENT) mlog(LOG_WARNING, "unlink %s: %m", cfg.flag);
			break;
		case OUT_LOG: write_log(&v->rec); break;
		case OUT_MAIL: send_mail(&v->rec); break;
		case OUT_TIMER:
			if (v->timer >= 0 && v->timer < TM_N) dl[v->timer] = now_ms() + v->ms;
			break;
		case OUT_TIMER_CANCEL:
			if (v->timer >= 0 && v->timer < TM_N) dl[v->timer] = -1;
			break;
		case OUT_SYSLOG: mlog(LOG_NOTICE, "%s", v->text); break;
		case OUT_CALL_STARTED:
			wan_call_started(&wan, now_ms());
			wan_report();
			break;
		case OUT_CALL_ENDED: mlog(LOG_INFO, "call ended"); break;
		}
	}
}

/* Run the pending losses until none is left: each can cause the other
 * (port lost -> END to a dead trunkd; trunkd gone -> ATH with no port). */
static void settle(void)
{
	struct outs o;
	while (port_lost || cli_gone) {
		if (port_lost) {
			port_lost = false;
			tty_close();
			call_on_port_lost(&call, clk_now(), &o);
			exec_outs(&o);
		} else {
			cli_gone = false;
			close(cli);
			cli = -1;
			mlog(LOG_NOTICE, "trunkd gone");
			call_on_trunkd_gone(&call, clk_now(), &o);
			exec_outs(&o);
		}
	}
}

/* ---- timers -------------------------------------------------------------------------------- */

static bool uci_is(const char *key, const char *want)
{
	char out[64];
	const char *argv[] = { "uci", "-q", "get", key, NULL };
	if (run_wait(argv, out, sizeof out) != 0) return false;
	out[strcspn(out, "\r\n")] = 0;
	return !strcmp(out, want);
}

/* The same age rule as lock_fresh() in modem-restart. */
static bool modem_restart_running(void)
{
	struct stat st;
	long long age;
	if (stat(cfg.mrlock, &st) < 0 || !S_ISDIR(st.st_mode)) return false;
	age = (long long)time(NULL) - (long long)st.st_mtime;
	return age > -600 && age < 600;
}

/* TM_LTE_CHECK, 30 s after a call (R19). */
static void lte_check(void)
{
	bool lte = link_up(WWAN);
	wan_set_links(&wan, wan.fibre_up, lte, now_ms());
	if (lte) {
		wan_after_call_check(&wan, false, now_ms());
	} else if (uci_is("network.wwan.disabled", "1") || uci_is("network.wwan.auto", "0")) {
		mlog(LOG_NOTICE, "after call: %s down, wwan disabled; no ifup", WWAN);
		wan_after_call_check(&wan, false, now_ms());
	} else if (modem_restart_running()) {
		mlog(LOG_NOTICE, "after call: modem restart running; no ifup");
		wan_after_call_check(&wan, false, now_ms());
	} else {
		const char *argv[] = { cfg.ifup, "wwan", NULL };
		mlog(LOG_NOTICE, "after call: %s down; ifup wwan exit %d", WWAN, run_wait(argv, NULL, 0));
		wan_after_call_check(&wan, true, now_ms());
	}
	wan_report();
}

static void fire(int t)
{
	struct outs o;
	switch (t) {
	case TM_READY:
	case TM_HANGUP:
	case TM_DIAL:
	case TM_RECHECK:
		call_on_timer(&call, t, clk_now(), &o);
		exec_outs(&o);
		break;
	case TM_AUDIO_KILL:   /* only the adb child recorded at that AUDIO_STOP */
		if (kill_rec.adb > 0) audio_kill(kill_rec.adb, kill_rec.ready_pid);
		kill_rec.adb = 0;
		break;
	case TM_LTE_CHECK: lte_check(); break;
	case T_PHASE: phase_timer(); break;
	case T_REOPEN: tty_open(); break;
	}
}

static int poll_timeout(void)
{
	int64_t now = now_ms(), next = -1;
	for (int t = 0; t < T_N; t++)
		if (dl[t] >= 0 && (next < 0 || dl[t] < next)) next = dl[t];
	/* M1: a hold deadline that passed during blocking work gives 0, so the
	 * loop's wan_tick ends the hold now */
	return wan_timeout(&wan, now, next < 0 ? -1 : next <= now ? 0 :
			   next - now > INT_MAX ? INT_MAX : (int)(next - now));
}

/* ---- signals, edge client and listener ----------------------------------------------------- */

static void on_signals(void)
{
	struct signalfd_siginfo si;
	while (read(sfd, &si, sizeof si) == (ssize_t)sizeof si) {
		pid_t p;
		switch (si.ssi_signo) {
		case SIGCHLD:
			while ((p = waitpid(-1, NULL, WNOHANG)) > 0) {
				if (p == au.adb) au.adb = 0;
				if (p == kill_rec.adb) kill_rec.adb = 0;
			}
			break;
		case SIGUSR1: wan_read(true); break;
		case SIGUSR2: if (tty < 0) tty_open(); break;
		case SIGTERM:
		case SIGINT: quit = true; break;
		}
	}
}

static void cli_line(const char *line, void *ctx)
{
	struct edge_msg m;
	struct outs o;
	(void)ctx;
	if (cli_gone) return;
	if (edge_parse(line, &m) == E_UNKNOWN) {
		mlog(LOG_WARNING, "edge: ignored line: %.64s", line);
		return;
	}
	mlog(LOG_INFO, "edge < %s", line);
	if (m.kind == E_DIAL) {
		struct mt_conf conf;
		bool allowed;
		if (conf_load(cfg.conf, &conf) < 0)
			mlog(LOG_WARNING, "cannot read %s; using defaults", cfg.conf);
		allowed = dial_classify(m.a, &conf) != DIAL_RULE;
		if (!allowed)
			mlog(LOG_WARNING, "edge: dial refused by rule: %s (from %s)", m.a, m.b);
		call_set_dial_allowed(&call, allowed);
		{
			struct stat dst;
			bool dry = lstat(cfg.dryrun, &dst) == 0 && S_ISREG(dst.st_mode) && dst.st_uid == geteuid();
			call_set_dryrun(&call, dry);
		}
		/* P42: during the reopen's drain and probe every modem line goes
		 * to the probe, so a call placed then would run blind */
		call_set_modem(&call, tty >= 0 && !port_lost && phase == PH_RUN);
	}
	call_on_edge(&call, &m, clk_now(), &o);
	exec_outs(&o);
}

static void cli_readable(void)
{
	char buf[512];
	for (;;) {
		ssize_t k = recv(cli, buf, sizeof buf, MSG_DONTWAIT);
		if (k < 0 && errno == EINTR) continue;
		if (k < 0 && errno == EAGAIN) return;
		if (k <= 0) {
			cli_gone = true;
			return;
		}
		linebuf_feed(&cli_lb, buf, (size_t)k, cli_line, NULL);
		if (cli_gone) return;
	}
}

static void on_accept(void)
{
	char line[16];
	int fd = accept4(lsn, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (fd < 0) return;
	if (cli >= 0) {   /* R9: the new trunkd replaces the old one */
		mlog(LOG_NOTICE, "new trunkd connection replaces the old one");
		cli_gone = true;
		settle();
	}
	cli = fd;
	memset(&cli_lb, 0, sizeof cli_lb);
	mlog(LOG_NOTICE, "trunkd connected");
	edge_send("HELLO 1");
	edge_send(call_busy(&call) ? "STATE busy" : "STATE idle");
	wan_sent = wan_state(&wan, now_ms());
	snprintf(line, sizeof line, "WAN %s", wan_name(wan_sent));
	edge_send(line);
}

static int listen_on(int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port),
				 .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	int one = 1, fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 2) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* ---- start and stop ------------------------------------------------------------------------- */

static void load_config(void)
{
	struct mt_conf c;
	long port;
	char *e;

	cfg.tty = env_or("MOBILED_TTY", "/dev/ttyUSB0");
	cfg.adb = env_or("MOBILED_ADB", "/usr/bin/adb");
	cfg.notify = env_or("MOBILED_NOTIFY", "/usr/sbin/house-notify");
	cfg.ifstatus = env_or("MOBILED_IFSTATUS", "/sbin/ifstatus");
	cfg.ifup = env_or("MOBILED_IFUP", "/sbin/ifup");
	cfg.log = env_or("MOBILED_LOG", "/srv/log/mobiletrunk/calls.csv");
	cfg.flag = env_or("MOBILED_FLAG", "/tmp/mobile-call");
	cfg.dryrun = env_or("MOBILED_DRYRUN", "/tmp/mobiletrunk-dryrun");
	cfg.conf = env_or("MOBILED_CONF", "/etc/config/mobiletrunk");
	cfg.pidfile = env_or("MOBILED_PIDFILE", "/var/run/mobiled.pid");
	cfg.mrlock = env_or("MOBILED_MRLOCK", "/var/run/modem-restart.lock");
	port = strtol(env_or("MOBILED_PORT", "4581"), &e, 10);
	cfg.port = (*e || port < 1 || port > 65535) ? 4581 : (int)port;
	cfg.to_stderr = getenv("MOBILED_STDERR") != NULL;

	if (conf_load(cfg.conf, &c) < 0) mlog(LOG_WARNING, "cannot read %s; using defaults", cfg.conf);
	snprintf(fibre, sizeof fibre, "%s", c.fibre);
}

static void shutdown_now(void)
{
	struct outs o;
	mlog(LOG_NOTICE, "stopping");
	if (call_busy(&call)) {
		if (tty >= 0) at_write("ATH");
		/* M7: the call still gets its row (failed), END, flag cleared and,
		 * if it was an unanswered incoming call, its mail */
		call_on_port_lost(&call, clk_now(), &o);
		exec_outs(&o);
	}
	if (au.adb > 0) kill(au.adb, SIGTERM);
	if (kill_rec.adb > 0 && kill_rec.adb != au.adb) kill(kill_rec.adb, SIGTERM);
	unlink(cfg.pidfile);
	closelog();
}

int main(void)
{
	FILE *pf;

	openlog("mobiled", LOG_PID, LOG_DAEMON);
	signal(SIGPIPE, SIG_IGN);   /* children get it back (proc.c) */
	load_config();
	for (int t = 0; t < T_N; t++) dl[t] = -1;
	sfd = signals_fd();
	if (sfd < 0) {
		mlog(LOG_ERR, "signalfd: %m");
		return 1;
	}
	lsn = listen_on(cfg.port);
	if (lsn < 0) {
		mlog(LOG_ERR, "cannot listen on 127.0.0.1:%d: %m", cfg.port);
		return 1;
	}
	if ((pf = fopen(cfg.pidfile, "we"))) {
		fprintf(pf, "%d\n", (int)getpid());
		fclose(pf);
	}
	mkdir_p(cfg.log);
	/* M9: no call can be live in a mobiled that has just started */
	if (unlink(cfg.flag) < 0 && errno != ENOENT) mlog(LOG_WARNING, "unlink %s: %m", cfg.flag);
	call_init(&call);
	wan_read(true);
	wan_sent = wan_state(&wan, now_ms());
	mlog(LOG_NOTICE, "started: fibre iface %s, WAN %s", fibre, wan_name(wan_sent));
	tty_open();

	while (!quit) {
		struct pollfd p[5];
		int n = 0, i_sig, i_tty = -1, i_au = -1, i_cli = -1, i_lsn = -1;
		p[i_sig = n++] = (struct pollfd){ sfd, POLLIN, 0 };
		if (tty >= 0) p[i_tty = n++] = (struct pollfd){ tty, POLLIN, 0 };
		if (au.fd >= 0) p[i_au = n++] = (struct pollfd){ au.fd, POLLIN, 0 };
		if (cli >= 0) p[i_cli = n++] = (struct pollfd){ cli, POLLIN, 0 };
		if (started) p[i_lsn = n++] = (struct pollfd){ lsn, POLLIN, 0 };

		if (poll(p, (nfds_t)n, poll_timeout()) < 0 && errno != EINTR) {
			mlog(LOG_ERR, "poll: %m");
			return 1;
		}
		if (p[i_sig].revents) on_signals();
		if (quit) break;

		/* P18: expire the WAN hold before anything reads the state. */
		wan_tick(&wan, now_ms());
		wan_report();
		for (int t = 0; t < T_N; t++) {
			if (dl[t] < 0 || dl[t] > now_ms()) continue;
			dl[t] = -1;
			fire(t);
			settle();
		}
		/* fds below may have been closed or replaced by a timer above */
		if (i_tty >= 0 && tty == p[i_tty].fd && p[i_tty].revents) tty_readable(p[i_tty].revents);
		settle();
		if (i_au >= 0 && au.fd == p[i_au].fd && p[i_au].revents) audio_readable();
		settle();
		if (i_cli >= 0 && cli == p[i_cli].fd && p[i_cli].revents) cli_readable();
		settle();
		if (i_lsn >= 0 && p[i_lsn].revents) on_accept();
		settle();
	}
	shutdown_now();
	return 0;
}
