/* The service around the menu (menu.h).
 *
 * One poll() loop over the signalfd, the listening socket and at most two
 * calls. Asterisk connects for each call (AudioSocket, asock.h), sends the
 * caller's ID first, then sound and keys. Everything has a deadline
 * (CLOCK_MONOTONIC, ms) that is looked at with every frame of sound, so with
 * a call up the loop turns every 20 ms; without one it sleeps, and only
 * renews the ready file now and then (admin.h) while the menu is open.
 *
 * Nothing here waits: sockets don't block, programs run beside the loop, and
 * files are written after the sound that is due. The one long step is a PIN
 * check (about 0.15 s on the router). It is done in the loop on purpose: from
 * the '#' to the promise nothing else may happen, or two callers could both
 * hear "I'll restart it". */
#define _GNU_SOURCE	/* accept4, explicit_bzero */
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "admin.h"
#include "asked.h"
#include "asock.h"
#include "caller.h"
#include "fileio.h"
#include "hclog.h"
#include "mask.h"
#include "menu.h"
#include "people.h"
#include "player.h"
#include "reader.h"
#include "rules.h"
#include "serve.h"
#include "tell.h"

#define CALLS		2
#define FRAME_MS	20
#define CATCH_UP	10	/* frames at most after a stall */
#define ID_MS		5000	/* the ID must come by then */
#define END_MS		30000	/* the goodbye takes no longer, whatever is wrong */
#define HANGUP_MS	2000	/* then Asterisk has closed, or this side does */
#define LOOK_MS		1000	/* how often a waiting restart is looked at */
#define BEAT_MS		4000	/* how often the ready file is renewed */
/* one turn may take several seconds (a history that somebody else has locked) */
_Static_assert(2 * BEAT_MS < HC_READY_S * 1000, "a busy service would look stuck");
/* read of one call before the others get a turn */
#define FRAMES_A_TURN	50
#define BYTES_A_TURN	(FRAMES_A_TURN * (3 + PLAYER_BYTES))
#define SNDBUF		8192	/* about half a second: a stalled peer isn't sent old speech later */

struct call {
	int fd;			/* -1 = no call */
	struct as_rx rx;
	struct player sound;
	struct caller phone;
	char id[9], name[25];	/* the person, empty if nobody has this phone */
	struct menu menu;
	bool started;		/* the ID has come */
	bool ending;		/* the goodbye is being said */
	bool asked;		/* for the restart that is waiting */
	int64_t frame_at;
	int64_t id_by, key_by, menu_by, close_by;	/* close_by: only while ending */
};

static struct hc_paths paths;
static struct call calls[CALLS];
static int lsn = -1, sfd = -1;
static bool quit;
static bool may_open;		/* the menu is on and somebody has a PIN */
static int64_t look_at;		/* when the waiting restart is looked at next */
static bool beating;		/* the ready file is there and wants to be renewed */
static int64_t beat_at;
static int told_places;		/* what it says */

static int64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* A wait of the menu; shortened only in the test build. */
static int64_t wait_ms(int64_t ms)
{
#ifdef HC_TEST
	if (getenv("HOUSECALL_TEST_FAST"))
		return ms / 20;
#endif
	return ms;
}

/* --- the settings and the ready file --- */

/* As people_load(); says so if the list can't be trusted. */
static int load_people(struct people *all)
{
	int r = people_load(paths.people, all);

	if (r < 0)
		hc_log(LOG_WARNING, "%s is damaged or not safe to use: nobody gets in", paths.people);
	return r;
}

static void read_settings(void)
{
	struct mt_conf conf;
	struct people all;

	if (conf_load(paths.conf, &conf) < 0)
		hc_log(LOG_WARNING, "can't read %s: the menu is off", paths.conf);
	load_people(&all);
	may_open = false;
	for (int i = 0; i < all.n; i++)
		if (all.p[i].hash[0])
			may_open = conf.house_menu;
}

static int free_places(void)
{
	int n = 0;

	for (int i = 0; i < CALLS; i++)
		n += calls[i].fd < 0;
	return n;
}

static int put_ready(void)
{
	told_places = free_places();
	beat_at = now_ms() + BEAT_MS;
	return hc_ready_put(&paths, told_places);
}

/* `housecall door` lets callers in only while this file names us. Always
 * written anew: `admin off` removes it as well. */
static void set_ready(void)
{
	if (hc_run_make(&paths))
		hc_log(LOG_ERR, "can't make %s", paths.run);
	beating = may_open;
	if (may_open ? put_ready() : unlink(paths.ready) && errno != ENOENT)
		hc_log(LOG_ERR, "can't %s %s: after %d s nobody gets in", may_open ? "write" : "remove",
		       paths.ready, HC_READY_S);
	else
		hc_log(LOG_NOTICE, "the menu is %s", may_open ? "open" : "closed: off, or nobody has a PIN");
}

