/* mobiled call state machine. See call.h for the output contract.
 *
 * States: CS_IDLE, CS_IN_RINGING (RING sent), CS_IN_ANSWERING (ANSWER came;
 * waiting for READY or ATA sent), CS_OUT_WAIT_READY (DIAL accepted, no ATD
 * yet), CS_OUT_DIALLED (ATD sent), CS_ACTIVE, CS_HANGING_UP (ATH sent).
 * End-of-call runs exactly once per call and returns to CS_IDLE. */
#include "call.h"
#include <stdio.h>
#include <string.h>

/* ---- outputs ---------------------------------------------------------- */

/* Next free slot, or NULL. The last slot is kept for one SYSLOG saying that
 * outputs were dropped, so the list never overflows silently. */
static struct out *push(struct outs *o, enum out_kind kind)
{
	struct out *v;
	if (o->n >= CALL_OUTS_MAX) return NULL;
	v = &o->v[o->n++];
	memset(v, 0, sizeof *v);
	if (o->n == CALL_OUTS_MAX) {
		v->kind = OUT_SYSLOG;
		snprintf(v->text, sizeof v->text, "call: output list full, outputs dropped");
		return NULL;
	}
	v->kind = kind;
	return v;
}

static void put_text(struct outs *o, enum out_kind kind, const char *text)
{
	struct out *v = push(o, kind);
	if (v) snprintf(v->text, sizeof v->text, "%s", text);
}

static void put(struct outs *o, enum out_kind kind) { push(o, kind); }

static const char *tm_label(int t)
{
	switch (t) {
	case TM_READY: return "TM_READY";
	case TM_AUDIO_KILL: return "TM_AUDIO_KILL";
	case TM_HANGUP: return "TM_HANGUP";
	case TM_LTE_CHECK: return "TM_LTE_CHECK";
	case TM_DIAL: return "TM_DIAL";
	case TM_RECHECK: return "TM_RECHECK";
	}
	return "TM_?";
}

static void put_timer(struct outs *o, int timer, int ms)
{
	struct out *v = push(o, OUT_TIMER);
	if (!v) return;
	v->timer = timer;
	v->ms = ms;
	snprintf(v->text, sizeof v->text, "%s", tm_label(timer));
}

static void put_cancel(struct outs *o, int timer)
{
	struct out *v = push(o, OUT_TIMER_CANCEL);
	if (!v) return;
	v->timer = timer;
	snprintf(v->text, sizeof v->text, "%s", tm_label(timer));
}

static void put_rec(struct outs *o, enum out_kind kind, const struct call_record *r)
{
	struct out *v = push(o, kind);
	if (v) v->rec = *r;
}

/* One edge line with one argument (or none). If the argument would not pass
 * edge_parse (too long a number or cause), fall back to "-" (or to the bare
 * line when fallback is NULL). */
static void put_edge(struct outs *o, enum edge_kind kind, const char *arg, const char *fallback)
{
	struct edge_msg m;
	char buf[128];
	int n;

	memset(&m, 0, sizeof m);
	m.kind = kind;
	if (arg && strlen(arg) < sizeof m.a) memcpy(m.a, arg, strlen(arg) + 1);
	n = edge_format(&m, buf, sizeof buf);
	if (n <= 0 && fallback) {
		memcpy(m.a, fallback, strlen(fallback) + 1);
		n = edge_format(&m, buf, sizeof buf);
	}
	if (n <= 0) {
		put_text(o, OUT_SYSLOG, "call: could not format an edge line");
		return;
	}
	buf[n - 1] = 0;   /* drop "\n" */
	put_text(o, OUT_EDGE, buf);
}

/* Bounded copy that always terminates (dst size n). */
static void copy(char *dst, size_t n, const char *src)
{
	size_t len = strlen(src);
	if (len >= n) len = n - 1;
	memcpy(dst, src, len);
	dst[len] = 0;
}

/* ---- call start and end --------------------------------------------------- */

static void reset_call(struct call *c)
{
	bool dryrun = c->dryrun, modem_down = c->modem_down, dial_disallowed = c->dial_disallowed;
	call_init(c);
	c->dryrun = dryrun;
	c->modem_down = modem_down;
	c->dial_disallowed = dial_disallowed;
}

