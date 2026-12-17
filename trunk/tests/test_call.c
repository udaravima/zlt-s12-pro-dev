/* mobiled call state machine: inputs in, list of outputs out. */
#include "t.h"
#include "at.h"
#include "call.h"
#include "calllog.h"
#include "edge.h"

/* ---- helpers -------------------------------------------------------- */

static struct call C;
static struct outs O;
static struct clk K;

/* Every EDGE text the machine emits must parse. */
static void edge_lines_parse(void)
{
	for (int i = 0; i < O.n; i++) {
		struct edge_msg m;
		if (O.v[i].kind != OUT_EDGE) continue;
		if (edge_parse(O.v[i].text, &m) == E_UNKNOWN) {
			fprintf(stderr, "unparseable EDGE \"%s\"\n", O.v[i].text);
			t_failures++;
		}
	}
	CHECK(O.n >= 0 && O.n <= 24);
}

static void fresh(void)
{
	call_init(&C);
	memset(&O, 0, sizeof O);
	K.mono_ms = 1000000;
	K.wall = 1765700000;
}

static void at(const char *line)
{
	struct at_line l;
	at_parse(line, &l);
	call_on_at(&C, &l, K, &O);
	edge_lines_parse();
}

static void edge(const char *line)
{
	struct edge_msg m;
	CHECK(edge_parse(line, &m) != E_UNKNOWN);
	call_on_edge(&C, &m, K, &O);
	edge_lines_parse();
}

static void ready(int pid) { call_on_ready(&C, pid, K, &O); edge_lines_parse(); }
static void timer(int t)   { call_on_timer(&C, t, K, &O); edge_lines_parse(); }
static void gone(void)     { call_on_trunkd_gone(&C, K, &O); edge_lines_parse(); }
static void lost(void)     { call_on_port_lost(&C, K, &O); edge_lines_parse(); }
static void later(int ms)  { K.mono_ms += ms; K.wall += ms / 1000; }

static const char *tm_name(int t)
{
	switch (t) {
	case TM_READY: return "TM_READY";
	case TM_AUDIO_KILL: return "TM_AUDIO_KILL";
	case TM_HANGUP: return "TM_HANGUP";
	case TM_LTE_CHECK: return "TM_LTE_CHECK";
	case TM_DIAL: return "TM_DIAL";
	case TM_RECHECK: return "TM_RECHECK";
	}
	return "?";
}

/* Does output i match kind + text? text NULL = any text. For TIMER and
 * TIMER_CANCEL, text is the timer name ("TM_READY"); for TIMER, an
 * optional " <ms>" suffix also checks the duration. */
static int match(const struct out *v, enum out_kind kind, const char *text)
{
	char buf[64];
	if (v->kind != kind) return 0;
	if (!text) return 1;
	if (kind == OUT_TIMER) {
		snprintf(buf, sizeof buf, "%s", tm_name(v->timer));
		if (!strcmp(buf, text)) return 1;
		snprintf(buf, sizeof buf, "%s %d", tm_name(v->timer), v->ms);
		return !strcmp(buf, text);
	}
	if (kind == OUT_TIMER_CANCEL) return !strcmp(tm_name(v->timer), text);
	return !strcmp(v->text, text);
}

static int count(const struct outs *o, enum out_kind kind, const char *text)
{
	int n = 0;
	for (int i = 0; i < o->n; i++) n += match(&o->v[i], kind, text);
	return n;
}

static int has(const struct outs *o, enum out_kind kind, const char *text) { return count(o, kind, text) > 0; }

static const struct out *find(const struct outs *o, enum out_kind kind)
{
	for (int i = 0; i < o->n; i++)
		if (o->v[i].kind == kind) return &o->v[i];
	return NULL;
}

/* Any AT command that starts with prefix? */
static int has_at_prefix(const struct outs *o, const char *prefix)
{
	for (int i = 0; i < o->n; i++)
		if (o->v[i].kind == OUT_AT && !strncmp(o->v[i].text, prefix, strlen(prefix))) return 1;
	return 0;
}

struct want { enum out_kind kind; const char *text; };
#define W(k, t) ((struct want){ (k), (t) })
/* The wants occur in this order (other outputs may sit between them). */
static int seq_(const struct outs *o, const struct want *w, int nw)
{
	int i = 0;
	for (int j = 0; j < nw; j++) {
		while (i < o->n && !match(&o->v[i], w[j].kind, w[j].text)) i++;
		if (i == o->n) {
			fprintf(stderr, "  seq: missing step %d (kind %d, \"%s\")\n", j, w[j].kind,
				w[j].text ? w[j].text : "*");
			return 0;
		}
		i++;
	}
	return 1;
}
#define seq(o, ...) seq_((o), (const struct want[]){ __VA_ARGS__ }, \
	(int)(sizeof((const struct want[]){ __VA_ARGS__ }) / sizeof(struct want)))