/* Renewed, never made: `admin off` removes it and means it, also if the reload
 * that comes with it gets lost. */
static void keep_ready(void)
{
	static bool failed;

	if (!beating || (told_places == free_places() && now_ms() < beat_at))
		return;
	if (access(paths.ready, F_OK)) {
		beating = false;
		return;
	}
	bool ok = !put_ready();
	if (!ok && !failed)
		hc_log(LOG_ERR, "can't renew %s: until that works, nobody gets in", paths.ready);
	failed = !ok;
}

/* --- a call --- */

static void call_over(struct call *c, const char *why)
{
	hc_log(LOG_INFO, "call over: %s", why);
	close(c->fd);
	player_close(&c->sound);
	explicit_bzero(c, sizeof *c);	/* rx and menu held keys */
	c->fd = -1;
	look_at = 0;			/* a restart may have waited for this */
}

/* What every function of menu.h asks for, except the PIN check. */
static void carry_out(struct call *c, const struct menu_out *o)
{
	int64_t now = now_ms();

	if (o->hush)
		player_stop(&c->sound);
	if (o->say.n)
		player_say(&c->sound, &o->say);
	c->key_by = now + wait_ms(MENU_KEY_MS);
	if (o->end) {
		c->ending = true;
		c->close_by = now + wait_ms(END_MS);
	}
}

static void on_id(struct call *c)
{
	const struct person *who;
	struct people all;
	struct menu_out o;
	bool known, locked;
	int r;

	if (c->rx.len != 16 || caller_from_uuid(c->rx.buf, &c->phone)) {
		call_over(c, "it began with something else than an ID of ours");
		return;
	}
	r = load_people(&all);		/* empty if it can't be trusted */
	who = people_by_caller(&all, &c->phone);
	known = who && who->hash[0];	/* without a PIN nobody can get in */
	if (known) {
		strcpy(c->id, who->id);
		strcpy(c->name, who->name);
	}
	locked = known && tries_left(paths.tries, who->id, hc_uptime(&paths)) != 0;
	hc_log(LOG_NOTICE, "call from %s, %s%s", c->phone.num,
	       who ? who->name : r < 0 ? "not looked up" : "a phone of nobody",
	       locked ? ", locked" : who && !known ? ", who has no PIN" : "");
	/* no row if the list is damaged or only the PIN is missing: the history
	 * has no true word for that */
	if (locked)
		tell_row(c->name, c->phone.num, "call", "locked");
	else if (!who && r >= 0)
		tell_row("", c->phone.num, "call", "unknown-phone");
	c->started = true;
	menu_start(&c->menu, known, locked, known && who->may_restart, &o);
	carry_out(c, &o);
}

static void mail_locked(const struct call *c)
{
	char phone[25], at[32], subject[64], body[200];

	mask_digits(c->phone.num, phone, sizeof phone);
	tell_at(at, sizeof at, "%Y-%m-%d %H:%M");
	snprintf(subject, sizeof subject, "Phone menu locked for %s", c->name);
	snprintf(body, sizeof body, "%d wrong PINs in a row, the last one from %s%s. "
		 "For %s the menu stays locked for one hour.", HC_LOCK_AFTER, phone, at, c->name);
	tell_mail("housecall-lock", subject, body);
}

/* Everything is read anew: between two keys the owner can have changed it. */
static enum pin_result check_pin(struct call *c, const char *pin)
{
	const struct person *who;
	struct people all;
	int64_t up;
	int wrong;

	if (load_people(&all) < 0)
		return PIN_GONE;
	who = people_by_id(&all, c->id);
	if (!who || !who->hash[0] || people_by_caller(&all, &c->phone) != who ||
	    (c->menu.st == MS_CONFIRM && !who->may_restart)) {
		hc_log(LOG_NOTICE, "%s may no longer do this from this phone", c->name);
		return PIN_GONE;
	}
	strcpy(c->name, who->name);
	up = hc_uptime(&paths);
	if (tries_left(paths.tries, c->id, up) != 0)
		return PIN_NOW_LOCKED;
	if (pin_matches(who, pin)) {
		if (tries_clear(paths.tries, c->id))
			hc_log(LOG_WARNING, "can't clear the wrong tries of %s", c->name);
		return PIN_OK;
	}
	wrong = tries_wrong(paths.tries, c->id, up);
	if (wrong == HC_LOCK_AFTER)
		mail_locked(c);
	return wrong < 0 || wrong >= HC_LOCK_AFTER ? PIN_NOW_LOCKED : PIN_WRONG;
}