/* Common start: R19 cancel, flag. A new call also drops a pending +CLCC
 * re-check (its lines would now describe this call). */
static void start_common(struct call *c, struct clk k, struct outs *o, bool out)
{
	reset_call(c);
	c->out = out;
	c->rec.start = k.wall;
	copy(c->rec.dir, sizeof c->rec.dir, out ? "out" : "in");
	put_cancel(o, TM_LTE_CHECK);
	put(o, OUT_FLAG_SET);
}

/* P43: STATE busy and RING go out before the audio start, which can block
 * on adb for seconds; the house must start ringing at once. */
static void start_incoming(struct call *c, const struct at_line *l, struct clk k, struct outs *o)
{
	start_common(c, k, o, false);
	c->st = CS_IN_RINGING;
	c->id = l->id;
	copy(c->rec.number, sizeof c->rec.number, l->num);
	put_edge(o, E_STATE, "busy", NULL);
	put_edge(o, E_RING, l->num[0] ? l->num : "-", "-");
	put(o, OUT_AUDIO_START);
	put(o, OUT_CALL_STARTED);
}

static const char *result_of(const struct call *c, const char *cause)
{
	if (c->failed) return "failed";
	if (c->went_active) return "answered";
	if (!c->out) return "missed";
	if (c->busy_line || !strcmp(cause, "17")) return "busy";
	return "no-answer";
}

/* End-of-call, exactly once per call. cause is "" when unknown. */
static void end_call(struct call *c, const char *cause, struct clk k, struct outs *o)
{
	struct call_record *r = &c->rec;

	if (c->st == CS_IDLE) return;
	if (c->tm_ready) put_cancel(o, TM_READY);
	if (c->tm_hangup) put_cancel(o, TM_HANGUP);
	if (c->tm_dial) put_cancel(o, TM_DIAL);
	c->tm_ready = c->tm_hangup = c->tm_dial = false;

	put_edge(o, E_END, cause[0] ? cause : "-", "-");
	put(o, OUT_AUDIO_STOP);
	put_timer(o, TM_AUDIO_KILL, CALL_AUDIO_KILL_MS);
	put(o, OUT_FLAG_CLEAR);

	copy(r->result, sizeof r->result, result_of(c, cause));
	copy(r->cause, sizeof r->cause, cause);
	r->talk_s = c->went_active && k.mono_ms > c->active_ms ? (int)((k.mono_ms - c->active_ms) / 1000) : 0;
	copy(r->note, sizeof r->note, c->call_dryrun ? "dryrun" : c->forwarded ? "forwarded" : "");
	put_rec(o, OUT_LOG, r);
	if (!c->out && !c->went_active) put_rec(o, OUT_MAIL, r);

	put_timer(o, TM_LTE_CHECK, CALL_LTE_CHECK_MS);
	put(o, OUT_CALL_ENDED);
	put_edge(o, E_STATE, "idle", NULL);
	reset_call(c);
}

/* End a call whose release the modem has not confirmed: R8 expiry, an
 * id-less end line (it may belong to an older call), no ^DSCI after ATD.
 * ATH first, unless a second call has been seen (P21: never ATH a waiting
 * call); then end-of-call; then the +CLCC re-check (P41, see call.h). */
static void end_unconfirmed(struct call *c, const char *cause, struct clk k, struct outs *o)
{
	if (!c->waiting_seen) put_text(o, OUT_AT, "ATH");
	end_call(c, cause, k, o);
	c->recheck = 1;
	put_timer(o, TM_RECHECK, CALL_RECHECK_MS);
}

/* ATH and its R8 safety timer (P22); the call then waits in CS_HANGING_UP. */
static void hang_up(struct call *c, struct outs *o)
{
	if (c->tm_ready) { put_cancel(o, TM_READY); c->tm_ready = false; }
	if (c->tm_dial) { put_cancel(o, TM_DIAL); c->tm_dial = false; }
	put_text(o, OUT_AT, "ATH");
	put_timer(o, TM_HANGUP, CALL_HANGUP_MS);
	c->tm_hangup = true;
	c->st = CS_HANGING_UP;
}