/* The full end-of-call block, in order, with this END text. */
static int end_of_call(const struct outs *o, const char *end)
{
	return seq(o, W(OUT_EDGE, end), W(OUT_AUDIO_STOP, NULL), W(OUT_TIMER, "TM_AUDIO_KILL 2000"),
		   W(OUT_FLAG_CLEAR, NULL), W(OUT_LOG, NULL), W(OUT_TIMER, "TM_LTE_CHECK 30000"),
		   W(OUT_CALL_ENDED, NULL), W(OUT_EDGE, "STATE idle"))
	       && count(o, OUT_LOG, NULL) == 1 && count(o, OUT_CALL_ENDED, NULL) == 1;
}

static int no_end(const struct outs *o)
{
	return !find(o, OUT_LOG) && !find(o, OUT_CALL_ENDED) && !has(o, OUT_EDGE, "STATE idle") &&
	       !find(o, OUT_AUDIO_STOP);
}

static const struct call_record *logrec(const struct outs *o)
{
	const struct out *v = find(o, OUT_LOG);
	return v ? &v->rec : NULL;
}

/* Incoming call 1 from 0700000001, answered by ext 100, ATA sent. */
static void incoming_to_ata(void)
{
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	edge("ANSWER 100");
	ready(4242);
}

/* Incoming call active at K. */
static void incoming_active(void)
{
	incoming_to_ata();
	at("^DSCI: 1,1,0,0,0,0700000001,161");
	CHECK(has(&O, OUT_EDGE, "ACTIVE"));
}

/* ---- incoming ------------------------------------------------------- */

T(incoming_answered)
{
	fresh();
	CHECK(!call_busy(&C));
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	/* P43: RING goes out before the (blocking) audio start */
	CHECK(seq(&O, W(OUT_FLAG_SET, NULL), W(OUT_EDGE, "STATE busy"), W(OUT_EDGE, "RING 0700000001"),
		  W(OUT_AUDIO_START, NULL), W(OUT_CALL_STARTED, NULL)));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_LTE_CHECK"));
	CHECK(!find(&O, OUT_AT));
	CHECK(call_busy(&C));

	edge("ANSWER 100");
	CHECK(!find(&O, OUT_AT));
	CHECK(has(&O, OUT_TIMER, "TM_READY 3000"));

	later(500);
	ready(4242);
	CHECK(has(&O, OUT_AT, "ATA"));
	CHECK(count(&O, OUT_AT, NULL) == 1);
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_READY"));

	at("^DSCI: 1,1,0,0,0,0700000001,161");
	CHECK(O.n == 1 && has(&O, OUT_EDGE, "ACTIVE"));
	at("^CONN: 1,0");
	CHECK(O.n == 0);

	later(10000);
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(!find(&O, OUT_MAIL));
	const struct call_record *r = logrec(&O);
	CHECK(r != NULL);
	if (r) {
		CHECK_STR(r->dir, "in"); CHECK_STR(r->number, "0700000001"); CHECK_STR(r->ext, "100");
		CHECK_STR(r->result, "answered"); CHECK(r->talk_s == 10); CHECK_STR(r->cause, "16");
		CHECK_STR(r->note, ""); CHECK(r->start == 1765700000);
	}
	CHECK(!call_busy(&C));
}

T(incoming_ready_first)
{
	fresh();
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	ready(4242);
	CHECK(O.n == 0);
	edge("ANSWER 100");
	CHECK(has(&O, OUT_AT, "ATA"));
	CHECK(!find(&O, OUT_TIMER));
}

T(incoming_missed)
{
	fresh();
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	later(20000);
	at("NO CARRIER");
	CHECK(seq(&O, W(OUT_AT, "ATH"), W(OUT_EDGE, "END -")));   /* P41 */
	CHECK(end_of_call(&O, "END -"));
	const struct call_record *r = logrec(&O);
	CHECK(r && !strcmp(r->result, "missed") && r->talk_s == 0 && !strcmp(r->dir, "in") && !strcmp(r->ext, ""));
	const struct out *m = find(&O, OUT_MAIL);
	CHECK(m != NULL);
	if (m) { CHECK_STR(m->rec.result, "missed"); CHECK_STR(m->rec.number, "0700000001"); }
	CHECK(seq(&O, W(OUT_LOG, NULL), W(OUT_MAIL, NULL), W(OUT_TIMER, "TM_LTE_CHECK 30000")));
}

T(caller_gone_during_ready_wait)
{
	fresh();
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	edge("ANSWER 100");
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_READY"));
	CHECK(has(&O, OUT_MAIL, NULL));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "missed"));
	ready(4242);
	CHECK(O.n == 0);
	CHECK(!has(&O, OUT_AT, "ATA"));
	timer(TM_READY);   /* a stale timer firing anyway */
	CHECK(O.n == 0);
}