/* The row for a checked PIN. Not from the menu's event: that is the same for
 * "locked just now" and "locked before", and for "gone" and "never known". */
static void pin_row(const struct call *c, enum pin_result r, bool confirming)
{
	const char *num = c->phone.num;

	switch (r) {
	case PIN_OK:
		tell_row(c->name, num, confirming ? "restart" : "status", confirming ? "confirmed" : "heard");
		break;
	case PIN_WRONG:
		tell_row(c->name, num, "pin", "wrong");
		break;
	case PIN_NOW_LOCKED:
		tell_row(c->name, num, "pin", "now-locked");
		break;
	case PIN_GONE:	/* only in the log: the history has no true word for it */
		break;
	}
}

/* true if a PIN was checked: that took a while */
static bool on_key(struct call *c, char key)
{
	enum ask_result can = asked_can();
	bool confirming = c->menu.st == MS_CONFIRM, checked = false;
	struct menu_out o;
	struct facts f;

	facts_read(&paths.facts, &f);
	menu_key(&c->menu, key, &f, can, &o);
	carry_out(c, &o);
	if (o.ev == EV_ASKED)
		tell_row(c->name, c->phone.num, "restart", "asked");
	if (o.pin[0]) {
		enum pin_result r = check_pin(c, o.pin);

		explicit_bzero(o.pin, sizeof o.pin);
		pin_row(c, r, confirming);
		menu_pin(&c->menu, r, &f, &o);
		carry_out(c, &o);
		if (o.confirm) {	/* menu_key() saw to it that `can` was ASK_OK */
			asked_for(c->name, c->phone.num);
			c->asked = true;
		}
		checked = true;
	}
	explicit_bzero(&o, sizeof o);
	return checked;
}

static void on_readable(struct call *c)
{
	int room = BYTES_A_TURN;

	for (int i = 0; i < FRAMES_A_TURN; i++) {
		bool checked = false;
		int r = read_frame(c->fd, &c->rx, &room);

		if (!r)
			return;
		if (r < 0 || c->rx.hdr[0] == AS_HANGUP) {
			call_over(c, "Asterisk closed it");
			return;
		}
		if (c->rx.hdr[0] == AS_UUID && !c->started) {
			on_id(c);
			if (c->fd < 0)
				return;
		} else if (c->rx.hdr[0] == AS_DTMF) {
			if (c->started && c->rx.len == 1)
				checked = on_key(c, (char)c->rx.buf[0]);
			explicit_bzero(c->rx.buf, (size_t)c->rx.len);
		}
		if (checked)
			return;		/* the sound first; poll() says that there is more */
	}
}

/* The frames that are due. */
static void send_sound(struct call *c)
{
	int64_t now = now_ms();

	for (int n = 0; now >= c->frame_at; n++, c->frame_at += FRAME_MS) {
		if (n == CATCH_UP) {
			c->frame_at = now + FRAME_MS;
			return;
		}
		if (c->ending && !player_busy(&c->sound)) {
			int64_t by = now + wait_ms(HANGUP_MS);

			if (by < c->close_by)	/* once: later it is later */
				c->close_by = by;
			player_hangup(&c->sound, c->fd);
			continue;
		}
		player_frame(&c->sound, paths.voice, c->fd);
		if (player_busy(&c->sound))
			c->key_by = now + wait_ms(MENU_KEY_MS);
	}
}

static void on_time(struct call *c)
{
	int64_t now = now_ms();
	struct menu_out o;
	struct facts f;

	if (!c->started) {
		if (now >= c->id_by)
			call_over(c, "no ID came");
	} else if (c->ending) {
		if (now >= c->close_by)
			call_over(c, "closed after the goodbye");
	} else if (now >= c->menu_by) {
		menu_time_up(&c->menu, &o);
		carry_out(c, &o);
	} else if (now >= c->key_by && !player_busy(&c->sound)) {
		facts_read(&paths.facts, &f);
		menu_silence(&c->menu, &f, &o);
		carry_out(c, &o);
	}
}

static void on_accept(void)
{
	int fd, one = 1, room = SNDBUF;

	while ((fd = accept4(lsn, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC)) >= 0) {
		int64_t now = now_ms();
		struct call *c = calls;

		while (c < calls + CALLS && c->fd >= 0)
			c++;
		if (c == calls + CALLS) {
			hc_log(LOG_WARNING, "one call too many: closed at once");
			close(fd);
			continue;
		}
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
		setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
		c->fd = fd;
		player_open(&c->sound);
		c->frame_at = now;
		c->id_by = now + wait_ms(ID_MS);
		c->menu_by = now + wait_ms(MENU_TOTAL_MS);
	}
}

