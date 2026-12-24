/* trunkd: the I/O shell around the call machine (trunk.h).
 *
 * One poll() loop over the signalfd, the websocket listener, two Asterisk
 * connection slots and the edge client to mobiled. Asterisk's outbound ARI
 * websocket connects here. A connection counts only once it registers the
 * app (ApplicationRegistered for mobiletrunk within 5 s); it then replaces
 * the registered one and the machine starts afresh. Until then the old one
 * stays in charge.
 *
 * Every machine output joins one FIFO and is carried out strictly in order
 * (trunk.h): REST requests one at a time, each waiting for its RESTResponse
 * (10 s), with the edge lines, timers and log lines queued behind them.
 * Outputs queued for a connection die with it: requests when Asterisk's goes,
 * edge lines when mobiled's goes. Timers are deadlines (CLOCK_MONOTONIC, ms);
 * with nothing pending poll() waits forever. */
#define _GNU_SOURCE
#include "ari.h"
#include "edge.h"
#include "linebuf.h"
#include "mask.h"
#include "rules.h"
#include "trunk.h"
#include "ws.h"
#include <arpa/inet.h>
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
#include <sys/time.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define APP        "mobiletrunk"
#define REST_MS    10000   /* R5: a request unanswered this long has failed */
#define HEAD_MS    5000    /* P37: a new connection must send its request head by then */
#define REG_MS     5000    /* and, once upgraded, register the app by then */
#define PRE_MAX    4       /* P37: connections not yet past the upgrade check */
#define RETRY_MS   5000    /* R9: edge reconnect, only while it is down */
#define SNDTIMEO_S 2       /* P28b: no websocket write blocks longer */
#define HEAD_MAX   4096    /* HTTP upgrade request head */
#define QMAX       128     /* queued outputs (a list is at most 16) */
#define STOP_MS    2000    /* P44: at SIGTERM, finish the queue this long at most */
#define REQ_MAX    8192    /* one RESTRequest message */

static struct {
	int port;
	struct sockaddr_in edge;
	char edge_name[64];
	const char *conf, *wsconf, *dump;
	bool to_stderr;   /* TRUNKD_STDERR: log to stderr instead of syslog (tests) */
} cfg;

static struct trunk tr;
static struct mt_conf conf;    /* last loaded (P34) */
static bool second_logged;     /* "second ... ignored" logged for this call */
static int64_t tmr[TT_COUNT];      /* TT_SAFETY, TT_BUSY, TT_DIRECT deadlines (mono ms), -1 = off */
static uint64_t tmr_seq[TT_COUNT]; /* the seq of the TO_TIMER that armed it (M2) */
static int sfd = -1, lsn = -1;
static bool quit;
static bool stopping;          /* P44: SIGTERM came; finishing the queue first */
static int64_t stop_dl = -1;

/* ---- logging (R15: digit runs of 7+ masked; ids mt<seq>-… are too; pressed
 * keys never shown) ---- */

__attribute__((format(printf, 2, 3)))
static void tlog(int prio, const char *fmt, ...)
{
	char raw[512], msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(raw, sizeof raw, fmt, ap);
	va_end(ap);
	mask_digits(raw, msg, sizeof msg);   /* masked text passes unchanged */
	mask_keys(msg);
	if (cfg.to_stderr) fprintf(stderr, "trunkd: %s\n", msg);
	else syslog(prio, "%s", msg);
}

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const char *env_or(const char *name, const char *def)
{
	const char *v = getenv(name);
	return v && *v ? v : def;
}

/* P34: read before every RING and StasisStart; other events use the last
 * one. A -1 load still leaves the defaults in conf. */
static void load_conf(void)
{
	if (conf_load(cfg.conf, &conf) < 0) tlog(LOG_WARNING, "cannot read %s; using defaults", cfg.conf);
	if (conf.second_rejected && !second_logged) {
		tlog(LOG_WARNING, "second phone setting invalid: ignored");
		second_logged = true;
	}
}