T(ready_timeout_in)
{
	fresh();
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	edge("ANSWER 100");
	later(3000);
	timer(TM_READY);
	CHECK(seq(&O, W(OUT_AT, "ATH"), W(OUT_EDGE, "ERR noaudio")));
	CHECK(has(&O, OUT_TIMER, "TM_HANGUP 5000"));
	CHECK(no_end(&O));
	ready(4242);                   /* too late: never ATA */
	CHECK(!has(&O, OUT_AT, "ATA"));
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_HANGUP"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "failed") && !strcmp(logrec(&O)->ext, "100"));
	CHECK(has(&O, OUT_MAIL, NULL));
}

T(repeated_ring_lines)
{
	fresh();
	int rings = 0, starts = 0;
	const char *lines[] = { "^DSCI: 1,1,4,0,0,0700000001,161", "+CLIP: \"0700000001\",161,\"\",0,,0",
				"^DSCI: 1,1,4,0,0,0700000001,161", "+CLIP: \"0700000001\",161,\"\",0,,0",
				"^DSCI: 1,1,4,0,0,0700000001,161", "+CLIP: \"0700000001\",161,\"\",0,,0" };
	for (int i = 0; i < 6; i++) {
		at(lines[i]);
		rings += count(&O, OUT_EDGE, "RING 0700000001");
		starts += count(&O, OUT_CALL_STARTED, NULL) + count(&O, OUT_AUDIO_START, NULL);
	}
	CHECK(rings == 1);
	CHECK(starts == 2);   /* one CALL_STARTED + one AUDIO_START */
}

T(withheld)
{
	fresh();
	at("^DSCI: 1,1,4,0,0,,128");
	CHECK(has(&O, OUT_EDGE, "RING -"));
	at("NO CARRIER");
	const struct call_record *r = logrec(&O);
	CHECK(r != NULL);
	if (r) {
		char row[256];
		CHECK(calllog_format(r, row, sizeof row) > 0);
		CHECK(strstr(row, ",-,") != NULL);   /* number column renders "-" */
		CHECK(r->number[0] == 0 || !strcmp(r->number, "-"));
	}
	const struct out *m = find(&O, OUT_MAIL);
	CHECK(m != NULL);
	if (m) {
		char subj[128], body[512];
		missed_mail(&m->rec, subj, sizeof subj, body, sizeof body);
		CHECK(strstr(subj, "withheld") != NULL);
	}
}

T(waiting_call)
{
	fresh();
	incoming_active();
	at("^DSCI: 2,1,5,0,0,0700000002,161");
	CHECK(O.n == 1 && has(&O, OUT_EDGE, "WAITING 0700000002"));
	at("^DSCI: 2,1,5,0,0,0700000002,161");   /* repeated: no second WAITING */
	CHECK(O.n == 0);
	edge("REJECTWAIT");
	CHECK(O.n == 1 && has(&O, OUT_AT, "AT+CHLD=0"));
	CHECK(!has(&O, OUT_AT, "ATH"));
	CHECK(call_busy(&C));
}

T(waiting_reject_no_carrier_ignored)
{
	fresh();
	incoming_active();
	at("^DSCI: 2,1,5,0,0,0700000002,161");
	CHECK(has(&O, OUT_EDGE, "WAITING 0700000002"));
	edge("REJECTWAIT");
	CHECK(has(&O, OUT_AT, "AT+CHLD=0") && !has(&O, OUT_AT, "ATH"));
	at("^DSCI: 2,1,6,0,0,0700000002,161,,17");
	CHECK(O.n == 0);
	at("NO CARRIER");
	CHECK(O.n == 0);
	at("BUSY");
	CHECK(O.n == 0);
	CHECK(call_busy(&C));
	edge("DTMF 7");   /* still active */
	CHECK(has(&O, OUT_AT, "AT+VTS=7"));
	later(4000);
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "answered") && logrec(&O)->talk_s == 4);
	at("NO CARRIER");
	CHECK(O.n == 0);
	CHECK(!call_busy(&C));
}

/* ---- outgoing ------------------------------------------------------- */