/* --- the loop --- */

static void reap(void)
{
	int status;
	pid_t pid;

	/* several ends can come as one signal */
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
		if (!asked_ended(pid, status))
			tell_ended(pid, status);
}

static void on_signals(void)
{
	struct signalfd_siginfo si;

	while (read(sfd, &si, sizeof si) == (ssize_t)sizeof si) {
		if (si.ssi_signo == SIGCHLD) {
			reap();
		} else if (si.ssi_signo == SIGHUP) {
			read_settings();
			set_ready();
		} else {
			quit = true;
		}
	}
}

static int signals_open(void)
{
	sigset_t s;

	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_DFL);	/* ignored, it would hide how a child ended */
	sigemptyset(&s);
	sigaddset(&s, SIGTERM);
	sigaddset(&s, SIGINT);
	sigaddset(&s, SIGHUP);
	sigaddset(&s, SIGCHLD);
	if (sigprocmask(SIG_BLOCK, &s, NULL))
		return -1;
	return signalfd(-1, &s, SFD_NONBLOCK | SFD_CLOEXEC);
}

static void look_after_restart(void)
{
	bool call_up = false;

	if (!asked_busy() || now_ms() < look_at)
		return;
	for (int i = 0; i < CALLS; i++)
		call_up |= calls[i].asked;
	asked_step(call_up);
	look_at = now_ms() + wait_ms(LOOK_MS);
}

static int poll_timeout(void)
{
	int64_t next = -1, now = now_ms();

	if (asked_busy())
		next = look_at;
	if (beating && (next < 0 || beat_at < next))
		next = beat_at;
	for (int i = 0; i < CALLS; i++)
		if (calls[i].fd >= 0 && (next < 0 || calls[i].frame_at < next))
			next = calls[i].frame_at;
	if (next < 0)
		return -1;
	return next > now ? (int)(next - now) : 0;
}

/* One turn. false if poll() fails. */
static bool turn(void)
{
	struct pollfd p[2 + CALLS] = { { sfd, POLLIN, 0 }, { lsn, POLLIN, 0 } };

	for (int i = 0; i < CALLS; i++)
		p[2 + i] = (struct pollfd){ calls[i].fd, POLLIN, 0 };	/* -1: skipped */
	if (poll(p, 2 + CALLS, poll_timeout()) < 0 && errno != EINTR) {
		hc_log(LOG_ERR, "poll: %m");
		return false;
	}
	if (p[0].revents)
		on_signals();
	if (quit)
		return true;	/* nothing new is begun */
	for (int i = 0; i < CALLS; i++) {
		if (calls[i].fd >= 0 && p[2 + i].revents)
			on_readable(&calls[i]);
		/* for both: this one may have checked a PIN */
		for (int j = 0; j < CALLS; j++)
			if (calls[j].fd >= 0)
				send_sound(&calls[j]);
	}
	for (int i = 0; i < CALLS; i++)
		if (calls[i].fd >= 0)
			on_time(&calls[i]);
	if (p[1].revents)
		on_accept();
	look_after_restart();
	keep_ready();
	tell_rows();
	return true;
}

int serve_main(void)
{
	const char *port = getenv("HOUSECALL_PORT");
	char addr[32];
	bool ok = true;

	hc_log_open();
	if (hc_paths_fill(&paths)) {
		hc_log(LOG_ERR, "the name of the folder for running files is too long");
		return 1;
	}
	for (int i = 0; i < CALLS; i++)
		calls[i].fd = -1;
	/* First of all: a reload that comes from now on is kept until the loop
	 * runs, so a setting that is changed meanwhile isn't missed. */
	sfd = signals_open();
	if (sfd < 0) {
		hc_log(LOG_ERR, "signalfd: %m");
		return 1;
	}
	read_settings();
	tell_open(&paths);
	asked_open(&paths);
	snprintf(addr, sizeof addr, "127.0.0.1:%.5s", port ? port : "4583");
	lsn = as_listen(addr);
	if (lsn < 0) {
		hc_log(LOG_ERR, "can't listen on %s: %m", addr);
		return 1;
	}
	hc_log(LOG_NOTICE, "started on %s", addr);
	set_ready();

	while (!quit && ok)
		ok = turn();

	unlink(paths.ready);
	asked_stop();
	for (int i = 0; i < CALLS; i++)
		if (calls[i].fd >= 0)
			call_over(&calls[i], "stopping");
	tell_rows();
	hc_log(LOG_NOTICE, "stopped");
	return ok ? 0 : 1;
}