/* TRUNKD_DUMP: one line per received ARI message, digit runs masked. */
static void dump(const uint8_t *data, size_t n)
{
	char *raw, *out;
	size_t l;
	int fd;

	if (!cfg.dump) return;
	raw = malloc(n + 2);
	out = malloc(n + 2);
	if (raw && out) {
		for (size_t i = 0; i < n; i++)
			raw[i] = data[i] == '\n' || data[i] == '\r' || !data[i] ? ' ' : (char)data[i];
		raw[n] = 0;
		mask_digits(raw, out, n + 1);   /* 1:1, so it fits */
		mask_keys(out);                 /* never longer */
		l = strlen(out);
		out[l] = '\n';
		fd = open(cfg.dump, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
		if (fd < 0 || write(fd, out, l + 1) != (ssize_t)(l + 1)) tlog(LOG_WARNING, "dump %s: %m", cfg.dump);
		if (fd >= 0) close(fd);
	}
	free(raw);
	free(out);
}

/* ---- the output FIFO ------------------------------------------------------ */

/* list: which trunk_on_* call made it (the drop set is "same list"). */
struct qitem { struct tout o; uint64_t list; };
static struct qitem q[QMAX];
static int qhead, qlen;
static uint64_t lists;
#define QAT(i) q[(qhead + (i)) % QMAX]

/* The request sent and not yet answered: nothing behind it runs. Its own
 * tout (seq included) is kept for the failure callback (P33). */
static struct { bool on; struct qitem it; char id[24]; int64_t dl; } fl;
static uint64_t reqs;

/* One list, whole; the caller made sure it fits. */
static void q_push_list(const struct touts *o)
{
	uint64_t list = ++lists;
	for (int i = 0; i < o->n && qlen < QMAX; i++) {
		QAT(qlen).o = o->v[i];
		QAT(qlen).list = list;
		qlen++;
	}
}

static void q_pop(struct qitem *it)
{
	*it = QAT(0);
	qhead = (qhead + 1) % QMAX;
	qlen--;
}

static void make_room(int need);

/* Every list goes in whole: a list's tail may hold the HANGUP of a call it
 * ends. One that does not fit is an overflow (P45): treated like a
 * websocket reset (make_room), the list queued whole, and then a call still
 * held ends with its own HANGUP and DELETEs, since the dropped requests and
 * DIAL never went out. Leaked Asterisk channels are the right trade against
 * a paid call nobody is on. */
static void enqueue(const struct touts *o)
{
	struct touts w;

	if (qlen + o->n <= QMAX) {
		q_push_list(o);
		return;
	}
	make_room(o->n + TRUNK_OUTS_MAX);
	q_push_list(o);
	trunk_on_ws_connected(&tr, &w);
	q_push_list(&w);   /* fits: make_room counted it */
}

/* Every machine call ends here. */
static void machine_done(const struct touts *o)
{
	enqueue(o);
	if (tr.st == TS_NONE) second_logged = false;   /* the call is over */
}

/* Remove every queued output drop() picks; the rest keep their order.
 * Returns how many went. */
static int q_drop(bool (*drop)(const struct qitem *, uint64_t), uint64_t arg)
{
	int n = 0, i;
	for (i = 0; i < qlen; i++) {
		if (drop(&QAT(i), arg)) continue;
		if (n != i) QAT(n) = QAT(i);
		n++;
	}
	i = qlen - n;
	qlen = n;
	return i;
}

static bool same_list(const struct qitem *it, uint64_t list) { return it->list == list; }
static bool is_edge(const struct qitem *it, uint64_t u) { (void)u; return it->o.kind == TO_EDGE; }

/* P28c-b, what a ws reset drops: every request, and every edge line but
 * HANGUP (with or without "failed"). */
static bool reset_drops(const struct qitem *it, uint64_t u)
{
	struct edge_msg m;
	(void)u;
	if (it->o.kind == TO_REST) return true;
	return it->o.kind == TO_EDGE && edge_parse(it->o.text, &m) != E_HANGUP;
}

static bool syslog_now(const struct qitem *it, uint64_t u)
{
	(void)u;
	if (it->o.kind != TO_SYSLOG) return false;
	tlog(LOG_NOTICE, "%s", it->o.text);   /* logged early, never lost */
	return true;
}

static void exec_now(const struct qitem *it);

/* P45: room for need more outputs. First what a ws reset drops (P28c-b):
 * every queued request and every edge line but HANGUP; the request in
 * flight is left alone and its answer handled as usual. Timers, cancels
 * (a lost cancel is M2's bug) and HANGUPs always stay. If that is not
 * enough, log lines are logged now; then the oldest outputs run now, in
 * order: only HANGUPs, timers and cancels are left, and none of them waits
 * for a request any more (no DIAL is left queued for a HANGUP to overtake). */
static void make_room(int need)
{
	struct qitem it;
	int n = q_drop(reset_drops, 0);

	tlog(LOG_ERR, "output queue full: %d queued requests and edge lines dropped; a call held ends", n);
	if (qlen + need > QMAX) q_drop(syslog_now, 0);
	while (qlen && qlen + need > QMAX) {
		q_pop(&it);
		exec_now(&it);
	}
}

/* A request failed: non-2xx, its 10 s ran out, or no Asterisk (P35).
 * Answer, externalMedia, bridge and addChannel each enable the rest of
 * their list, so that rest goes first (trunk.h). The machine gets the
 * request's own seq, never the current one (P33): the call that sent it may
 * have ended, and its failure must not end the next call. */
static void rest_failed(const struct qitem *it, const char *why)
{
	struct touts o;
	int n;

	tlog(LOG_WARNING, "ARI %s %s failed: %s", it->o.method, it->o.uri, why);
	switch (it->o.tag) {
	case RQ_ANSWER:
	case RQ_EXTMEDIA:
	case RQ_BRIDGE:
	case RQ_ADD:
		n = q_drop(same_list, it->list);
		if (n) tlog(LOG_NOTICE, "%d outputs that depend on it dropped", n);
		break;
	default:
		break;
	}
	trunk_on_rest_failed(&tr, it->o.tag, it->o.seq, &o);
	machine_done(&o);
}

/* ---- Asterisk connections --------------------------------------------------- */

/* Upgraded connections: the registered one, and one waiting to register. */
enum cst { C_WAITREG, C_ACTIVE };

struct conn {
	int fd;                  /* -1 = slot free */
	enum cst st;
	int64_t dl;              /* C_WAITREG: closed if not registered by then */
	struct ws_reader *rd;    /* ~320 KiB: heap, never the stack (P28a) */
};

static struct conn slot[2] = { { .fd = -1 }, { .fd = -1 } };
/* act: the registered connection; pend: a newer one, not registered yet.
 * Only a connection that passed the upgrade check can take pend (P37). */
static struct conn *act = &slot[0], *pend = &slot[1];
static bool ws_lost;   /* act was lost: ws_reset() runs next */

/* P37: connections whose request head is not checked yet. Each holds only
 * its head buffer (the reader comes with the 101) and has its own deadline;
 * when all are taken, a new connection closes the oldest. So a local client
 * looping connects can neither evict an upgraded connection nor lock
 * Asterisk out by holding every slot. */
static struct pre {
	int fd;                  /* -1 = slot free */
	char head[HEAD_MAX + 1];
	size_t hlen;
	int64_t dl;              /* closed if the head is not complete by then */
	uint64_t order;          /* accept order: lowest = oldest */
} pre[PRE_MAX] = { { .fd = -1 }, { .fd = -1 }, { .fd = -1 }, { .fd = -1 } };
static uint64_t accepts;

static void pre_close(struct pre *p, const char *why)
{
	if (p->fd < 0) return;
	if (why) tlog(LOG_NOTICE, "ARI: connection closed before the upgrade: %s", why);
	close(p->fd);
	p->fd = -1;
}

static void conn_close(struct conn *c)
{
	if (c->fd < 0) return;
	close(c->fd);
	c->fd = -1;
	free(c->rd);
	c->rd = NULL;
}

static void conn_lost(struct conn *c, const char *why)
{
	if (c->fd < 0) return;
	tlog(c == act ? LOG_WARNING : LOG_NOTICE, "ARI %s connection closed: %s",
	     c == act ? "registered" : "new", why);
	if (c == act) ws_lost = true;
	conn_close(c);
}

/* One unfragmented frame. A failed or short write closes the connection. */
static int ws_send(struct conn *c, int opcode, const void *data, size_t n)
{
	uint8_t buf[REQ_MAX + 16];
	size_t len = ws_frame_build(opcode, data, n, buf, sizeof buf);

	if (c->fd < 0) return -1;
	if (!len || send(c->fd, buf, len, MSG_NOSIGNAL) != (ssize_t)len) {
		conn_lost(c, len ? "write failed" : "frame too large");
		return -1;
	}
	return 0;
}

/* The registered connection is gone or replaced (P28c-b). Requests queued
 * for it, and the one in flight, die with it, unanswered and not failed.
 * Edge lines die too, except HANGUP: abort_call emits HANGUP before its
 * DELETEs, so an ended call's HANGUP can wait behind a request, and with
 * the machine idle again nothing else would hang up that SIM call (the
 * edge stays up, so mobiled's own trunkd-gone hangup never fires). A spare
 * HANGUP to an idle mobiled does nothing (mobiled/call.c on_hangup); a DIAL
 * or ANSWER of a call Asterisk lost must never reach it. Timers and log
 * lines stay in order. Then the machine starts afresh: a call still up
 * ends, with its own HANGUP. */
static void ws_reset(void)
{
	struct touts o;
	int n = q_drop(reset_drops, 0) + fl.on;

	fl.on = false;
	if (n) tlog(LOG_NOTICE, "ARI: %d queued outputs dropped", n);
	trunk_on_ws_connected(&tr, &o);
	machine_done(&o);
}

/* c registered the app: it replaces the registered one. Runs while c's
 * message is being handled; c stays valid (only pointers swap). */
static void promote(struct conn *c)
{
	struct conn *old = act;

	if (old->fd >= 0) tlog(LOG_NOTICE, "ARI: the new connection replaces the registered one");
	conn_close(old);
	act = c;
	pend = old;
	c->st = C_ACTIVE;
	c->dl = -1;
	tlog(LOG_NOTICE, "ARI app registered: connection active");
	ws_lost = false;   /* ws_reset runs now, before c's next message */
	ws_reset();
}

static void rest_response(const struct ari_event *e)
{
	struct qitem it = fl.it;
	char why[32];

	if (!fl.on || strcmp(e->request_id, fl.id)) {   /* e.g. one that timed out */
		tlog(LOG_INFO, "ARI response %.39s matches no request in flight", e->request_id);
		return;
	}
	fl.on = false;
	if (e->status >= 200 && e->status < 300) return;
	if (e->status == 404 && !strcmp(it.o.method, "DELETE")) return;   /* gone already */
	snprintf(why, sizeof why, "status %d", e->status);
	rest_failed(&it, why);
}

static void ari_text(struct conn *c, const uint8_t *data, size_t n)
{
	struct ari_event e;
	struct touts o;

	dump(data, n);
	if (ari_parse((const char *)data, n, &e) < 0) {
		tlog(LOG_WARNING, "ARI: malformed message ignored");
		return;
	}
	if (stopping && e.type != ARI_REST_RESPONSE) return;   /* P44: no new call now */
	if (c->st == C_WAITREG) {   /* nothing counts before the registration */
		if (e.type == ARI_APP_REGISTERED && !strcmp(e.app, APP)) promote(c);
		return;
	}
	switch (e.type) {
	case ARI_REST_RESPONSE:
		rest_response(&e);
		return;
	case ARI_APP_REGISTERED:    /* this connection has it already */
		return;
	case ARI_STASIS_START:
		load_conf();
		break;
	default:
		break;
	}
	trunk_on_ari(&tr, &e, &conf, &o);
	machine_done(&o);
}

/* Every complete message in c's reader; stops if c closes. */
static void ws_drain(struct conn *c)
{
	struct ws_msg m;
	int r;

	while (c->fd >= 0 && (r = ws_reader_next(c->rd, &m)) != 0) {
		if (r < 0) {   /* the reader has no error latch: close (P28a) */
			conn_lost(c, "websocket protocol error");
			return;
		}
		switch (m.opcode) {
		case 1:
			ari_text(c, m.data, m.len);
			break;
		case 8:   /* echo the status code, then close */
			if (ws_send(c, 8, m.data, m.len >= 2 ? 2 : 0) == 0) conn_lost(c, "closed by Asterisk");
			return;
		case 9:
			ws_send(c, 10, m.data, m.len);
			break;
		default:  /* pong, binary */
			break;
		}
	}
}

static void ws_readable(struct conn *c)
{
	uint8_t buf[4096];
	size_t room;
	ssize_t k;

	for (;;) {
		ws_drain(c);
		if (c->fd < 0) return;
		room = sizeof c->rd->buf - c->rd->len;   /* exact once next() returned 0 */
		k = recv(c->fd, buf, room < sizeof buf ? room : sizeof buf, MSG_DONTWAIT);
		if (k < 0 && errno == EINTR) continue;
		if (k < 0 && errno == EAGAIN) return;
		if (k <= 0) {
			conn_lost(c, k ? "read failed" : "closed by Asterisk");
			return;
		}
		if (ws_reader_feed(c->rd, buf, (size_t)k) < 0) {
			conn_lost(c, "websocket buffer full");
			return;
		}
	}
}

/* [mobiletrunk] username and password from websocket_client.conf: "key = value"
 * or "key=value", ';' starts a comment. Read at every handshake, so a new
 * password needs no restart. False unless both are set. */
static bool load_creds(char *user, char *pass, size_t n)
{
	FILE *f = fopen(cfg.wsconf, "re");
	char *line = NULL, *p, *v, *e;
	size_t cap = 0, al = strlen(APP);
	bool in = false;

	user[0] = pass[0] = 0;
	if (!f) return false;
	while (getline(&line, &cap, f) >= 0) {
		line[strcspn(line, ";\r\n")] = 0;
		p = line + strspn(line, " \t");
		if (*p == '[') {
			e = strchr(p, ']');
			in = e && (size_t)(e - p - 1) == al && !strncmp(p + 1, APP, al);
			continue;
		}
		if (!in || !(v = strchr(p, '='))) continue;
		for (e = v; e > p && (e[-1] == ' ' || e[-1] == '\t'); e--) {}
		*e = 0;
		v++;
		if (*v == '>') v++;   /* "=>" */
		v += strspn(v, " \t");
		for (e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
		if (!strcmp(p, "username")) snprintf(user, n, "%s", v);
		else if (!strcmp(p, "password")) snprintf(pass, n, "%s", v);
	}
	free(line);
	fclose(f);
	return user[0] && pass[0];
}

static void http_reply(struct pre *p, const char *status, const char *extra)
{
	char buf[256];
	int n = snprintf(buf, sizeof buf, "HTTP/1.1 %s\r\n%sConnection: close\r\nContent-Length: 0\r\n\r\n",
			 status, extra);
	if (n > 0 && (size_t)n < sizeof buf && send(p->fd, buf, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) != n)
		tlog(LOG_INFO, "ARI: reply not sent: %m");
	shutdown(p->fd, SHUT_WR);
	pre_close(p, NULL);
}

/* The request head (used bytes of p->head) is complete: 400, 401, or 101
 * and the connection moves to pend, replacing any older one waiting there:
 * it passed the check itself (P37). */
static void handshake(struct pre *p, size_t used)
{
	char user[128], pass[128], key[64], acc[29], buf[256];
	bool creds = load_creds(user, pass, sizeof user);
	int n, rc = ws_check_upgrade(p->head, user, pass, key, sizeof key);
	struct ws_reader *rd;

	if (!creds) {   /* never check against empty credentials */
		tlog(LOG_ERR, "no [%s] username and password in %s", APP, cfg.wsconf);
		if (rc == 0) rc = -2;
	}
	if (rc == 0 && ws_accept_key(key, acc) < 0) rc = -1;
	if (rc == -1) {
		tlog(LOG_WARNING, "ARI: bad websocket request: 400");
		http_reply(p, "400 Bad Request", "");
		return;
	}
	if (rc == -2) {
		tlog(LOG_WARNING, "ARI: bad credentials: 401");
		http_reply(p, "401 Unauthorized", "WWW-Authenticate: Basic realm=\"trunkd\"\r\n");
		return;
	}
	rd = calloc(1, sizeof *rd);   /* P37: only now */
	if (!rd) {
		tlog(LOG_ERR, "ARI: no memory for a connection");
		pre_close(p, NULL);
		return;
	}
	n = snprintf(buf, sizeof buf, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
		     "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\nSec-WebSocket-Protocol: ari\r\n\r\n", acc);
	if (send(p->fd, buf, (size_t)n, MSG_NOSIGNAL) != n) {
		free(rd);
		pre_close(p, "write failed");
		return;
	}
	if (pend->fd >= 0) {
		tlog(LOG_NOTICE, "ARI: a newer upgraded connection replaces the unregistered one");
		conn_close(pend);
	}
	pend->fd = p->fd;
	pend->st = C_WAITREG;
	pend->dl = now_ms() + REG_MS;
	pend->rd = rd;
	p->fd = -1;
	tlog(LOG_INFO, "ARI: websocket open, waiting for the app to register");
	/* Bytes after the head are its first frames (at most HEAD_MAX: they fit). */
	if (p->hlen > used && ws_reader_feed(pend->rd, (const uint8_t *)p->head + used, p->hlen - used) < 0)
		conn_lost(pend, "websocket buffer full");
	else
		ws_drain(pend);
}

static void http_readable(struct pre *p)
{
	ssize_t k = recv(p->fd, p->head + p->hlen, HEAD_MAX - p->hlen, MSG_DONTWAIT);
	char *end;

	if (k < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (k <= 0) {
		pre_close(p, k ? "read failed" : "closed by the client");
		return;
	}
	p->hlen += (size_t)k;
	p->head[p->hlen] = 0;
	end = memmem(p->head, p->hlen, "\r\n\r\n", 4);
	if (end) {
		handshake(p, (size_t)(end + 4 - p->head));
	} else if (p->hlen >= HEAD_MAX) {
		tlog(LOG_WARNING, "ARI: request head too long: 400");
		http_reply(p, "400 Bad Request", "");
	}
}

static void on_accept(void)
{
	struct timeval tv = { SNDTIMEO_S, 0 };
	struct pre *p = NULL;
	int fd = accept4(lsn, NULL, NULL, SOCK_CLOEXEC);   /* blocking writes, bounded (P28b) */

	if (fd < 0) return;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	for (int i = 0; i < PRE_MAX && !p; i++)
		if (pre[i].fd < 0) p = &pre[i];
	if (!p) {   /* all taken: the oldest goes (P37) */
		p = &pre[0];
		for (int i = 1; i < PRE_MAX; i++)
			if (pre[i].order < p->order) p = &pre[i];
		pre_close(p, "all pre-upgrade slots taken, the oldest goes");
	}
	p->fd = fd;
	p->hlen = 0;
	p->dl = now_ms() + HEAD_MS;
	p->order = ++accepts;
	tlog(LOG_INFO, "ARI: new connection");
}

/* ---- edge client (mobiled) ---------------------------------------------------- */

enum { ED_DOWN, ED_CONNECTING, ED_UP };
static int edge_st = ED_DOWN, edge_fd = -1;
static int64_t edge_dl = -1;   /* DOWN: next try; CONNECTING: give up */
static bool edge_lost;         /* the connection dropped: edge_reset() runs next */
static bool edge_warned;       /* "unreachable" logged for this outage */
static struct linebuf edge_lb;

static void edge_retry(const char *why)
{
	if (edge_fd >= 0) close(edge_fd);
	edge_fd = -1;
	edge_st = ED_DOWN;
	edge_dl = now_ms() + RETRY_MS;
	if (!edge_warned) tlog(LOG_WARNING, "mobiled unreachable at %s (%s); retrying every 5 s", cfg.edge_name, why);
	edge_warned = true;
}

static void edge_connected(void)
{
	edge_st = ED_UP;
	edge_dl = -1;
	edge_warned = false;
	memset(&edge_lb, 0, sizeof edge_lb);
	tlog(LOG_NOTICE, "edge connected to mobiled");
}

static void edge_connect(void)
{
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);

	if (fd < 0) {
		edge_retry(strerror(errno));
		return;
	}
	edge_fd = fd;
	if (connect(fd, (struct sockaddr *)&cfg.edge, sizeof cfg.edge) == 0) {
		edge_connected();
	} else if (errno == EINPROGRESS) {
		edge_st = ED_CONNECTING;
		edge_dl = now_ms() + RETRY_MS;
	} else {
		edge_retry(strerror(errno));
	}
}

static void edge_connect_done(void)
{
	int err = 0;
	socklen_t l = sizeof err;

	if (getsockopt(edge_fd, SOL_SOCKET, SO_ERROR, &err, &l) < 0) err = errno;
	if (err) edge_retry(strerror(err));
	else edge_connected();
}

static void edge_drop(const char *why)
{
	tlog(LOG_WARNING, "edge to mobiled lost: %s", why);
	close(edge_fd);
	edge_fd = -1;
	edge_st = ED_DOWN;
	edge_dl = now_ms() + RETRY_MS;
	edge_lost = true;
}

/* Edge lines still queued were meant for the lost connection and die with
 * it: a DIAL held behind a slow request must never reach the next mobiled
 * after its call has ended. Then the machine hears of the loss. */
static void edge_reset(void)
{
	struct touts o;
	int n = q_drop(is_edge, 0);

	if (n) tlog(LOG_NOTICE, "edge: %d queued lines dropped", n);
	trunk_on_edge_lost(&tr, &o);
	machine_done(&o);
}

static void edge_write(const char *text)
{
	char buf[160];
	int n;

	if (edge_st != ED_UP) {   /* P36 */
		tlog(LOG_WARNING, "edge down, not sent: %s", text);
		return;
	}
	n = snprintf(buf, sizeof buf, "%s\n", text);
	if (n < 0 || (size_t)n >= sizeof buf) {
		tlog(LOG_WARNING, "edge: oversized line dropped");
		return;
	}
	tlog(LOG_INFO, "edge > %s", text);
	if (send(edge_fd, buf, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) != n) edge_drop("write failed");
}

static void edge_line(const char *line, void *ctx)
{
	struct edge_msg m;
	struct touts o;

	(void)ctx;
	if (edge_parse(line, &m) == E_UNKNOWN) {
		tlog(LOG_WARNING, "edge: ignored line: %.64s", line);
		return;
	}
	tlog(LOG_INFO, "edge < %s", line);
	if (stopping) return;   /* P44: no new call now; mobiled hangs up once we are gone */
	if (m.kind == E_RING) load_conf();
	trunk_on_edge(&tr, &m, &conf, &o);
	machine_done(&o);
}

static void edge_readable(void)
{
	char buf[512];

	for (;;) {
		ssize_t k = recv(edge_fd, buf, sizeof buf, MSG_DONTWAIT);
		if (k < 0 && errno == EINTR) continue;
		if (k < 0 && errno == EAGAIN) return;
		if (k <= 0) {
			edge_drop(k ? strerror(errno) : "closed by mobiled");
			return;
		}
		linebuf_feed(&edge_lb, buf, (size_t)k, edge_line, NULL);
	}
}

/* ---- running the FIFO --------------------------------------------------------- */

static void rest_send(const struct qitem *it)
{
	struct ari_query qs[10];
	char json[REQ_MAX];
	int n, nq = it->o.nq < 0 ? 0 : it->o.nq > 10 ? 10 : it->o.nq;

	for (int i = 0; i < nq; i++) {
		qs[i].name = it->o.q[i].name;
		qs[i].value = it->o.q[i].value;
	}
	snprintf(fl.id, sizeof fl.id, "r%llu", (unsigned long long)++reqs);
	n = ari_request(json, sizeof json, fl.id, it->o.method, it->o.uri, qs, nq,
			it->o.body[0] ? it->o.body : NULL);
	if (n < 0) {
		rest_failed(it, "request too long");
		return;
	}
	tlog(LOG_INFO, "ARI > %s %s (%s)", it->o.method, it->o.uri, fl.id);
	if (ws_send(act, 1, json, (size_t)n) < 0) return;   /* lost: ws_reset drops it */
	fl.on = true;
	fl.it = *it;
	fl.dl = now_ms() + REST_MS;
}

/* Carry out one output that is due. A timer keeps the seq of the call that
 * armed it, for trunk_on_timer (M2). */
static void exec_now(const struct qitem *it)
{
	switch (it->o.kind) {
	case TO_REST:
		if (act->fd < 0) rest_failed(it, "no registered ARI connection");   /* P35 */
		else rest_send(it);
		break;
	case TO_EDGE:
		edge_write(it->o.text);
		break;
	case TO_TIMER:
		if (it->o.timer >= 0 && it->o.timer < TT_COUNT) {
			tmr[it->o.timer] = now_ms() + it->o.ms;
			tmr_seq[it->o.timer] = it->o.seq;
		}
		break;
	case TO_TIMER_CANCEL:
		if (it->o.timer >= 0 && it->o.timer < TT_COUNT) tmr[it->o.timer] = -1;
		break;
	case TO_SYSLOG:
		tlog(LOG_NOTICE, "%s", it->o.text);
		break;
	}
}

/* Carry out the head of the FIFO. False when it must wait (a request in
 * flight) or nothing is queued. */
static bool pump_step(void)
{
	struct qitem it;

	if (fl.on || !qlen) return false;
	q_pop(&it);
	exec_now(&it);
	return true;
}

/* Losses first (each appends the machine's answer), then the FIFO, until
 * nothing more can run now. Runs after every handler. */
static void settle(void)
{
	for (;;) {
		if (ws_lost) {
			ws_lost = false;
			ws_reset();
		} else if (edge_lost) {
			edge_lost = false;
			edge_reset();
		} else if (!pump_step()) {
			return;
		}
	}
}

/* ---- timers ---------------------------------------------------------------------- */

static void run_timers(void)
{
	int64_t now = now_ms();
	struct touts o;

	for (int t = 0; t < TT_COUNT; t++) {
		if (tmr[t] < 0 || tmr[t] > now) continue;
		tmr[t] = -1;
		trunk_on_timer(&tr, t, tmr_seq[t], &o);
		machine_done(&o);
		settle();
	}
	if (fl.on && fl.dl <= now) {
		struct qitem it = fl.it;
		fl.on = false;
		rest_failed(&it, "no answer in 10 s");
		settle();
	}
	for (int i = 0; i < PRE_MAX; i++)
		if (pre[i].fd >= 0 && pre[i].dl <= now) pre_close(&pre[i], "no request head within 5 s");
	if (pend->fd >= 0 && pend->dl <= now) {
		tlog(LOG_WARNING, "ARI: connection did not register the app within 5 s: closed");
		conn_close(pend);
	}
	if (edge_st == ED_CONNECTING && edge_dl <= now) edge_retry("connect timed out");
	else if (edge_st == ED_DOWN && edge_dl <= now) edge_connect();
}

/* P28f: nearest of the machine timers, the request in flight, a pending
 * registration or request head and (only while the edge is down) its
 * retry; else forever. */
static int poll_timeout(void)
{
	int64_t now = now_ms(), next = -1;
	int64_t d[7 + PRE_MAX] = { tmr[0], tmr[1], tmr[2], fl.on ? fl.dl : -1, pend->fd >= 0 ? pend->dl : -1,
				   edge_st != ED_UP ? edge_dl : -1, stopping ? stop_dl : -1 };

	for (int i = 0; i < PRE_MAX; i++) d[7 + i] = pre[i].fd >= 0 ? pre[i].dl : -1;
	for (int i = 0; i < 7 + PRE_MAX; i++)
		if (d[i] >= 0 && (next < 0 || d[i] < next)) next = d[i];
	if (next < 0) return -1;
	return next <= now ? 0 : next - now > INT_MAX ? INT_MAX : (int)(next - now);
}

/* ---- start and stop ----------------------------------------------------------------- */

static bool edge_addr(const char *s)
{
	char host[48];
	const char *colon = strrchr(s, ':');
	char *e;
	long port;

	if (!colon || (size_t)(colon - s) >= sizeof host) return false;
	memcpy(host, s, (size_t)(colon - s));
	host[colon - s] = 0;
	port = strtol(colon + 1, &e, 10);
	if (*e || e == colon + 1 || port < 1 || port > 65535) return false;
	memset(&cfg.edge, 0, sizeof cfg.edge);
	cfg.edge.sin_family = AF_INET;
	cfg.edge.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, host, &cfg.edge.sin_addr) != 1) return false;
	snprintf(cfg.edge_name, sizeof cfg.edge_name, "%s", s);
	return true;
}

