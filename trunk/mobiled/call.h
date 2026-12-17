/* mobiled call state machine. Pure logic: inputs (modem lines, edge
 * messages, timers, audio READY, trunkd gone, AT port lost) produce a list
 * of outputs for main to carry out. No I/O and no clock reads.
 *
 * Contract:
 * - Every call_on_* clears *o first, then fills it (at most CALL_OUTS_MAX).
 *   main executes the outputs in order.
 * - Timers are armed only by OUT_TIMER (timer + ms, milliseconds) and
 *   cancelled by OUT_TIMER_CANCEL. The machine reacts to TM_READY,
 *   TM_HANGUP, TM_DIAL and TM_RECHECK; TM_AUDIO_KILL and TM_LTE_CHECK belong
 *   to main.
 * - P41: the machine never ends a call's bookkeeping without making sure
 *   the modem released it. An end the modem did not confirm (R8 expiry, an
 *   id-less end line, no ^DSCI after ATD) sends ATH first (none once a
 *   second call has been seen: P21), then, CALL_RECHECK_MS later and only
 *   if no new call has started, AT+CLCC; for CALL_RECHECK_MS after that,
 *   the first +CLCC line for a call that is not ringing or waiting (state
 *   4 or 5) gets one ATH.
 * - OUT_CALL_STARTED: main calls wan_call_started. OUT_CALL_ENDED: no timer
 *   meaning (the end-of-call block arms TM_LTE_CHECK itself).
 * - call_on_ready must only be called for the modemaudio started by the
 *   current call's OUT_AUDIO_START (main filters stale READY lines).
 */
#ifndef CALL_H
#define CALL_H
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "at.h"
#include "calllog.h"
#include "edge.h"

enum out_kind { OUT_AT, OUT_EDGE, OUT_AUDIO_START, OUT_AUDIO_STOP, OUT_FLAG_SET, OUT_FLAG_CLEAR,
		OUT_LOG, OUT_MAIL, OUT_TIMER, OUT_TIMER_CANCEL, OUT_SYSLOG, OUT_CALL_STARTED,
		OUT_CALL_ENDED };

/* text: OUT_AT command without "\r"; OUT_EDGE line without "\n"; OUT_SYSLOG
 * message; OUT_TIMER/OUT_TIMER_CANCEL the timer's name ("TM_READY"), for
 * logging only. timer/ms: OUT_TIMER, OUT_TIMER_CANCEL. rec: OUT_LOG, OUT_MAIL. */
struct out { enum out_kind kind; char text[128]; int timer; int ms; struct call_record rec; };

#define CALL_OUTS_MAX 24
struct outs { struct out v[CALL_OUTS_MAX]; int n; };

enum { TM_READY, TM_AUDIO_KILL, TM_HANGUP, TM_LTE_CHECK, TM_DIAL, TM_RECHECK, TM_N };

#define CALL_READY_MS     3000   /* wait for modemaudio READY */
#define CALL_AUDIO_KILL_MS 2000  /* kill modemaudio this long after the end */
#define CALL_HANGUP_MS    5000   /* ATH with no release line: ATH again, end anyway (R8, P41) */
#define CALL_LTE_CHECK_MS 30000  /* LTE check after a call (R19) */
#define CALL_DIAL_MS      30000  /* ATD with no ^DSCI for our call: ATH, end failed (P42) */
#define CALL_RECHECK_MS   2000   /* after an unconfirmed end: wait, AT+CLCC, read its lines (P41) */

struct clk { int64_t mono_ms; time_t wall; };

enum call_state { CS_IDLE, CS_IN_RINGING, CS_IN_ANSWERING, CS_OUT_WAIT_READY, CS_OUT_DIALLED,
		  CS_ACTIVE, CS_HANGING_UP };

struct call {
	enum call_state st;
	bool dryrun;          /* set by main before each DIAL */
	bool modem_down;      /* set by main before each DIAL: no port, or not probed yet (P42) */
	bool dial_disallowed; /* set by main before each DIAL: dial_classify == DIAL_RULE */
	/* per call, reset at call start */
	bool out;             /* outgoing */
	int id;               /* modem call id, -1 until known */
	bool ready;           /* modemaudio printed READY */
	int audio_pid;        /* pid that came with READY, 0 if none */
	bool ata_sent;
	bool alerting_sent;
	bool went_active;
	int64_t active_ms;    /* mono ms when it went active */
	bool failed;          /* failed mark: READY timeout, HANGUP failed, port lost, dryrun, P16 */
	bool busy_line;       /* a BUSY line was seen */
	bool forwarded;       /* +CSSI: 2 */
	bool call_dryrun;     /* this call is a dry run (R7) */
	bool waiting_seen;    /* a second call appeared during this call (P21) */
	int waiting_id;       /* id of the second call, -1 if none */
	bool waiting_rejected;
	bool tm_ready, tm_hangup, tm_dial;   /* armed */
	int recheck;          /* P41, after an unconfirmed end: 0 off, 1 AT+CLCC due, 2 its lines count */
	char dial[24];        /* outgoing digits */
	struct call_record rec;
};

void call_init(struct call *c);
void call_set_dryrun(struct call *c, bool on);
/* up: the AT port is open and probed. A DIAL while it is not ends at once,
 * logged failed with note modem-reset (P42). */
void call_set_modem(struct call *c, bool up);
/* ok: dial_classify(digits, conf) != DIAL_RULE. A disallowed DIAL ends at
 * once (END -, logged refused-rule), never reaching the modem. */
void call_set_dial_allowed(struct call *c, bool ok);
void call_on_at(struct call *c, const struct at_line *l, struct clk k, struct outs *o);
void call_on_edge(struct call *c, const struct edge_msg *m, struct clk k, struct outs *o);
void call_on_ready(struct call *c, int pid, struct clk k, struct outs *o);
void call_on_timer(struct call *c, int timer, struct clk k, struct outs *o);
void call_on_trunkd_gone(struct call *c, struct clk k, struct outs *o);
void call_on_port_lost(struct call *c, struct clk k, struct outs *o);
/* True from call start until its end-of-call has run. */
bool call_busy(const struct call *c);
#endif