/* A log line for a dial that never became a call (P7, P23, refused-busy). */
static void log_refused(const char *num, const char *ext, const char *why, struct clk k, struct outs *o)
{
	struct call_record r;
	memset(&r, 0, sizeof r);
	r.start = k.wall;
	copy(r.dir, sizeof r.dir, "out");
	copy(r.number, sizeof r.number, num);
	copy(r.ext, sizeof r.ext, ext);
	snprintf(r.result, sizeof r.result, "refused-%.7s", why);
	put_rec(o, OUT_LOG, &r);
}

static void go_active(struct call *c, struct clk k, struct outs *o)
{
	c->went_active = true;
	c->active_ms = k.mono_ms;
	c->st = CS_ACTIVE;
	put_edge(o, E_ACTIVE, NULL, NULL);
}

static void send_ata(struct call *c, struct outs *o)
{
	if (c->tm_ready) { put_cancel(o, TM_READY); c->tm_ready = false; }
	put_text(o, OUT_AT, "ATA");
	c->ata_sent = true;
}

/* READY on an outgoing call: dial, or under R7 only say what would be dialled. */
static void dial_now(struct call *c, struct clk k, struct outs *o)
{
	char buf[64];
	if (c->tm_ready) { put_cancel(o, TM_READY); c->tm_ready = false; }
	if (c->call_dryrun) {
		snprintf(buf, sizeof buf, "dry run: would dial %s", c->dial);
		put_text(o, OUT_SYSLOG, buf);
		c->failed = true;
		end_call(c, "", k, o);
		return;
	}
	snprintf(buf, sizeof buf, "ATD%s;", c->dial);
	put_text(o, OUT_AT, buf);
	put_timer(o, TM_DIAL, CALL_DIAL_MS);   /* P42: cancelled by our first ^DSCI */
	c->tm_dial = true;
	c->st = CS_OUT_DIALLED;
}

/* ---- modem lines ------------------------------------------------------- */

/* A ^DSCI for a call other than ours: only ever WAITING, once per id. */
static void other_call(struct call *c, const struct at_line *l, struct outs *o)
{
	if (l->state == 4 || l->state == 5) {
		c->waiting_seen = true;
		if (c->waiting_id != l->id) {
			c->waiting_id = l->id;
			c->waiting_rejected = false;
			put_edge(o, E_WAITING, l->num[0] ? l->num : "-", "-");
		}
	} else if (l->state == 6 && l->id == c->waiting_id) {
		c->waiting_id = -1;
		c->waiting_rejected = false;
	}
}

static void on_dsci(struct call *c, const struct at_line *l, struct clk k, struct outs *o)
{
	switch (c->st) {
	case CS_IDLE:
		if (l->state == 4) start_incoming(c, l, k, o);
		return;
	case CS_OUT_WAIT_READY:
		/* P16: an incoming call beats a dial that has not reached the modem */
		if (l->state == 4) {
			c->failed = true;
			end_call(c, "", k, o);
			start_incoming(c, l, k, o);
		}
		return;
	default:
		break;
	}

	/* Outgoing call id: adopt it from the first dir==0 line after ATD. */
	if (c->id < 0 && c->st == CS_OUT_DIALLED && l->dir == 0) {
		c->id = l->id;
		if (c->tm_dial) { put_cancel(o, TM_DIAL); c->tm_dial = false; }
	}
	if (c->id < 0 || l->id != c->id) {
		/* Still unknown: a dir==0 release is ours (ATD refused at once). */
		if (c->id < 0 && l->dir == 0 && l->state == 6) { end_call(c, l->cause, k, o); return; }
		other_call(c, l, o);
		return;
	}

	switch (l->state) {
	case 6:
		end_call(c, l->cause, k, o);
		return;
	case 0:
		if (c->st != CS_ACTIVE && c->st != CS_HANGING_UP) go_active(c, k, o);
		return;
	case 3:
		if (c->st == CS_OUT_DIALLED && !c->alerting_sent) {
			c->alerting_sent = true;
			put_edge(o, E_ALERTING, NULL, NULL);
		}
		return;
	default:   /* 1 held, 2 dialling, 4 repeated incoming, 5: nothing to do */
		return;
	}
}