T(outgoing_answered)
{
	fresh();
	edge("DIAL 0700000001 202");
	CHECK(seq(&O, W(OUT_FLAG_SET, NULL), W(OUT_AUDIO_START, NULL), W(OUT_EDGE, "STATE busy"),
		  W(OUT_TIMER, "TM_READY 3000"), W(OUT_CALL_STARTED, NULL)));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_LTE_CHECK"));
	CHECK(!find(&O, OUT_AT));
	CHECK(call_busy(&C));
	ready(4242);
	CHECK(has(&O, OUT_AT, "ATD0700000001;"));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_READY"));
	CHECK(has(&O, OUT_TIMER, "TM_DIAL 30000"));      /* P42 */
	at("^DSCI: 1,0,2,0,0,0700000001,129");
	CHECK(O.n == 1 && has(&O, OUT_TIMER_CANCEL, "TM_DIAL"));
	at("^DSCI: 1,0,3,0,0,0700000001,129");
	CHECK(O.n == 1 && has(&O, OUT_EDGE, "ALERTING"));
	at("^DSCI: 1,0,3,0,0,0700000001,129");
	CHECK(O.n == 0);
	at("^CONN: 1,0");             /* early media: not active */
	CHECK(O.n == 0);
	at("+CSSI: 2");
	CHECK(O.n == 0);
	at("^DSCI: 1,0,0,0,0,0700000001,129");
	CHECK(O.n == 1 && has(&O, OUT_EDGE, "ACTIVE"));
	later(65000);
	at("^DSCI: 1,0,6,0,0,0700000001,129,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(!find(&O, OUT_MAIL));
	const struct call_record *r = logrec(&O);
	CHECK(r != NULL);
	if (r) {
		CHECK_STR(r->dir, "out"); CHECK_STR(r->number, "0700000001"); CHECK_STR(r->ext, "202");
		CHECK_STR(r->result, "answered"); CHECK_STR(r->note, "forwarded"); CHECK(r->talk_s == 65);
		CHECK_STR(r->cause, "16");
	}
}

/* DIAL + ready + ATD sent. */
static void outgoing_dialled(void)
{
	edge("DIAL 0700000003 202");
	ready(4242);
	CHECK(has(&O, OUT_AT, "ATD0700000003;"));
}

T(outgoing_busy)
{
	fresh();
	outgoing_dialled();
	at("^DSCI: 1,0,2,0,0,0700000003,129");
	at("^DSCI: 1,0,6,0,0,0700000003,129,,17");
	CHECK(end_of_call(&O, "END 17"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "busy") && logrec(&O)->talk_s == 0);
	CHECK(!find(&O, OUT_MAIL));

	fresh();   /* variant: plain BUSY line */
	outgoing_dialled();
	at("BUSY");
	CHECK(seq(&O, W(OUT_AT, "ATH"), W(OUT_EDGE, "END -")));   /* P41 */
	CHECK(end_of_call(&O, "END -"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "busy"));
}

T(outgoing_no_answer)
{
	fresh();
	outgoing_dialled();
	at("^DSCI: 1,0,3,0,0,0700000003,129");
	later(60000);
	at("^DSCI: 1,0,6,0,0,0700000003,129,,31");
	CHECK(end_of_call(&O, "END 31"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "no-answer"));
	CHECK(!find(&O, OUT_MAIL));
}

T(ready_timeout_out)
{
	fresh();
	edge("DIAL 0700000004 202");
	later(3000);
	timer(TM_READY);
	CHECK(seq(&O, W(OUT_EDGE, "ERR noaudio"), W(OUT_EDGE, "END -")));
	CHECK(end_of_call(&O, "END -"));
	CHECK(!has_at_prefix(&O, "ATD") && !find(&O, OUT_AT));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "failed") && !strcmp(logrec(&O)->dir, "out"));
	ready(4242);
	CHECK(O.n == 0);
	CHECK(!call_busy(&C));
}

T(dial_while_busy)
{
	fresh();
	incoming_active();
	edge("DIAL 0700000005 202");
	CHECK(has(&O, OUT_EDGE, "END -"));
	CHECK(!has_at_prefix(&O, "ATD") && !find(&O, OUT_AT));
	CHECK(count(&O, OUT_LOG, NULL) == 1 && O.n == 2);
	const struct call_record *r = logrec(&O);
	CHECK(r && !strcmp(r->result, "refused-busy") && !strcmp(r->dir, "out") &&
	      !strcmp(r->number, "0700000005") && !strcmp(r->ext, "202"));
	ready(4243);
	CHECK(!has_at_prefix(&O, "ATD"));
	CHECK(call_busy(&C));
	later(2000);
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");   /* first call still ends normally */
	CHECK(end_of_call(&O, "END 16"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "answered") && !strcmp(logrec(&O)->number, "0700000001"));

	fresh();   /* also while waiting for READY of another dial */
	edge("DIAL 0700000001 202");
	edge("DIAL 0700000005 203");
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "refused-busy"));
	ready(4242);
	CHECK(has(&O, OUT_AT, "ATD0700000001;") && count(&O, OUT_AT, NULL) == 1);
}