static void load_config(void)
{
	const char *edge = env_or("TRUNKD_EDGE", "127.0.0.1:4581");
	char *e;
	long port;

	cfg.to_stderr = getenv("TRUNKD_STDERR") != NULL;
	port = strtol(env_or("TRUNKD_PORT", "4582"), &e, 10);
	cfg.port = (*e || port < 1 || port > 65535) ? 4582 : (int)port;
	cfg.conf = env_or("TRUNKD_CONF", "/etc/config/mobiletrunk");
	cfg.wsconf = env_or("TRUNKD_WSCONF", "/etc/asterisk/websocket_client.conf");
	cfg.dump = getenv("TRUNKD_DUMP");
	if (cfg.dump && !*cfg.dump) cfg.dump = NULL;
	if (!edge_addr(edge)) {
		tlog(LOG_WARNING, "bad TRUNKD_EDGE %.40s; using 127.0.0.1:4581", edge);
		edge_addr("127.0.0.1:4581");
	}
}

static int listen_on(int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port),
				 .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	int one = 1, fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);

	if (fd < 0) return -1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 16) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int signals_open(void)
{
	sigset_t s;

	sigemptyset(&s);
	sigaddset(&s, SIGTERM);
	sigaddset(&s, SIGINT);
	if (sigprocmask(SIG_BLOCK, &s, NULL) < 0) return -1;
	return signalfd(-1, &s, SFD_NONBLOCK | SFD_CLOEXEC);
}