void call_on_at(struct call *c, const struct at_line *l, struct clk k, struct outs *o)
{
	o->n = 0;
	switch (l->kind) {
	case AT_DSCI:
		on_dsci(c, l, k, o);
		return;
	case AT_NOCARRIER:
	case AT_BUSY:
	case AT_NOANSWER:
		/* id-less end lines: only for a call the modem knows (ATD or ring
		 * seen), and never once a second call has been seen (P21). The
		 * line may belong to an older call, so the modem hears ATH (P41). */
		if (c->st == CS_IDLE || c->st == CS_OUT_WAIT_READY || c->waiting_seen) return;
		if (l->kind == AT_BUSY) c->busy_line = true;
		end_unconfirmed(c, "", k, o);
		return;
	case AT_CSSI:
		if (c->st != CS_IDLE && l->cssi == 2) c->forwarded = true;
		return;
	case AT_CLCC:   /* P41 re-check: a call the modem still has, nobody on it */
		if (c->st != CS_IDLE || c->recheck != 2 || l->state == 4 || l->state == 5) return;
		c->recheck = 0;
		put_text(o, OUT_SYSLOG, "call still up after its end (+CLCC): hanging up");
		put_text(o, OUT_AT, "ATH");
		return;
	default:   /* AT_NONE (incl. ^CEND), +CLIP, ^CONN: nothing */
		return;
	}
}

/* ---- edge messages ---------------------------------------------------------- */

static void on_dial(struct call *c, const struct edge_msg *m, struct clk k, struct outs *o)
{
	if (!strcmp(m->a, "-") || c->dial_disallowed) {   /* P23 / dial-rule guard */
		put_edge(o, E_END, "-", NULL);
		log_refused(m->a, m->b, "rule", k, o);
		return;
	}
	if (c->st != CS_IDLE) {     /* one call at a time */
		put_edge(o, E_END, "-", NULL);
		log_refused(m->a, m->b, "busy", k, o);
		return;
	}
	if (c->modem_down) {        /* P42: never a blind dial */
		struct call_record r;
		memset(&r, 0, sizeof r);
		r.start = k.wall;
		copy(r.dir, sizeof r.dir, "out");
		copy(r.number, sizeof r.number, m->a);
		copy(r.ext, sizeof r.ext, m->b);
		copy(r.result, sizeof r.result, "failed");
		copy(r.note, sizeof r.note, "modem-reset");
		put_edge(o, E_END, "-", NULL);
		put_rec(o, OUT_LOG, &r);
		return;
	}
	start_common(c, k, o, true);
	put(o, OUT_AUDIO_START);
	put_edge(o, E_STATE, "busy", NULL);
	c->st = CS_OUT_WAIT_READY;
	c->call_dryrun = c->dryrun;
	copy(c->dial, sizeof c->dial, m->a);
	copy(c->rec.number, sizeof c->rec.number, m->a);
	copy(c->rec.ext, sizeof c->rec.ext, m->b);
	put_timer(o, TM_READY, CALL_READY_MS);
	c->tm_ready = true;
	put(o, OUT_CALL_STARTED);
}

static void on_hangup(struct call *c, const struct edge_msg *m, struct clk k, struct outs *o)
{
	switch (c->st) {
	case CS_IDLE:
	case CS_HANGING_UP:
		return;
	case CS_OUT_WAIT_READY:   /* nothing reached the modem: end at once */
		if (!strcmp(m->a, "failed")) c->failed = true;
		end_call(c, "", k, o);
		return;
	default:
		if (!strcmp(m->a, "failed")) c->failed = true;
		hang_up(c, o);
		return;
	}
}