T(dial_dash)
{
	fresh();
	edge("DIAL - 202");
	CHECK(O.n == 2 && has(&O, OUT_EDGE, "END -"));
	const struct call_record *r = logrec(&O);
	CHECK(r && !strcmp(r->result, "refused-rule") && !strcmp(r->dir, "out") && !strcmp(r->number, "-") &&
	      !strcmp(r->ext, "202") && r->start == K.wall);
	CHECK(!find(&O, OUT_AUDIO_START) && !find(&O, OUT_FLAG_SET) && !find(&O, OUT_AT));
	CHECK(!call_busy(&C));
	ready(4242);
	CHECK(O.n == 0);
}

T(dial_disallowed)
{
	fresh();
	call_set_dial_allowed(&C, false);
	edge("DIAL 00990700000001 202");
	CHECK(O.n == 2 && has(&O, OUT_EDGE, "END -"));
	const struct call_record *r = logrec(&O);
	CHECK(r && !strcmp(r->result, "refused-rule") && !strcmp(r->dir, "out") &&
	      !strcmp(r->number, "00990700000001") && !strcmp(r->ext, "202"));
	CHECK(!find(&O, OUT_AUDIO_START) && !find(&O, OUT_FLAG_SET) && !find(&O, OUT_AT));
	CHECK(!call_busy(&C));

	/* Also refused while another call is active, without disturbing it. */
	fresh();
	incoming_active();
	call_set_dial_allowed(&C, false);
	edge("DIAL 00990700000001 202");
	CHECK(O.n == 2 && has(&O, OUT_EDGE, "END -"));
	r = logrec(&O);
	CHECK(r && !strcmp(r->result, "refused-rule"));
	CHECK(call_busy(&C));

	/* Re-allowing lets a normal dial proceed. */
	fresh();
	call_set_dial_allowed(&C, false);
	edge("DIAL 00990700000001 202");
	call_set_dial_allowed(&C, true);
	edge("DIAL 0700000002 202");
	CHECK(find(&O, OUT_AUDIO_START) && has(&O, OUT_EDGE, "STATE busy"));
	CHECK(call_busy(&C));
}

T(dtmf)
{
	fresh();
	edge("DTMF 5");          /* idle */
	CHECK(O.n == 0);
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	edge("DTMF 5");          /* ringing */
	CHECK(O.n == 0);
	edge("ANSWER 100");
	ready(4242);
	at("^DSCI: 1,1,0,0,0,0700000001,161");
	edge("DTMF 5");
	CHECK(O.n == 1 && has(&O, OUT_AT, "AT+VTS=5"));
	edge("DTMF #");
	CHECK(has(&O, OUT_AT, "AT+VTS=#"));
}

T(refused_logged)
{
	fresh();
	edge("REFUSED 0044123 100 rule");
	CHECK(O.n == 1);
	const struct call_record *r = logrec(&O);
	CHECK(r != NULL);
	if (r) {
		CHECK_STR(r->dir, "out"); CHECK_STR(r->number, "0044123"); CHECK_STR(r->ext, "100");
		CHECK_STR(r->result, "refused-rule"); CHECK(r->start == K.wall);
	}
	CHECK(!find(&O, OUT_AT) && !find(&O, OUT_EDGE));
	CHECK(!call_busy(&C));
	edge("REFUSED 0700000006 101 paused");
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "refused-paused"));
	edge("REFUSED 0700000006 101 outage");
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "refused-outage"));
}

T(refused_while_active)
{
	fresh();
	incoming_active();
	edge("REFUSED 0700000007 101 busy");
	CHECK(O.n == 1 && find(&O, OUT_LOG));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "refused-busy") && !strcmp(logrec(&O)->number, "0700000007"));
	CHECK(!find(&O, OUT_AT) && !find(&O, OUT_EDGE));
	CHECK(call_busy(&C));
	edge("DTMF 1");
	CHECK(has(&O, OUT_AT, "AT+VTS=1"));
	later(3000);
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "answered") && logrec(&O)->talk_s == 3);
}

/* ---- our side ends it ------------------------------------------------ */

T(trunkd_gone_mid_call)
{
	fresh();
	incoming_active();
	gone();
	CHECK(has(&O, OUT_AT, "ATH") && has(&O, OUT_TIMER, "TM_HANGUP 5000"));
	CHECK(no_end(&O));
	gone();   /* again: nothing new */
	CHECK(O.n == 0);
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_HANGUP"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "answered"));
	at("NO CARRIER");
	CHECK(O.n == 0);
	timer(TM_HANGUP);
	CHECK(O.n == 0);
}

T(hangup_failed)
{
	fresh();
	incoming_active();
	edge("HANGUP failed");
	CHECK(has(&O, OUT_AT, "ATH") && has(&O, OUT_TIMER, "TM_HANGUP 5000"));
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "failed"));
}

