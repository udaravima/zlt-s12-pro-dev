/* trunkd call state machine. Pure logic: ARI events, edge messages, timers,
 * REST failures and connection changes in; a list of outputs out. No
 * sockets, no clock reads, no syslog calls.
 *
 * Contract:
 * - Every trunk_on_* clears *o first, then fills it (at most TRUNK_OUTS_MAX;
 *   if it would overflow, the last slot is a TO_SYSLOG saying so). The I/O
 *   shell executes the outputs in order.
 * - All outputs form one FIFO: a TO_EDGE waits for every TO_REST queued
 *   before it, and outputs from a later trunk_on_* call (a failure callback
 *   included) run after everything already queued. Otherwise a HANGUP could
 *   overtake the DIAL it cancels, and mobiled would dial a call nobody is on.
 * - TO_REST: one ARI request (method, uri, q[0..nq), body or ""). trunkd
 *   picks every id itself (R5), so no response is ever parsed for an id.
 *   The shell sends them one at a time; when one fails (non-2xx or its 10 s
 *   timeout) it calls trunk_on_rest_failed(tag, seq) with the tag and the
 *   seq of the failed output. A failure whose seq is not the current call's
 *   belongs to a call that has ended and is ignored (no outputs), so it can
 *   never end the next call. A failed RQ_ANSWER, RQ_EXTMEDIA, RQ_BRIDGE or
 *   RQ_ADD makes the shell first drop every output (TO_REST and TO_EDGE
 *   alike) still queued from the same output list, then call
 *   trunk_on_rest_failed: each depends on the one before it. A failed
 *   answer so drops its ringback and its DIAL (mobiled never hears of the
 *   call), yet the machine still sends HANGUP failed as a safety net: a
 *   spare HANGUP to an idle mobiled is harmless, a DIAL that got through
 *   with nothing to hang it up costs credit. A failed bridge-up drops the
 *   RQ_STOP of the ringback, which must not run when the audio did not
 *   come up. The keys kept for an 8XX extension (early) go in the same
 *   list behind RQ_ADD and are wiped as they go, so a failed bridge-up
 *   loses them: the caller has to press them again. Other failures (a
 *   DELETE of a channel that is already gone) drop nothing.
 * - Every output carries seq: the call that produced it (struct trunk's
 *   seq when it was emitted). All outputs of one list share it, except a
 *   list that ends one call and starts the next (a RING during a refusal
 *   prompt or busy tone, M8): the ending call's outputs, then the new
 *   call's, with seq + 1.
 * - TO_EDGE: text is one edge line without "\n". Never emitted while the
 *   edge is down.
 * - TO_TIMER: arm timer (TT_*) for ms milliseconds, replacing any armed
 *   one. TO_TIMER_CANCEL: disarm it. The shell keeps the TO_TIMER's seq and
 *   passes it to trunk_on_timer: a fire whose seq is not the current call's
 *   (its cancel was still queued behind a request) is ignored (M2). The
 *   machine also ignores a timer that fires in the wrong state.
 * - TO_SYSLOG: text is ready to log; numbers are already masked (R15).
 * - trunk_on_ws_connected: call it when a new websocket connection has
 *   registered the app (connections that never register are ignored). It
 *   ends a call still held (HANGUP if mobiled has it, DELETEs); the shell
 *   also uses it to end a held call before it stops (P44) and after a FIFO
 *   overflow (P45).
 * - StasisStart: ids trunkd made itself (mt<seq>-…) are ignored for the
 *   current call's seq; any other seq is a stale call's channel and is
 *   deleted (P44).
 * - trunk_on_edge_lost: the edge connection to mobiled dropped. The edge is
 *   up again from the next HELLO.
 */
#ifndef TRUNK_H
#define TRUNK_H
#include <stdbool.h>
#include <stdint.h>
#include "ari.h"
#include "edge.h"
#include "rules.h"

enum req_tag { RQ_ORIGINATE, RQ_ANSWER, RQ_PLAY, RQ_STOP, RQ_DTMF, RQ_EXTMEDIA, RQ_BRIDGE, RQ_ADD, RQ_DELETE };
enum tout_kind { TO_REST, TO_EDGE, TO_TIMER, TO_TIMER_CANCEL, TO_SYSLOG };