void call_on_edge(struct call *c, const struct edge_msg *m, struct clk k, struct outs *o)
{
	char buf[16];
	o->n = 0;
	switch (m->kind) {
	case E_REFUSED:   /* P7: log only, in any state */
		log_refused(m->a, m->b, m->c, k, o);
		return;
	case E_DIAL:
		on_dial(c, m, k, o);
		return;
	case E_ANSWER:
		if (c->st != CS_IN_RINGING) return;
		copy(c->rec.ext, sizeof c->rec.ext, m->a);
		c->st = CS_IN_ANSWERING;
		if (c->ready) {
			send_ata(c, o);
		} else {
			put_timer(o, TM_READY, CALL_READY_MS);
			c->tm_ready = true;
		}
		return;
	case E_HANGUP:
		on_hangup(c, m, k, o);
		return;
	case E_DTMF:
		if (c->st != CS_ACTIVE) return;
		snprintf(buf, sizeof buf, "AT+VTS=%.1s", m->a);
		put_text(o, OUT_AT, buf);
		return;
	case E_REJECTWAIT:
		/* Never ATH here: it would end the call in progress. */
		if (c->st == CS_IDLE || c->waiting_id < 0 || c->waiting_rejected) return;
		c->waiting_rejected = true;
		put_text(o, OUT_AT, "AT+CHLD=0");
		return;
	default:   /* HELLO, STATE, WAN, mobiled->trunkd kinds: not ours */
		return;
	}
}

/* ---- READY, timers, trunkd gone, port lost ---------------------------------- */

void call_on_ready(struct call *c, int pid, struct clk k, struct outs *o)
{
	o->n = 0;
	if (c->st == CS_IDLE) return;   /* stale: the call already ended */
	c->ready = true;
	c->audio_pid = pid;
	if (c->st == CS_IN_ANSWERING && !c->ata_sent) send_ata(c, o);
	else if (c->st == CS_OUT_WAIT_READY) dial_now(c, k, o);
}

void call_on_timer(struct call *c, int timer, struct clk k, struct outs *o)
{
	o->n = 0;
	if (timer == TM_READY && c->tm_ready) {
		c->tm_ready = false;
		if (c->st == CS_IN_ANSWERING) {
			c->failed = true;
			hang_up(c, o);
			put_edge(o, E_ERR, "noaudio", NULL);
		} else if (c->st == CS_OUT_WAIT_READY) {
			c->failed = true;
			put_edge(o, E_ERR, "noaudio", NULL);
			end_call(c, "", k, o);
		}
	} else if (timer == TM_HANGUP && c->tm_hangup) {
		c->tm_hangup = false;          /* fired: nothing left to cancel */
		end_unconfirmed(c, "", k, o);  /* R8, amended by P41 */
	} else if (timer == TM_DIAL && c->tm_dial) {
		c->tm_dial = false;
		if (c->st == CS_OUT_DIALLED) {
			c->failed = true;
			end_unconfirmed(c, "", k, o);   /* P42 */
		}
	} else if (timer == TM_RECHECK && c->st == CS_IDLE && c->recheck) {
		if (c->recheck == 1) {         /* send it, then read its lines this long */
			c->recheck = 2;
			put_text(o, OUT_AT, "AT+CLCC");
			put_timer(o, TM_RECHECK, CALL_RECHECK_MS);
		} else {
			c->recheck = 0;        /* window over */
		}
	}
}

void call_on_trunkd_gone(struct call *c, struct clk k, struct outs *o)
{
	o->n = 0;
	switch (c->st) {
	case CS_IDLE:
	case CS_HANGING_UP:
		return;
	case CS_OUT_WAIT_READY:
		end_call(c, "", k, o);
		return;
	default:
		hang_up(c, o);
		return;
	}
}

void call_on_port_lost(struct call *c, struct clk k, struct outs *o)
{
	o->n = 0;
	if (c->st == CS_IDLE) return;
	c->failed = true;
	end_call(c, "", k, o);
}

void call_init(struct call *c)
{
	memset(c, 0, sizeof *c);
	c->id = -1;
	c->waiting_id = -1;
}

void call_set_dryrun(struct call *c, bool on) { c->dryrun = on; }
void call_set_modem(struct call *c, bool up) { c->modem_down = !up; }
void call_set_dial_allowed(struct call *c, bool ok) { c->dial_disallowed = !ok; }

bool call_busy(const struct call *c) { return c->st != CS_IDLE; }