T(hangup_safety)
{
	fresh();
	outgoing_dialled();
	at("^DSCI: 1,0,0,0,0,0700000003,129");
	edge("HANGUP");
	CHECK(has(&O, OUT_AT, "ATH") && has(&O, OUT_TIMER, "TM_HANGUP 5000"));
	later(5000);
	timer(TM_HANGUP);
	CHECK(seq(&O, W(OUT_AT, "ATH"), W(OUT_EDGE, "END -")));   /* P41: make sure */
	CHECK(end_of_call(&O, "END -"));
	CHECK(has(&O, OUT_TIMER, "TM_RECHECK 2000"));
	CHECK(!has(&O, OUT_TIMER_CANCEL, "TM_HANGUP"));   /* it just fired */
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "answered") && logrec(&O)->talk_s == 5);
	at("^DSCI: 1,0,6,0,0,0700000003,129,,16");      /* late release line */
	CHECK(O.n == 0);
}

T(hangup_before_dial)
{
	fresh();
	edge("DIAL 0700000008 202");
	edge("HANGUP");
	CHECK(end_of_call(&O, "END -"));
	CHECK(!find(&O, OUT_AT));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_READY"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "no-answer"));
	ready(4242);
	CHECK(O.n == 0);

	fresh();   /* trunkd gone while waiting for READY */
	edge("DIAL 0700000008 202");
	gone();
	CHECK(end_of_call(&O, "END -") && !find(&O, OUT_AT));
	ready(4242);
	CHECK(O.n == 0);
}

T(hangup_while_answering)
{
	fresh();
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	edge("ANSWER 100");
	edge("HANGUP");
	CHECK(has(&O, OUT_AT, "ATH") && has(&O, OUT_TIMER, "TM_HANGUP 5000"));
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_READY"));
	ready(4242);
	CHECK(O.n == 0);
	timer(TM_READY);
	CHECK(O.n == 0);
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "missed") && find(&O, OUT_MAIL));
}

T(port_lost_mid_call)
{
	fresh();
	incoming_active();
	lost();
	CHECK(end_of_call(&O, "END -"));
	CHECK(!find(&O, OUT_AT));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "failed"));
	CHECK(!call_busy(&C));
	lost();
	CHECK(O.n == 0);
}

T(double_release)
{
	fresh();
	incoming_active();
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(end_of_call(&O, "END 16"));
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(O.n == 0);
	at("NO CARRIER");
	CHECK(O.n == 0);
	at("^DSCI: 1,1,0,0,0,0700000001,161");
	CHECK(O.n == 0);
	edge("HANGUP");
	CHECK(O.n == 0);
	edge("ANSWER 100");
	CHECK(O.n == 0);
	edge("REJECTWAIT");
	CHECK(O.n == 0);
	gone();
	CHECK(O.n == 0);
}

T(lte_check_deferred_by_next_call)
{
	fresh();
	incoming_active();
	at("^DSCI: 1,1,6,0,0,0700000001,161,,16");
	CHECK(has(&O, OUT_TIMER, "TM_LTE_CHECK 30000"));
	later(10000);
	at("^DSCI: 1,1,4,0,0,0700000002,161");
	CHECK(has(&O, OUT_TIMER_CANCEL, "TM_LTE_CHECK"));
	CHECK(has(&O, OUT_EDGE, "RING 0700000002"));
	at("NO CARRIER");
	CHECK(has(&O, OUT_TIMER, "TM_LTE_CHECK 30000"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->number, "0700000002"));
}

T(dryrun)
{
	fresh();
	call_set_dryrun(&C, true);
	edge("DIAL 119 100");
	CHECK(has(&O, OUT_AUDIO_START, NULL));
	ready(4242);
	CHECK(!has_at_prefix(&O, "ATD"));
	CHECK(!has(&O, OUT_TIMER, "TM_DIAL"));
	CHECK(has(&O, OUT_SYSLOG, "dry run: would dial 119"));
	CHECK(end_of_call(&O, "END -"));
	const struct call_record *r = logrec(&O);
	CHECK(r && !strcmp(r->result, "failed") && !strcmp(r->note, "dryrun") && !strcmp(r->number, "119"));
	CHECK(!call_busy(&C));
}

T(incoming_during_ready_wait)
{
	fresh();
	edge("DIAL 0700000009 202");
	at("^DSCI: 1,1,4,0,0,0700000001,161");
	CHECK(seq(&O, W(OUT_EDGE, "END -"), W(OUT_LOG, NULL), W(OUT_EDGE, "STATE idle"),
		  W(OUT_FLAG_SET, NULL), W(OUT_EDGE, "STATE busy"), W(OUT_EDGE, "RING 0700000001"),
		  W(OUT_AUDIO_START, NULL), W(OUT_CALL_STARTED, NULL)));
	const struct call_record *r = logrec(&O);
	CHECK(r && !strcmp(r->dir, "out") && !strcmp(r->result, "failed") && !strcmp(r->number, "0700000009"));
	CHECK(!find(&O, OUT_MAIL));
	CHECK(!find(&O, OUT_AT));
	CHECK(call_busy(&C));
	ready(4242);
	CHECK(!has_at_prefix(&O, "ATD"));
	edge("ANSWER 100");
	CHECK(has(&O, OUT_AT, "ATA"));
	at("^DSCI: 1,1,0,0,0,0700000001,161");
	CHECK(has(&O, OUT_EDGE, "ACTIVE"));
}