static void on_signals(void)
{
	struct signalfd_siginfo si;

	while (read(sfd, &si, sizeof si) == (ssize_t)sizeof si)
		if (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT) quit = true;
}

/* P44: SIGTERM with a call held (trunk-setup apply, a package upgrade):
 * end it from our side first, so the house phone is not left ringing or in
 * a dead bridge, and mobiled gets its HANGUP. Then run the queue for at
 * most STOP_MS. False: nothing left to do, stop now. */
static bool stop_begin(void)
{
	struct touts o;

	if (tr.st != TS_NONE) {
		tlog(LOG_NOTICE, "stopping with a call held: ending it first");
		trunk_on_ws_connected(&tr, &o);
		machine_done(&o);
		settle();
	}
	if (!qlen && !fl.on) return false;
	stopping = true;
	stop_dl = now_ms() + STOP_MS;
	return true;
}

static bool stop_done(void) { return (!qlen && !fl.on) || now_ms() >= stop_dl; }

int main(void)
{
	openlog("trunkd", LOG_PID, LOG_DAEMON);
	signal(SIGPIPE, SIG_IGN);   /* P28b; sends use MSG_NOSIGNAL as well */
	load_config();
	for (int i = 0; i < TT_COUNT; i++) tmr[i] = -1;
	sfd = signals_open();
	if (sfd < 0) {
		tlog(LOG_ERR, "signalfd: %m");
		return 1;
	}
	lsn = listen_on(cfg.port);
	if (lsn < 0) {
		tlog(LOG_ERR, "cannot listen on 127.0.0.1:%d: %m", cfg.port);
		return 1;
	}
	load_conf();
	second_logged = false;   /* that was the startup line; each call logs it once */
	trunk_init(&tr, (uint64_t)time(NULL));
	tlog(LOG_NOTICE, "started: websocket on 127.0.0.1:%d, mobiled at %s", cfg.port, cfg.edge_name);
	edge_connect();

	for (;;) {
		struct pollfd p[5 + PRE_MAX];
		int n = 0, i_slot[2] = { -1, -1 }, i_pre[PRE_MAX], i_edge = -1;

		p[n++] = (struct pollfd){ sfd, POLLIN, 0 };
		p[n++] = (struct pollfd){ stopping ? -1 : lsn, POLLIN, 0 };   /* no new connections now */
		for (int s = 0; s < 2; s++)
			if (slot[s].fd >= 0) {
				i_slot[s] = n;
				p[n++] = (struct pollfd){ slot[s].fd, POLLIN, 0 };
			}
		for (int i = 0; i < PRE_MAX; i++) {
			i_pre[i] = -1;
			if (pre[i].fd >= 0) {
				i_pre[i] = n;
				p[n++] = (struct pollfd){ pre[i].fd, POLLIN, 0 };
			}
		}
		if (edge_fd >= 0) {
			i_edge = n;
			p[n++] = (struct pollfd){ edge_fd, edge_st == ED_CONNECTING ? POLLOUT : POLLIN, 0 };
		}
		if (poll(p, (nfds_t)n, poll_timeout()) < 0 && errno != EINTR) {
			tlog(LOG_ERR, "poll: %m");
			return 1;
		}
		if (p[0].revents) on_signals();
		if (quit && !stopping && !stop_begin()) break;
		if (stopping && stop_done()) break;

		run_timers();
		/* fds below may have been closed or replaced above */
		for (int s = 0; s < 2; s++) {
			struct conn *c = &slot[s];
			if (i_slot[s] < 0 || c->fd != p[i_slot[s]].fd || !p[i_slot[s]].revents) continue;
			ws_readable(c);
			settle();
		}
		for (int i = 0; i < PRE_MAX; i++) {
			if (i_pre[i] < 0 || pre[i].fd != p[i_pre[i]].fd || !p[i_pre[i]].revents) continue;
			http_readable(&pre[i]);
			settle();
		}
		if (i_edge >= 0 && edge_fd == p[i_edge].fd && p[i_edge].revents) {
			if (edge_st == ED_CONNECTING) edge_connect_done();
			else edge_readable();
			settle();
		}
		if (p[1].revents) on_accept();
		if (stopping && stop_done()) break;
	}
	if (stopping && qlen + fl.on) tlog(LOG_WARNING, "stopping: %d outputs not carried out", qlen + fl.on);
	tlog(LOG_NOTICE, "stopping");
	conn_close(&slot[0]);
	conn_close(&slot[1]);
	for (int i = 0; i < PRE_MAX; i++) pre_close(&pre[i], NULL);
	if (edge_fd >= 0) close(edge_fd);
	closelog();
	return 0;
}