struct tout {
	enum tout_kind kind;
	enum req_tag tag;
	char method[8];
	char uri[128];
	struct { char name[24], value[128]; } q[10];
	int nq;
	char body[96];
	char text[128];
	int timer, ms;
	uint64_t seq;   /* the call that produced it; pass it back on failure */
};

#define TRUNK_OUTS_MAX 16
struct touts { struct tout v[TRUNK_OUTS_MAX]; int n; };

enum { TT_SAFETY, TT_BUSY, TT_DIRECT, TT_COUNT };

#define TRUNK_SAFETY_MS       43000   /* incoming: nobody answered (spec: 43 s) */
#define TRUNK_BUSY_MS         3000    /* outgoing: busy tone before the hang-up */
#define TRUNK_DIRECT_MS       10000   /* direct-dial: wait for first extension digit */
#define TRUNK_DIRECT_DIGIT_MS 4000    /* direct-dial: inter-digit timeout */

/* NONE: no call. IN_DIRECT: allow-listed caller answered, collecting extension
 * digits. IN_RINGING: house channel originated, safety timer armed. For an
 * 8XX extension the caller's keys are kept meanwhile and follow RQ_ADD.
 * IN_ANSWERED: ANSWER sent. IN_BRIDGED / OUT_BRIDGED: bridge-up requested.
 * OUT_DIALLING: answered, ringback playing, DIAL sent. REFUSING: a handset
 * refusal prompt is playing (no call reached mobiled). ENDING: mobiled's
 * call is over (END, or ERR noaudio); the house channel gets a busy tone or
 * a prompt, then is hung up. */
enum trunk_state { TS_NONE, TS_IN_DIRECT, TS_IN_RINGING, TS_IN_ANSWERED, TS_IN_BRIDGED,
		   TS_OUT_DIALLING, TS_OUT_BRIDGED, TS_REFUSING, TS_ENDING };

struct trunk {
	enum trunk_state st;
	uint64_t seq;            /* ids of the call held, or of the next call */
	bool edge_up;            /* HELLO seen and the edge not lost since */
	bool line_busy;          /* edge STATE (busy until the first HELLO) */
	enum wan_state wan;      /* edge WAN (WAN_NONE until the first HELLO) */
	/* per call, cleared when the call ends */
	char chan[64];           /* house-side channel id */
	char second[33];         /* SECOND given to this incoming call, "" if none */
	char direct_caller[33];  /* caller ID saved for direct-dial originate */
	char direct_digits[8];   /* extension digits collected in TS_IN_DIRECT */
	bool direct_em_up;       /* StasisStart seen on mt<seq>-em in TS_IN_DIRECT */
	bool direct_prompt_on;   /* mt<seq>-dp prompt is playing on -em */
	char early[10];          /* keys for a ringing 8XX: PIN digits, never print */
	bool early_seen;         /* a key came after the extension, kept or not */
	bool active;             /* edge ACTIVE seen */
	int audio_tries;         /* bridge-up attempts made */
	bool audio_failed;       /* the latest attempt failed */
	enum req_tag audio_step; /* the request that failed: a retry starts there */
	bool mobiled_live;       /* mobiled still has this call (no END yet) */
	bool prompt;             /* ENDING/REFUSING: the -pb prompt is playing */
	bool tm_safety, tm_busy, tm_direct; /* armed */
};

void trunk_init(struct trunk *t, uint64_t seq_start);
void trunk_on_ari(struct trunk *t, const struct ari_event *e, const struct mt_conf *c, struct touts *o);
void trunk_on_edge(struct trunk *t, const struct edge_msg *m, const struct mt_conf *c, struct touts *o);
void trunk_on_timer(struct trunk *t, int timer, uint64_t seq, struct touts *o);
void trunk_on_rest_failed(struct trunk *t, enum req_tag tag, uint64_t seq, struct touts *o);
void trunk_on_ws_connected(struct trunk *t, struct touts *o);
void trunk_on_edge_lost(struct trunk *t, struct touts *o);
#endif