/* ---- making sure the modem released the call (P41, P42) --------------- */

/* C1, second route: an id-less end line that belonged to an older call ends
 * the current outgoing call, so the modem must hear ATH too, or it keeps
 * dialling a paid call that mobiled has forgotten. */
T(idless_end_hangs_up_first)
{
	fresh();
	outgoing_dialled();
	at("NO CARRIER");
	CHECK(seq(&O, W(OUT_AT, "ATH"), W(OUT_EDGE, "END -")));
	CHECK(end_of_call(&O, "END -"));
	CHECK(has(&O, OUT_TIMER, "TM_RECHECK 2000"));
	CHECK(!call_busy(&C));
	/* a later DSCI for the call reaches an idle machine: the re-check is
	 * what still catches it */
	at("^DSCI: 1,0,0,0,0,0700000003,129");
	CHECK(O.n == 0);
	later(2000);
	timer(TM_RECHECK);
	CHECK(has(&O, OUT_AT, "AT+CLCC") && has(&O, OUT_TIMER, "TM_RECHECK 2000"));
	at("+CLCC: 1,0,0,0,0,\"0700000003\",129");
	CHECK(count(&O, OUT_AT, "ATH") == 1);
	at("+CLCC: 1,0,0,0,0,\"0700000003\",129");   /* at most one ATH */
	CHECK(O.n == 0);
}

/* R8 with a second call around: no blind ATH (P21); the re-check hangs up
 * only a call that is not ringing or waiting. */
T(r8_with_waiting_call)
{
	fresh();
	incoming_active();
	at("^DSCI: 2,1,5,0,0,0700000002,161");
	CHECK(has(&O, OUT_EDGE, "WAITING 0700000002"));
	edge("HANGUP");
	CHECK(has(&O, OUT_AT, "ATH"));
	later(5000);
	timer(TM_HANGUP);
	CHECK(!find(&O, OUT_AT));
	CHECK(end_of_call(&O, "END -"));
	CHECK(has(&O, OUT_TIMER, "TM_RECHECK 2000"));
	later(2000);
	timer(TM_RECHECK);
	CHECK(has(&O, OUT_AT, "AT+CLCC"));
	at("+CLCC: 2,1,5,0,0,\"0700000002\",161");   /* waiting: never ATH */
	CHECK(O.n == 0);
	at("+CLCC: 2,1,4,0,0,\"0700000002\",161");   /* ringing: never ATH */
	CHECK(O.n == 0);
	at("+CLCC: 1,1,0,0,0,\"0700000001\",161");   /* ours, still up */
	CHECK(count(&O, OUT_AT, "ATH") == 1 && count(&O, OUT_AT, NULL) == 1);
}

/* The re-check's lines count only inside its window, and a new call drops it. */
T(recheck_window_and_new_call)
{
	fresh();
	outgoing_dialled();
	at("NO CARRIER");
	later(2000);
	timer(TM_RECHECK);
	CHECK(has(&O, OUT_AT, "AT+CLCC"));
	later(2000);
	timer(TM_RECHECK);   /* window over */
	CHECK(O.n == 0);
	at("+CLCC: 1,0,0,0,0,\"0700000003\",129");
	CHECK(O.n == 0);

	fresh();
	outgoing_dialled();
	at("NO CARRIER");
	at("^DSCI: 1,1,4,0,0,0700000001,161");   /* a new call before the check */
	CHECK(has(&O, OUT_EDGE, "RING 0700000001"));
	later(2000);
	timer(TM_RECHECK);
	CHECK(O.n == 0);   /* busy: no AT+CLCC */
	at("+CLCC: 1,1,4,0,0,\"0700000001\",161");
	CHECK(O.n == 0);
	CHECK(call_busy(&C));
}

/* I1: no modem port, or the port is still being probed: the dial ends at
 * once with a row, and nothing reaches the modem. */
T(dial_modem_down)
{
	fresh();
	call_set_modem(&C, false);
	edge("DIAL 0700000002 202");
	CHECK(O.n == 2 && has(&O, OUT_EDGE, "END -"));
	const struct call_record *r = logrec(&O);
	CHECK(r != NULL);
	if (r) {
		CHECK_STR(r->dir, "out"); CHECK_STR(r->number, "0700000002"); CHECK_STR(r->ext, "202");
		CHECK_STR(r->result, "failed"); CHECK_STR(r->note, "modem-reset"); CHECK(r->start == K.wall);
	}
	CHECK(!find(&O, OUT_AUDIO_START) && !find(&O, OUT_FLAG_SET) && !find(&O, OUT_AT));
	CHECK(!call_busy(&C));
	edge("DIAL - 202");   /* nothing to dial is still a rule refusal */
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "refused-rule"));
	call_set_modem(&C, true);
	edge("DIAL 0700000002 202");
	CHECK(has(&O, OUT_AUDIO_START, NULL) && call_busy(&C));
}

/* P42: ATD with no ^DSCI for it within 30 s (refused with ERROR, or lost). */
T(dial_no_progress)
{
	fresh();
	outgoing_dialled();
	CHECK(has(&O, OUT_TIMER, "TM_DIAL 30000"));
	later(30000);
	timer(TM_DIAL);
	CHECK(seq(&O, W(OUT_AT, "ATH"), W(OUT_EDGE, "END -")));
	CHECK(end_of_call(&O, "END -"));
	CHECK(logrec(&O) && !strcmp(logrec(&O)->result, "failed"));
	CHECK(has(&O, OUT_TIMER, "TM_RECHECK 2000"));

	fresh();   /* the house hangs up first: R8 takes over, the dial timer goes */
	outgoing_dialled();
	edge("HANGUP");
	CHECK(has(&O, OUT_AT, "ATH") && has(&O, OUT_TIMER_CANCEL, "TM_DIAL"));
	timer(TM_DIAL);
	CHECK(O.n == 0);

	fresh();   /* refused at once: the release line ends it and cancels the timer */
	outgoing_dialled();
	at("^DSCI: 1,0,6,0,0,0700000003,129,,21");
	CHECK(end_of_call(&O, "END 21") && has(&O, OUT_TIMER_CANCEL, "TM_DIAL"));
	timer(TM_DIAL);
	CHECK(O.n == 0);
}

/* ---- edge-line safety ------------------------------------------------ */

T(long_cause_and_number)
{
	fresh();
	at("^DSCI: 1,1,4,0,0,+07000000010000000000,145");   /* '+' and 20 digits = 21 chars */
	CHECK(has(&O, OUT_EDGE, "RING -"));
	at("^DSCI: 2,1,5,0,0,+07000000010000000000,145");
	CHECK(has(&O, OUT_EDGE, "WAITING -"));
	at("^DSCI: 1,1,6,0,0,+07000000010000000000,145,,1234567");
	CHECK(end_of_call(&O, "END -"));
	const struct call_record *r = logrec(&O);
	CHECK(r && !strcmp(r->cause, "1234567") && !strcmp(r->number, "+07000000010000000000"));
}

T(stray_lines_when_idle)
{
	fresh();
	at("^DSCI: 1,0,3,0,0,0700000001,129");
	at("^DSCI: 2,1,5,0,0,0700000002,161");
	at("BUSY");
	at("NO ANSWER");
	at("+CSSI: 2");
	at("^CEND: 1,,104,16");
	CHECK(O.n == 0);
	at("+CLCC: 1,0,0,0,0,\"0700000001\",129");   /* no re-check pending */
	CHECK(O.n == 0);
	timer(TM_READY); timer(TM_HANGUP); timer(TM_AUDIO_KILL); timer(TM_LTE_CHECK);
	timer(TM_DIAL); timer(TM_RECHECK);
	CHECK(O.n == 0);
	edge("STATE idle");
	CHECK(O.n == 0);
	CHECK(!call_busy(&C));
}

int main(void)
{
	RUN(incoming_answered);
	RUN(incoming_ready_first);
	RUN(incoming_missed);
	RUN(caller_gone_during_ready_wait);
	RUN(ready_timeout_in);
	RUN(repeated_ring_lines);
	RUN(withheld);
	RUN(waiting_call);
	RUN(waiting_reject_no_carrier_ignored);
	RUN(outgoing_answered);
	RUN(outgoing_busy);
	RUN(outgoing_no_answer);
	RUN(ready_timeout_out);
	RUN(dial_while_busy);
	RUN(dial_dash);
	RUN(dial_disallowed);
	RUN(dtmf);
	RUN(refused_logged);
	RUN(refused_while_active);
	RUN(trunkd_gone_mid_call);
	RUN(hangup_failed);
	RUN(hangup_safety);
	RUN(hangup_before_dial);
	RUN(hangup_while_answering);
	RUN(port_lost_mid_call);
	RUN(double_release);
	RUN(lte_check_deferred_by_next_call);
	RUN(dryrun);
	RUN(incoming_during_ready_wait);
	RUN(long_cause_and_number);
	RUN(stray_lines_when_idle);
	RUN(idless_end_hangs_up_first);
	RUN(r8_with_waiting_call);
	RUN(recheck_window_and_new_call);
	RUN(dial_modem_down);
	RUN(dial_no_progress);
	return t_exit();
}
