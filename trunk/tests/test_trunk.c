/* trunkd call state machine: events in, list of outputs out. */
#include "t.h"
#include "ari.h"
#include "edge.h"
#include "rules.h"
#include "trunk.h"

/* ---- helpers -------------------------------------------------------- */

static struct trunk TR;
static struct touts O;
static struct mt_conf C;

/* Outgoing channel ids differ from their names, so a URI built from the
 * wrong field fails. */
#define SOFT_ID   "1765700000.5"
#define SOFT_NAME "PJSIP/202-00000005"
#define HAND_ID   "1765700000.7"
#define HAND_NAME "AudioSocket/127.0.0.1:4580-0000002a"
#define SOFT2_ID   "1765700000.9"
#define SOFT2_NAME "PJSIP/202-00000009"

/* Every TO_EDGE text the machine emits must parse; the list never overflows;
 * every output belongs to the call that made it: within one list the seq
 * stays the same. Only an M8 list (a RING taken during a refusal or busy
 * tone, marked by trunk.c's syslog line) carries two calls, so only there may
 * the seq go up by one. */
static void check_outs(void)
{
	int m8 = 0;
	for (int i = 0; i < O.n; i++)
		if (O.v[i].kind == TO_SYSLOG &&
		    strstr(O.v[i].text, "ring during a refusal or busy tone: that call ends"))
			m8 = 1;
	for (int i = 1; i < O.n; i++)
		if (O.v[i].seq != O.v[i - 1].seq && !(m8 && O.v[i].seq == O.v[i - 1].seq + 1)) {
			fprintf(stderr, "output %d has seq %llu, output %d has %llu\n", i,
				(unsigned long long)O.v[i].seq, i - 1, (unsigned long long)O.v[i - 1].seq);
			t_failures++;
			break;
		}
	for (int i = 0; i < O.n; i++) {
		struct edge_msg m;
		if (O.v[i].kind != TO_EDGE) continue;
		if (edge_parse(O.v[i].text, &m) == E_UNKNOWN) {
			fprintf(stderr, "unparseable TO_EDGE \"%s\"\n", O.v[i].text);
			t_failures++;
		}
	}
	CHECK(O.n >= 0 && O.n <= TRUNK_OUTS_MAX);
}

static void fresh(void)
{
	trunk_init(&TR, 1);
	memset(&O, 0, sizeof O);
	memset(&C, 0, sizeof C);
	C.enabled = true;
	const char *em[] = { "119", "110", "1990", "112" };
	for (int i = 0; i < 4; i++) strcpy(C.emergency[i], em[i]);
	C.nemergency = 4;
}

static void ed(const char *line)
{
	struct edge_msg m;
	CHECK(edge_parse(line, &m) != E_UNKNOWN);
	trunk_on_edge(&TR, &m, &C, &O);
	check_outs();
}

static void ari(const struct ari_event *e) { trunk_on_ari(&TR, e, &C, &O); check_outs(); }

static void stasis_start(const char *id, const char *name, const char *state, const char *conn,
			 int nargs, const char *a0, const char *a1)
{
	struct ari_event e;
	memset(&e, 0, sizeof e);
	e.type = ARI_STASIS_START;
	strcpy(e.app, "mobiletrunk");
	snprintf(e.chan_id, sizeof e.chan_id, "%s", id);
	snprintf(e.chan_name, sizeof e.chan_name, "%s", name);
	snprintf(e.chan_state, sizeof e.chan_state, "%s", state);
	snprintf(e.connected_num, sizeof e.connected_num, "%s", conn);
	e.nargs = nargs;
	if (nargs > 0) snprintf(e.args[0], sizeof e.args[0], "%s", a0);
	if (nargs > 1) snprintf(e.args[1], sizeof e.args[1], "%s", a1);
	ari(&e);
}

static void chan_event(enum ari_type type, const char *id)
{
	struct ari_event e;
	memset(&e, 0, sizeof e);
	e.type = type;
	strcpy(e.app, "mobiletrunk");
	snprintf(e.chan_id, sizeof e.chan_id, "%s", id);
	ari(&e);
}

static void dtmf(const char *id, const char *d)
{
	struct ari_event e;
	memset(&e, 0, sizeof e);
	e.type = ARI_DTMF;
	snprintf(e.chan_id, sizeof e.chan_id, "%s", id);
	snprintf(e.digit, sizeof e.digit, "%s", d);
	ari(&e);
}

static void pb_done(const char *pb)
{
	struct ari_event e;
	memset(&e, 0, sizeof e);
	e.type = ARI_PLAYBACK_FINISHED;
	snprintf(e.playback_id, sizeof e.playback_id, "%s", pb);
	ari(&e);
}

/* A timer the current call armed fires; timer_seq: one armed by call seq. */
static void timer_seq(int t, uint64_t seq) { trunk_on_timer(&TR, t, seq, &O); check_outs(); }
static void timer(int t)                { timer_seq(t, TR.seq); }
static void failed(enum req_tag tag, uint64_t seq) { trunk_on_rest_failed(&TR, tag, seq, &O); check_outs(); }
static void ws_connected(void)          { trunk_on_ws_connected(&TR, &O); check_outs(); }
static void edge_lost(void)             { trunk_on_edge_lost(&TR, &O); check_outs(); }

static int count(const struct touts *o, enum tout_kind kind)
{
	int n = 0;
	for (int i = 0; i < o->n; i++) n += o->v[i].kind == kind;
	return n;
}
static int nrest(const struct touts *o) { return count(o, TO_REST); }

/* The seq stamped on the first TO_REST with this tag: the call it is for. */
static uint64_t seq_of(const struct touts *o, enum req_tag t)
{
	for (int i = 0; i < o->n; i++)
		if (o->v[i].kind == TO_REST && o->v[i].tag == t) return o->v[i].seq;
	fprintf(stderr, "  no request with tag %d\n", (int)t);
	t_failures++;
	return 0;
}

/* The request with this tag in the latest output list fails. */
static void fails(enum req_tag tag) { failed(tag, seq_of(&O, tag)); }

/* Every output of the latest list carries this seq. */
static void all_seq(uint64_t seq)
{
	CHECK(O.n > 0);
	for (int i = 0; i < O.n; i++) CHECK(O.v[i].seq == seq);
}

/* The i-th TO_REST, or NULL. */
static const struct tout *rest(const struct touts *o, int i)
{
	for (int j = 0; j < o->n; j++)
		if (o->v[j].kind == TO_REST && i-- == 0) return &o->v[j];
	return NULL;
}

/* The i-th TO_REST has this method and uri. */
static int req(const struct touts *o, int i, const char *method, const char *uri)
{
	const struct tout *v = rest(o, i);
	if (v && !strcmp(v->method, method) && !strcmp(v->uri, uri)) return 1;
	fprintf(stderr, "  req %d: got %s %s, want %s %s\n", i, v ? v->method : "-", v ? v->uri : "-",
		method, uri);
	return 0;
}

/* Some query entry of the i-th TO_REST has this name and value. */
static int q(const struct touts *o, int i, const char *name, const char *value)
{
	const struct tout *v = rest(o, i);
	for (int j = 0; v && j < v->nq; j++)
		if (!strcmp(v->q[j].name, name) && !strcmp(v->q[j].value, value)) return 1;
	fprintf(stderr, "  req %d: no query %s=%s\n", i, name, value);
	return 0;
}

/* The i-th TO_REST has a query entry with this name (any value). */
static int hasq(const struct touts *o, int i, const char *name)
{
	const struct tout *v = rest(o, i);
	for (int j = 0; v && j < v->nq; j++)
		if (!strcmp(v->q[j].name, name)) return 1;
	return 0;
}

static const char *body(const struct touts *o, int i)
{
	const struct tout *v = rest(o, i);
	return v ? v->body : "(no request)";
}

static int tag(const struct touts *o, int i, enum req_tag t)
{
	const struct tout *v = rest(o, i);
	return v && v->tag == t;
}

static int edge(const struct touts *o, const char *text)
{
	for (int i = 0; i < o->n; i++)
		if (o->v[i].kind == TO_EDGE && !strcmp(o->v[i].text, text)) return 1;
	fprintf(stderr, "  no edge \"%s\"\n", text);
	return 0;
}

static int has_timer(const struct touts *o, enum tout_kind kind, int t, int ms)
{
	for (int i = 0; i < o->n; i++)
		if (o->v[i].kind == kind && o->v[i].timer == t && (kind != TO_TIMER || o->v[i].ms == ms))
			return 1;
	return 0;
}

/* Some TO_SYSLOG line contains needle. */
static int syslog_has(const struct touts *o, const char *needle)
{
	for (int i = 0; i < o->n; i++)
		if (o->v[i].kind == TO_SYSLOG && strstr(o->v[i].text, needle)) return 1;
	return 0;
}

/* Nothing but (optional) syslog lines. */
static int quiet(const struct touts *o) { return o->n == count(o, TO_SYSLOG); }

/* ---- scenario steps ------------------------------------------------- */

static void edge_up(const char *state, const char *wan)
{
	char buf[32];
	ed("HELLO 1");
	snprintf(buf, sizeof buf, "STATE %s", state); ed(buf);
	snprintf(buf, sizeof buf, "WAN %s", wan);     ed(buf);
}

/* An incoming call answered on the house phone. */
static void incoming_answered(void)
{
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	stasis_start("mt1-in", "Local/s@mobile-ring-00000001;1", "Up", "", 1, "in", NULL);
}

static void incoming_bridged(void) { incoming_answered(); ed("ACTIVE"); }

static void dial_soft(const char *digits) { stasis_start(SOFT_ID, SOFT_NAME, "Ring", "", 2, "dial", digits); }
static void dial_hand(const char *digits) { stasis_start(HAND_ID, HAND_NAME, "Up", "", 2, "dial", digits); }

/* An outgoing softphone call, DIAL sent. */
static void outgoing_dialling(void)
{
	fresh();
	edge_up("idle", "fibre");
	dial_soft("0700000001");
}

/* The four bridge-up requests of an outgoing call, from request i. */
static int out_bridge_up(const struct touts *o, int i)
{
	return req(o, i, "POST", "channels/externalMedia") && q(o, i, "channelId", "mt1-em")
	       && req(o, i + 1, "POST", "bridges") && q(o, i + 1, "bridgeId", "mt1-br")
	       && req(o, i + 2, "DELETE", "playbacks/mt1-rb") && tag(o, i + 2, RQ_STOP)
	       && req(o, i + 3, "POST", "bridges/mt1-br/addChannel")
	       && q(o, i + 3, "channel", SOFT_ID ",mt1-em");
}

/* ---- incoming ------------------------------------------------------- */

T(ring_originates)
{
	fresh();
	strcpy(C.second, "202");
	ed("RING 0700000001");
	CHECK(nrest(&O) == 1);
	CHECK(req(&O, 0, "POST", "channels"));
	CHECK(tag(&O, 0, RQ_ORIGINATE));
	CHECK(q(&O, 0, "endpoint", "Local/s@mobile-ring/n"));
	CHECK(q(&O, 0, "app", "mobiletrunk"));
	CHECK(q(&O, 0, "appArgs", "in"));
	CHECK(q(&O, 0, "formats", "slin"));
	CHECK(q(&O, 0, "callerId", "0700000001"));
	CHECK(q(&O, 0, "timeout", "45"));
	CHECK(q(&O, 0, "channelId", "mt1-in"));
	CHECK(q(&O, 0, "otherChannelId", "mt1-in2"));
	CHECK_STR(body(&O, 0), "{\"variables\":{\"__SECOND\":\"202\"}}");
	CHECK(has_timer(&O, TO_TIMER, TT_SAFETY, 43000));
	CHECK(count(&O, TO_EDGE) == 0);
}

T(ring_paused)
{
	fresh();
	C.enabled = false;
	ed("RING 0700000001");
	CHECK(nrest(&O) == 0);
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(!has_timer(&O, TO_TIMER, TT_SAFETY, 43000));
}

T(ring_withheld)
{
	fresh();
	ed("RING -");
	CHECK(req(&O, 0, "POST", "channels"));
	CHECK(!hasq(&O, 0, "callerId"));
	CHECK_STR(body(&O, 0), "{\"variables\":{\"__SECOND\":\"\"}}");
}

/* A SECOND that fails ext_valid never reaches the dialplan. */
T(ring_invalid_second_dropped)
{
	fresh();
	strcpy(C.second, "202,20,U(x)");
	ed("RING 0700000001");
	CHECK_STR(body(&O, 0), "{\"variables\":{\"__SECOND\":\"\"}}");
}

/* P8: a RING while trunkd holds a call is only logged. */
T(ring_while_in_call_ignored)
{
	incoming_bridged();
	ed("RING 0700000007");
	CHECK(nrest(&O) == 0 && count(&O, TO_EDGE) == 0);
	CHECK(syslog_has(&O, "ring ignored: line in use"));
	CHECK(syslog_has(&O, "*******007") && !syslog_has(&O, "0700000007"));
}

T(answer_house)
{
	fresh();
	ed("RING 0700000001");
	stasis_start("mt1-in", "Local/s@mobile-ring-00000001;1", "Up", "", 1, "in", NULL);
	CHECK(edge(&O, "ANSWER 100"));
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_SAFETY, 0));
	CHECK(nrest(&O) == 0);
}

T(answer_second)
{
	fresh();
	strcpy(C.second, "202");
	ed("RING 0700000001");
	stasis_start("mt1-in", "Local/s@mobile-ring-00000001;1", "Up", "202", 1, "in", NULL);
	CHECK(edge(&O, "ANSWER 202"));

	/* On a Local originate (;1), ;2's CONNECTEDLINE lands on ;1's caller.number. */
	{
		struct ari_event e;
		fresh();
		strcpy(C.second, "202");
		ed("RING 0700000001");
		memset(&e, 0, sizeof e);
		e.type = ARI_STASIS_START;
		strcpy(e.app, "mobiletrunk");
		strcpy(e.chan_id, "mt1-in");
		strcpy(e.chan_name, "Local/s@mobile-ring-00000001;1");
		strcpy(e.chan_state, "Up");
		strcpy(e.caller_num, "202");
		strcpy(e.connected_num, "0700000001");
		e.nargs = 1;
		strcpy(e.args[0], "in");
		ari(&e);
		CHECK(edge(&O, "ANSWER 202"));
	}

	/* R6 compares with the SECOND this call was given, never with "". */
	fresh();
	ed("RING 0700000001");
	stasis_start("mt1-in", "Local/s@mobile-ring-00000001;1", "Up", "", 1, "in", NULL);
	CHECK(edge(&O, "ANSWER 100"));

	fresh();
	ed("RING 0700000001");
	stasis_start("mt1-in", "Local/s@mobile-ring-00000001;1", "Up", "202", 1, "in", NULL);
	CHECK(edge(&O, "ANSWER 100"));
}

T(active_bridges)
{
	incoming_answered();
	ed("ACTIVE");
	CHECK(nrest(&O) == 3);
	CHECK(req(&O, 0, "POST", "channels/externalMedia") && tag(&O, 0, RQ_EXTMEDIA));
	CHECK(q(&O, 0, "channelId", "mt1-em"));
	CHECK(q(&O, 0, "app", "mobiletrunk"));
	CHECK(q(&O, 0, "external_host", "127.0.0.1:4580"));
	CHECK(q(&O, 0, "encapsulation", "audiosocket"));
	CHECK(q(&O, 0, "transport", "tcp"));
	CHECK(q(&O, 0, "format", "slin"));
	CHECK(q(&O, 0, "data", "00000000-0000-4000-8000-000000000001"));
	CHECK(req(&O, 1, "POST", "bridges") && tag(&O, 1, RQ_BRIDGE));
	CHECK(q(&O, 1, "bridgeId", "mt1-br") && q(&O, 1, "type", "mixing"));
	CHECK(req(&O, 2, "POST", "bridges/mt1-br/addChannel") && tag(&O, 2, RQ_ADD));
	CHECK(q(&O, 2, "channel", "mt1-in,mt1-em"));
	CHECK(count(&O, TO_EDGE) == 0);
}

T(far_end_hangs_up_in)
{
	incoming_bridged();
	ed("END 16");
	CHECK(nrest(&O) == 3);
	CHECK(req(&O, 0, "DELETE", "channels/mt1-in") && tag(&O, 0, RQ_DELETE));
	CHECK(req(&O, 1, "DELETE", "channels/mt1-em"));
	CHECK(req(&O, 2, "DELETE", "bridges/mt1-br"));
	CHECK(count(&O, TO_EDGE) == 0);
	/* The house side leaving afterwards is the old call: no HANGUP. */
	chan_event(ARI_STASIS_END, "mt1-in");
	CHECK(quiet(&O));
}

/* The caller gives up while the house rings (spec Incoming 4). */
T(caller_gives_up_ringing)
{
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	ed("END 16");
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt1-in"));
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_SAFETY, 0));
	chan_event(ARI_CHANNEL_DESTROYED, "mt1-in");
	CHECK(quiet(&O));
}

T(our_side_hangs_up_in)
{
	incoming_bridged();
	chan_event(ARI_STASIS_END, "mt1-in");
	CHECK(edge(&O, "HANGUP"));
	CHECK(nrest(&O) == 2);
	CHECK(req(&O, 0, "DELETE", "channels/mt1-em"));
	CHECK(req(&O, 1, "DELETE", "bridges/mt1-br"));
	chan_event(ARI_CHANNEL_DESTROYED, "mt1-in");
	CHECK(quiet(&O));
}

T(nobody_answers)
{
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	chan_event(ARI_CHANNEL_DESTROYED, "mt1-in");
	CHECK(edge(&O, "HANGUP"));
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_SAFETY, 0));
	CHECK(nrest(&O) == 0);
	timer(TT_SAFETY);   /* a late fire */
	CHECK(quiet(&O));
}

T(safety_timer)
{
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	timer(TT_SAFETY);
	CHECK(edge(&O, "HANGUP"));
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt1-in"));
	chan_event(ARI_CHANNEL_DESTROYED, "mt1-in");
	CHECK(quiet(&O));
}

T(noaudio_in)
{
	incoming_answered();
	ed("ERR noaudio");
	CHECK(nrest(&O) == 0 && count(&O, TO_EDGE) == 0);
	ed("END -");
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt1-in"));
}

T(dtmf_in)
{
	incoming_answered();
	dtmf("mt1-in", "5");
	CHECK(O.n == 0);
	ed("INDTMF 8");
	CHECK(O.n == 0);
	ed("ACTIVE");
	dtmf("mt1-in", "5");
	CHECK(O.n == 1 && edge(&O, "DTMF 5"));
	dtmf("mt1-em", "5");
	CHECK(O.n == 0);
	ed("INDTMF 8");
	CHECK(nrest(&O) == 1 && req(&O, 0, "POST", "channels/mt1-in/dtmf") && q(&O, 0, "dtmf", "8"));
	ed("INDTMF #");
	CHECK(nrest(&O) == 1 && req(&O, 0, "POST", "channels/mt1-in/dtmf") && q(&O, 0, "dtmf", "#"));
	fails(RQ_DTMF);
	CHECK(O.n == 0 && TR.st == TS_IN_BRIDGED);
}

/* Spec Incoming 7: a waiting call is refused. */
T(waiting_rejected)
{
	incoming_bridged();
	ed("WAITING 0700000007");
	CHECK(edge(&O, "REJECTWAIT"));
}

/* Incoming audio starts at ACTIVE, so a failure retries at once, then fails. */
T(audio_fail_in)
{
	incoming_bridged();
	fails(RQ_ADD);
	CHECK(nrest(&O) == 1 && req(&O, 0, "POST", "bridges/mt1-br/addChannel"));
	fails(RQ_ADD);
	CHECK(edge(&O, "HANGUP failed"));
	CHECK(req(&O, 0, "DELETE", "channels/mt1-in"));
	CHECK(req(&O, 1, "DELETE", "channels/mt1-em") && req(&O, 2, "DELETE", "bridges/mt1-br"));
	chan_event(ARI_STASIS_END, "mt1-in");
	CHECK(quiet(&O));
}

T(originate_failed)
{
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	fails(RQ_ORIGINATE);
	CHECK(edge(&O, "HANGUP failed"));
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_SAFETY, 0));
	CHECK(req(&O, 0, "DELETE", "channels/mt1-in"));
	ed("RING 0700000001");
	CHECK(q(&O, 0, "channelId", "mt2-in"));
}

/* ---- outgoing ------------------------------------------------------- */

T(dial_softphone)
{
	fresh();
	edge_up("idle", "fibre");
	dial_soft("0700000001");
	CHECK(nrest(&O) == 2);
	CHECK(req(&O, 0, "POST", "channels/" SOFT_ID "/answer") && tag(&O, 0, RQ_ANSWER));
	CHECK(req(&O, 1, "POST", "channels/" SOFT_ID "/play") && tag(&O, 1, RQ_PLAY));
	CHECK(q(&O, 1, "media", "tone:ring") && q(&O, 1, "playbackId", "mt1-rb"));
	CHECK(edge(&O, "DIAL 0700000001 202"));
}

T(dial_handset)
{
	fresh();
	edge_up("idle", "fibre");
	dial_hand("0700000001");
	CHECK(nrest(&O) == 1);
	CHECK(req(&O, 0, "POST", "channels/" HAND_ID "/play"));
	CHECK(q(&O, 0, "media", "tone:ring"));
	CHECK(edge(&O, "DIAL 0700000001 100"));
}

/* Extension from the channel name: cut at the last '-', validated. */
T(dial_extension_from_name)
{
	fresh();
	edge_up("idle", "fibre");
	stasis_start("x1", "PJSIP/my-phone-0000000a", "Ring", "", 2, "dial", "0700000001");
	CHECK(edge(&O, "DIAL 0700000001 my-phone"));

	fresh();
	edge_up("idle", "fibre");
	stasis_start("x1", "SIP/202-0000000a", "Ring", "", 2, "dial", "0700000001");
	CHECK(edge(&O, "DIAL 0700000001 -"));

	fresh();
	edge_up("idle", "fibre");
	stasis_start("x1", "PJSIP/a,b-0000000a", "Ring", "", 2, "dial", "0700000001");
	CHECK(edge(&O, "DIAL 0700000001 -"));
}

T(alerting_bridges)
{
	outgoing_dialling();
	ed("ALERTING");
	CHECK(nrest(&O) == 4);
	CHECK(out_bridge_up(&O, 0));
	CHECK(q(&O, 0, "data", "00000000-0000-4000-8000-000000000001"));
	CHECK(count(&O, TO_EDGE) == 0);
}

T(active_without_alerting)
{
	outgoing_dialling();
	ed("ACTIVE");
	CHECK(nrest(&O) == 4 && out_bridge_up(&O, 0));
	ed("ALERTING");
	CHECK(O.n == 0);
	ed("ACTIVE");
	CHECK(O.n == 0);
}

T(audio_retry_then_fail)
{
	outgoing_dialling();
	ed("ALERTING");
	fails(RQ_EXTMEDIA);
	CHECK(O.n == 0);
	ed("ACTIVE");
	CHECK(nrest(&O) == 4 && out_bridge_up(&O, 0));
	fails(RQ_EXTMEDIA);
	CHECK(edge(&O, "HANGUP failed"));
	CHECK(req(&O, 0, "DELETE", "channels/" SOFT_ID));
	/* every end deletes what bridge-up may have made */
	CHECK(req(&O, 1, "DELETE", "channels/mt1-em") && req(&O, 2, "DELETE", "bridges/mt1-br"));
	chan_event(ARI_STASIS_END, SOFT_ID);
	CHECK(quiet(&O));
}

/* The retry starts at the request that failed: the earlier ones succeeded. */
T(audio_retry_from_failed_step)
{
	outgoing_dialling();
	ed("ALERTING");
	fails(RQ_BRIDGE);
	CHECK(O.n == 0);
	ed("ACTIVE");
	CHECK(nrest(&O) == 3);
	CHECK(req(&O, 0, "POST", "bridges") && req(&O, 1, "DELETE", "playbacks/mt1-rb"));
	CHECK(req(&O, 2, "POST", "bridges/mt1-br/addChannel"));
}

/* Bridge-up first tried at ACTIVE has no later ACTIVE: retry at once. */
T(audio_fail_at_active_retries_at_once)
{
	outgoing_dialling();
	ed("ACTIVE");
	fails(RQ_EXTMEDIA);
	CHECK(nrest(&O) == 4 && out_bridge_up(&O, 0));
	fails(RQ_EXTMEDIA);
	CHECK(edge(&O, "HANGUP failed"));
}

/* After a failed attempt the ringback still plays: END gets a busy tone. */
T(end_after_failed_audio_busy_tone)
{
	outgoing_dialling();
	ed("ALERTING");
	fails(RQ_EXTMEDIA);
	ed("END 17");
	CHECK(req(&O, 0, "DELETE", "playbacks/mt1-rb"));
	CHECK(req(&O, 1, "POST", "channels/" SOFT_ID "/play") && q(&O, 1, "media", "tone:busy"));
	timer(TT_BUSY);
	CHECK(req(&O, 0, "DELETE", "channels/" SOFT_ID));
	CHECK(req(&O, 1, "DELETE", "channels/mt1-em") && req(&O, 2, "DELETE", "bridges/mt1-br"));
}

/* A failed answer makes the shell drop the rest of its list (ringback and
 * DIAL). The machine still sends HANGUP failed (P33): harmless to an idle
 * mobiled, and it ends the call if a DIAL got through after all. */
T(answer_failure_in_call)
{
	uint64_t s;

	outgoing_dialling();
	fails(RQ_ANSWER);
	CHECK(edge(&O, "HANGUP failed") && count(&O, TO_EDGE) == 1);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/" SOFT_ID));
	CHECK(syslog_has(&O, "answer failed"));
	dial_soft("0700000001");   /* the call ended: fresh ids */
	CHECK(q(&O, 1, "playbackId", "mt2-rb"));

	/* Edge down: the DELETE, never a TO_EDGE. No event sequence reaches
	 * this (edge loss ends a dialling call; a dial with the edge down is
	 * refused, R16), so the flag is set by hand to test the guard. */
	outgoing_dialling();
	TR.edge_up = false;
	fails(RQ_ANSWER);
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/" SOFT_ID));

	/* The caller hangs up while the answer is in flight: HANGUP queues
	 * behind the DIAL (FIFO); the answer's failure then finds no call. */
	outgoing_dialling();
	s = seq_of(&O, RQ_ANSWER);
	chan_event(ARI_STASIS_END, SOFT_ID);
	CHECK(edge(&O, "HANGUP") && nrest(&O) == 0);
	failed(RQ_ANSWER, s);
	CHECK(O.n == 0);
}

/* P33: call N's late answer failure (a 404 after its softphone hung up)
 * must not end call N+1. N+1's DIAL is a later list, so it would still go
 * out, and nothing would hang it up. */
T(stale_answer_failure_ignored)
{
	uint64_t n;

	outgoing_dialling();
	n = seq_of(&O, RQ_ANSWER);
	chan_event(ARI_STASIS_END, SOFT_ID);   /* call N ends, its answer in flight */
	CHECK(edge(&O, "HANGUP"));
	stasis_start(SOFT2_ID, SOFT2_NAME, "Ring", "", 2, "dial", "0700000002");   /* call N+1 */
	CHECK(edge(&O, "DIAL 0700000002 202"));
	CHECK(seq_of(&O, RQ_ANSWER) != n);
	failed(RQ_ANSWER, n);
	CHECK(O.n == 0);
	ed("ALERTING");                        /* N+1 carries on */
	CHECK(nrest(&O) == 4);
	CHECK(req(&O, 0, "POST", "channels/externalMedia") && q(&O, 0, "channelId", "mt2-em"));
	CHECK(req(&O, 2, "DELETE", "playbacks/mt2-rb"));
	CHECK(req(&O, 3, "POST", "bridges/mt2-br/addChannel") && q(&O, 3, "channel", SOFT2_ID ",mt2-em"));
}

/* P33: call N's late originate failure must not end ringing call N+1. */
T(stale_originate_failure_ignored)
{
	uint64_t n;

	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	n = seq_of(&O, RQ_ORIGINATE);
	ed("END 16");                          /* call N: the caller gives up */
	ed("RING 0700000002");                 /* call N+1 rings */
	CHECK(q(&O, 0, "channelId", "mt2-in"));
	CHECK(seq_of(&O, RQ_ORIGINATE) != n);
	failed(RQ_ORIGINATE, n);
	CHECK(O.n == 0);
	/* N+1 still rings: the house phone can answer it */
	stasis_start("mt2-in", "Local/s@mobile-ring-00000002;1", "Up", "", 1, "in", NULL);
	CHECK(edge(&O, "ANSWER 100"));
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_SAFETY, 0));
}

/* Outputs of call N's teardown carry N's seq, not N+1's: the seq goes up
 * only after the last of them, so a late failure of N's cleanup can never
 * reach N+1. */
T(teardown_carries_ending_seq)
{
	uint64_t n, r;

	/* house_gone: HANGUP and the media DELETEs */
	incoming_bridged();
	n = seq_of(&O, RQ_ADD);
	chan_event(ARI_STASIS_END, "mt1-in");
	CHECK(edge(&O, "HANGUP") && nrest(&O) == 2);
	all_seq(n);
	ed("RING 0700000002");
	CHECK(seq_of(&O, RQ_ORIGINATE) != n);

	/* abort_call: syslog, timer cancel, HANGUP failed, DELETE */
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	n = seq_of(&O, RQ_ORIGINATE);
	failed(RQ_ORIGINATE, n);
	CHECK(count(&O, TO_SYSLOG) == 1 && count(&O, TO_TIMER_CANCEL) == 1);
	CHECK(count(&O, TO_EDGE) == 1 && nrest(&O) == 1);
	all_seq(n);
	ed("RING 0700000002");
	CHECK(seq_of(&O, RQ_ORIGINATE) != n);

	/* abort_call from the busy timer */
	outgoing_dialling();
	ed("END 17");
	n = seq_of(&O, RQ_PLAY);
	timer(TT_BUSY);
	CHECK(nrest(&O) == 1);
	all_seq(n);
	dial_soft("0700000001");
	CHECK(seq_of(&O, RQ_ANSWER) != n);

	/* an immediate refusal ends its call in the same list */
	fresh();
	edge_up("idle", "fibre");
	dial_soft("0044123");                  /* rule: refused, no prompt */
	r = seq_of(&O, RQ_DELETE);
	CHECK(count(&O, TO_EDGE) == 1);
	all_seq(r);
	dial_soft("0700000001");
	CHECK(seq_of(&O, RQ_ANSWER) != r);
}

/* Failures of cleanup requests and of the ringback change nothing. */
T(harmless_failures)
{
	uint64_t s;
	outgoing_dialling();
	s = seq_of(&O, RQ_PLAY);   /* this call's seq: a STOP or DELETE of it carries it too */
	failed(RQ_PLAY, s);
	CHECK(quiet(&O));
	failed(RQ_DELETE, s);
	CHECK(O.n == 0);
	failed(RQ_STOP, s);
	CHECK(O.n == 0);
	ed("ALERTING");
	CHECK(nrest(&O) == 4);
}

T(far_busy_tone)
{
	outgoing_dialling();
	ed("END 17");
	/* ARI queues playbacks: the endless ringback must stop first. */
	CHECK(nrest(&O) == 2);
	CHECK(req(&O, 0, "DELETE", "playbacks/mt1-rb"));
	CHECK(req(&O, 1, "POST", "channels/" SOFT_ID "/play"));
	CHECK(q(&O, 1, "media", "tone:busy") && q(&O, 1, "playbackId", "mt1-bt"));
	CHECK(has_timer(&O, TO_TIMER, TT_BUSY, 3000));
	CHECK(count(&O, TO_EDGE) == 0);
	timer(TT_BUSY);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/" SOFT_ID));
	chan_event(ARI_STASIS_END, SOFT_ID);
	CHECK(quiet(&O));
}

/* The caller hangs up during the busy tone: no HANGUP (mobiled's call is over). */
T(hangup_during_busy_tone)
{
	outgoing_dialling();
	ed("END 17");
	chan_event(ARI_STASIS_END, SOFT_ID);
	CHECK(count(&O, TO_EDGE) == 0 && nrest(&O) == 0);
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_BUSY, 0));
	timer(TT_BUSY);
	CHECK(quiet(&O));
	dial_soft("0700000001");
	CHECK(q(&O, 1, "playbackId", "mt2-rb"));
}

T(far_end_after_audio)
{
	outgoing_dialling();
	ed("ALERTING");
	ed("ACTIVE");
	ed("END 16");
	CHECK(nrest(&O) == 3);
	CHECK(req(&O, 0, "DELETE", "channels/" SOFT_ID));
	CHECK(req(&O, 1, "DELETE", "channels/mt1-em"));
	CHECK(req(&O, 2, "DELETE", "bridges/mt1-br"));
	CHECK(!has_timer(&O, TO_TIMER, TT_BUSY, 3000));
}

T(our_side_hangs_up_out)
{
	outgoing_dialling();
	ed("ALERTING");
	chan_event(ARI_STASIS_END, SOFT_ID);
	CHECK(edge(&O, "HANGUP"));
	CHECK(nrest(&O) == 2);
	CHECK(req(&O, 0, "DELETE", "channels/mt1-em"));
	CHECK(req(&O, 1, "DELETE", "bridges/mt1-br"));

	/* before bridge-up: HANGUP only */
	outgoing_dialling();
	chan_event(ARI_CHANNEL_DESTROYED, SOFT_ID);
	CHECK(edge(&O, "HANGUP") && nrest(&O) == 0);
}

T(dtmf_out)
{
	outgoing_dialling();
	ed("ALERTING");
	dtmf(SOFT_ID, "#");
	CHECK(O.n == 0);   /* not active yet */
	ed("ACTIVE");
	dtmf(SOFT_ID, "#");
	CHECK(O.n == 1 && edge(&O, "DTMF #"));
}

enum why { W_RULE, W_OUTAGE, W_PAUSED, W_BUSY };

static void refusal_setup(enum why w, bool hand)
{
	fresh();
	if (w == W_PAUSED) C.enabled = false;
	edge_up(w == W_BUSY ? "busy" : "idle", w == W_OUTAGE ? "lte" : "fibre");
	const char *digits = w == W_RULE ? "0044123" : "0700000001";
	if (hand) dial_hand(digits); else dial_soft(digits);
}

T(refusals)
{
	static const struct {
		enum why w; bool hand; const char *edge; const char *media; const char *reason;
	} tc[] = {
		{ W_RULE,   true,  "REFUSED 0044123 100 rule",      "sound:im-sorry,sound:cannot-complete-as-dialed", NULL },
		{ W_OUTAGE, true,  "REFUSED 0700000001 100 outage", "sound:im-sorry,sound:all-circuits-busy-now", NULL },
		{ W_PAUSED, true,  "REFUSED 0700000001 100 paused", "sound:im-sorry,sound:all-circuits-busy-now", NULL },
		{ W_BUSY,   true,  "REFUSED 0700000001 100 busy",   NULL, NULL },
		{ W_RULE,   false, "REFUSED 0044123 202 rule",      NULL, "congestion" },
		{ W_OUTAGE, false, "REFUSED 0700000001 202 outage", NULL, "congestion" },
		{ W_PAUSED, false, "REFUSED 0700000001 202 paused", NULL, "congestion" },
		{ W_BUSY,   false, "REFUSED 0700000001 202 busy",   NULL, "busy" },
	};
	for (size_t i = 0; i < sizeof tc / sizeof tc[0]; i++) {
		const char *id = tc[i].hand ? HAND_ID : SOFT_ID;
		char uri[96];
		fprintf(stderr, "  case %zu: %s\n", i, tc[i].edge);
		refusal_setup(tc[i].w, tc[i].hand);
		CHECK(edge(&O, tc[i].edge));
		CHECK(count(&O, TO_EDGE) == 1);   /* no DIAL */
		CHECK(nrest(&O) == 1);            /* never answered */
		if (tc[i].media) {
			snprintf(uri, sizeof uri, "channels/%s/play", id);
			CHECK(req(&O, 0, "POST", uri) && tag(&O, 0, RQ_PLAY));
			CHECK(q(&O, 0, "media", tc[i].media));
			CHECK(q(&O, 0, "playbackId", "mt1-pb"));
			pb_done("mt1-pb");
			snprintf(uri, sizeof uri, "channels/%s", id);
			CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", uri));
			CHECK(count(&O, TO_EDGE) == 0);
		} else {
			snprintf(uri, sizeof uri, "channels/%s", id);
			CHECK(req(&O, 0, "DELETE", uri));
			if (tc[i].reason) CHECK(q(&O, 0, "reason", tc[i].reason));
			else CHECK(!hasq(&O, 0, "reason"));
		}
		/* the next call gets fresh ids */
		C.enabled = true;
		ed("STATE idle");
		ed("WAN fibre");
		dial_soft("0700000001");
		CHECK(q(&O, 1, "playbackId", "mt2-rb"));
	}
}

/* P4/P23: a dialled string outside ^[0-9+]{1,20}$ is a rule refusal logged as "-". */
T(refusal_invalid_digits)
{
	static const char *bad[] = { "12ab", "012345678901234567890", "07000*0001" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		fresh();
		edge_up("idle", "fibre");
		dial_soft(bad[i]);
		CHECK(edge(&O, "REFUSED - 202 rule"));
		CHECK(count(&O, TO_EDGE) == 1);
		CHECK(q(&O, 0, "reason", "congestion"));
	}
	fresh();
	edge_up("idle", "fibre");
	dial_soft("+447700900123");
	CHECK(edge(&O, "REFUSED +447700900123 202 rule"));
}

/* The handset hangs up during a refusal prompt: no HANGUP, the call ends. */
T(refusal_prompt_cut_short)
{
	refusal_setup(W_RULE, true);
	chan_event(ARI_STASIS_END, HAND_ID);
	CHECK(O.n == 0);
	pb_done("mt1-pb");
	CHECK(O.n == 0);
}

/* The prompt play fails: hang up rather than wait for a PlaybackFinished. */
T(refusal_prompt_failed)
{
	refusal_setup(W_OUTAGE, true);
	fails(RQ_PLAY);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/" HAND_ID));
}

T(emergency_exempt)
{
	fresh();
	edge_up("idle", "lte");
	dial_hand("119");
	CHECK(edge(&O, "DIAL 119 100"));

	fresh();
	C.enabled = false;
	edge_up("idle", "fibre");
	dial_hand("119");
	CHECK(edge(&O, "DIAL 119 100"));
}

T(noaudio_out)
{
	outgoing_dialling();
	ed("ERR noaudio");
	CHECK(nrest(&O) == 2);
	CHECK(req(&O, 0, "DELETE", "playbacks/mt1-rb"));
	CHECK(req(&O, 1, "POST", "channels/" SOFT_ID "/play"));
	CHECK(q(&O, 1, "media", "sound:im-sorry,sound:all-circuits-busy-now"));
	CHECK(q(&O, 1, "playbackId", "mt1-pb"));
	CHECK(count(&O, TO_EDGE) == 0);
	ed("END -");
	CHECK(nrest(&O) == 0 && !has_timer(&O, TO_TIMER, TT_BUSY, 3000));
	pb_done("mt1-pb");
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/" SOFT_ID));
}

/* A dial while trunkd holds a call is refused busy at once and leaves the
 * held call (and its ids) alone. */
T(dial_while_call_held)
{
	incoming_bridged();
	ed("STATE busy");
	dial_hand("0700000001");
	CHECK(edge(&O, "REFUSED 0700000001 100 busy"));
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/" HAND_ID));
	ed("END 16");
	CHECK(req(&O, 0, "DELETE", "channels/mt1-in") && req(&O, 1, "DELETE", "channels/mt1-em"));
}

/* Ruling (d): END / ALERTING / ACTIVE / ERR with no call. */
T(edge_events_without_call)
{
	fresh();
	edge_up("idle", "fibre");
	ed("END 16");    CHECK(quiet(&O));
	ed("ALERTING");  CHECK(quiet(&O));
	ed("ACTIVE");    CHECK(quiet(&O));
	ed("ERR noaudio"); CHECK(quiet(&O));
}

/* ---- review focus --------------------------------------------------- */

T(new_ws_connection_mid_call)
{
	incoming_bridged();
	ws_connected();
	CHECK(edge(&O, "HANGUP"));
	ws_connected();
	CHECK(O.n == 0);
	ed("RING 0700000001");
	CHECK(q(&O, 0, "channelId", "mt2-in") && q(&O, 0, "otherChannelId", "mt2-in2"));
}

T(edge_lost_mid_call)
{
	outgoing_dialling();
	ed("ALERTING");
	edge_lost();
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(nrest(&O) == 3);
	CHECK(req(&O, 0, "DELETE", "channels/" SOFT_ID));
	CHECK(req(&O, 1, "DELETE", "channels/mt1-em"));
	CHECK(req(&O, 2, "DELETE", "bridges/mt1-br"));

	/* R16 */
	dial_hand("0700000001");
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(req(&O, 0, "POST", "channels/" HAND_ID "/play"));
	CHECK(q(&O, 0, "media", "sound:im-sorry,sound:all-circuits-busy-now"));
	CHECK(syslog_has(&O, "mobile line unreachable"));
	CHECK(syslog_has(&O, "*******001") && !syslog_has(&O, "0700000001"));
	pb_done("mt2-pb");
	CHECK(req(&O, 0, "DELETE", "channels/" HAND_ID));

	dial_soft("0700000001");
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/" SOFT_ID));
	CHECK(q(&O, 0, "reason", "congestion"));
	CHECK(syslog_has(&O, "mobile line unreachable"));

	/* back up with the next HELLO */
	edge_up("idle", "fibre");
	dial_soft("0700000001");
	CHECK(edge(&O, "DIAL 0700000001 202"));
}

/* Before the first HELLO the edge counts as down (P13). */
T(dial_before_hello)
{
	fresh();
	dial_soft("0700000001");
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(q(&O, 0, "reason", "congestion"));
	CHECK(syslog_has(&O, "mobile line unreachable"));
}

T(edge_lost_ringing)
{
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	edge_lost();
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_SAFETY, 0));
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt1-in"));
	/* line state resets to busy: HELLO alone does not make it idle */
	ed("HELLO 1");
	dial_soft("0700000001");
	CHECK(edge(&O, "REFUSED 0700000001 202 busy"));
}

T(foreign_events_ignored)
{
	incoming_bridged();
	chan_event(ARI_STASIS_END, "other-id");        CHECK(O.n == 0);
	chan_event(ARI_CHANNEL_DESTROYED, "other-id"); CHECK(O.n == 0);
	dtmf("other-id", "1");                         CHECK(O.n == 0);
	pb_done("other-id");                           CHECK(O.n == 0);
	stasis_start("other-id", "PJSIP/203-00000009", "Up", "", 1, "bogus", NULL);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/other-id"));
	stasis_start("other-id", "PJSIP/203-00000009", "Up", "", 0, NULL, NULL);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/other-id"));
	/* "in" on a channel that is not ours is unrecognised too */
	stasis_start("other-id", "PJSIP/203-00000009", "Up", "", 1, "in", NULL);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/other-id"));
	/* the held call is untouched */
	ed("END 16");
	CHECK(req(&O, 0, "DELETE", "channels/mt1-in"));
}

T(own_media_stasis_start_ignored)
{
	incoming_bridged();
	stasis_start("mt1-em", "UnicastRTP/127.0.0.1:4580-0x1", "Up", "", 0, NULL, NULL);
	CHECK(O.n == 0);
	stasis_start("mt1-in2", "Local/s@mobile-ring-00000001;2", "Up", "", 1, "in", NULL);
	CHECK(O.n == 0);
}

/* I3/P44: an own id from another call (an earlier trunkd's, still ringing
 * a phone or sitting in a dead bridge) is stale: DELETE, logged. */
T(stale_own_stasis_start_deleted)
{
	incoming_bridged();
	stasis_start("mt0-in", "Local/s@mobile-ring-00000000;1", "Up", "", 1, "in", NULL);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt0-in"));
	CHECK(syslog_has(&O, "stale"));
	stasis_start("mt0-em", "UnicastRTP/127.0.0.1:4580-0x1", "Up", "", 0, NULL, NULL);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt0-em"));
	stasis_start("mt7-in", "Local/s@mobile-ring-00000007;1", "Up", "", 1, "in", NULL);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt7-in"));
	/* the held call is untouched */
	CHECK(TR.st == TS_IN_BRIDGED);
	ed("END 16");
	CHECK(req(&O, 0, "DELETE", "channels/mt1-in"));
	/* with no call held: the ended call's id is stale too */
	stasis_start("mt1-in", "Local/s@mobile-ring-00000001;1", "Up", "", 1, "in", NULL);
	CHECK(nrest(&O) == 1 && req(&O, 0, "DELETE", "channels/mt1-in"));
	CHECK(count(&O, TO_EDGE) == 0);
}

/* M2: call 1's safety timer, its cancel stuck behind a request in the
 * shell, fires while call 2 rings: it carries call 1's seq, so it is
 * ignored instead of ending call 2 as missed. */
T(stale_safety_timer_ignored)
{
	uint64_t s1;
	fresh();
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	s1 = TR.seq;
	chan_event(ARI_CHANNEL_DESTROYED, "mt1-in");
	CHECK(edge(&O, "HANGUP"));
	ed("RING 0700000002");
	CHECK(q(&O, 0, "channelId", "mt2-in"));
	timer_seq(TT_SAFETY, s1);
	CHECK(O.n == 0);
	CHECK(TR.st == TS_IN_RINGING);
	timer(TT_SAFETY);   /* call 2's own safety still works */
	CHECK(edge(&O, "HANGUP") && req(&O, 0, "DELETE", "channels/mt2-in"));
}

/* M8 (refines P8): a RING during a refusal prompt or the busy tone, with
 * mobiled idle (no call reached it, or END came): that SIM call is real.
 * The refusing/ending call ends (no HANGUP: mobiled has nothing), then the
 * RING rings the house with the next seq. */
T(ring_during_refusal_taken)
{
	refusal_setup(W_RULE, true);   /* handset hears the rule prompt */
	CHECK(TR.st == TS_REFUSING);
	ed("RING 0700000002");
	CHECK(count(&O, TO_EDGE) == 0);   /* no HANGUP */
	CHECK(nrest(&O) == 2 && req(&O, 0, "DELETE", "channels/" HAND_ID) && O.v[0].seq == 1);
	CHECK(req(&O, 1, "POST", "channels") && q(&O, 1, "channelId", "mt2-in"));
	CHECK(seq_of(&O, RQ_ORIGINATE) == 2);
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_SAFETY, 0) == 0 && has_timer(&O, TO_TIMER, TT_SAFETY, 43000));
	CHECK(TR.st == TS_IN_RINGING);
	pb_done("mt1-pb");                /* the old prompt's end changes nothing */
	CHECK(O.n == 0);

	outgoing_dialling();              /* busy tone after END: mobiled idle */
	ed("END 17");
	ed("RING 0700000002");
	CHECK(count(&O, TO_EDGE) == 0);
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_BUSY, 0));
	CHECK(req(&O, 0, "DELETE", "channels/" SOFT_ID));
	CHECK(q(&O, nrest(&O) - 1, "channelId", "mt2-in"));
	timer_seq(TT_BUSY, 1);            /* the old busy timer, if it still fires */
	CHECK(O.n == 0 && TR.st == TS_IN_RINGING);

	outgoing_dialling();              /* ERR noaudio, no END yet: mobiled still has it (P8) */
	ed("ERR noaudio");
	ed("RING 0700000002");
	CHECK(nrest(&O) == 0 && syslog_has(&O, "ring ignored: line in use"));
}

T(direct_dial_extension)
{
	fresh();
	strcpy(C.direct_allow[0], "0700000001");
	C.ndirect_allow = 1;
	ed("RING 700000001");
	CHECK(TR.st == TS_IN_DIRECT);
	CHECK(edge(&O, "ANSWER direct"));
	CHECK(nrest(&O) == 0);

	ed("ACTIVE");
	CHECK(nrest(&O) == 1);
	CHECK(req(&O, 0, "POST", "channels/externalMedia"));
	CHECK(has_timer(&O, TO_TIMER, TT_DIRECT, TRUNK_DIRECT_MS));

	/* Duplicate ACTIVE is ignored */
	ed("ACTIVE");
	CHECK(O.n == 0);

	/* Voice prompt plays only once StasisStart arrives on mt1-em */
	stasis_start("mt1-em", "AudioSocket/127.0.0.1:4580-00000001", "Up", "", 0, NULL, NULL);
	CHECK(nrest(&O) == 2);
	CHECK(req(&O, 0, "POST", "channels/mt1-em/play") && q(&O, 0, "media", "sound:extension") && q(&O, 0, "playbackId", "mt1-dp"));
	CHECK(req(&O, 1, "POST", "channels/mt1-em/play") && q(&O, 1, "media", "sound:beep") && q(&O, 1, "playbackId", "mt1-dpb"));
	CHECK(has_timer(&O, TO_TIMER, TT_DIRECT, TRUNK_DIRECT_MS));

	ed("INDTMF 2");
	CHECK(req(&O, 0, "DELETE", "playbacks/mt1-dp"));
	CHECK(req(&O, 1, "DELETE", "playbacks/mt1-dpb"));
	CHECK(has_timer(&O, TO_TIMER, TT_DIRECT, TRUNK_DIRECT_DIGIT_MS));
	ed("INDTMF 0");
	CHECK(has_timer(&O, TO_TIMER, TT_DIRECT, TRUNK_DIRECT_DIGIT_MS));
	ed("INDTMF 4");
	CHECK(TR.st == TS_IN_RINGING);
	CHECK(has_timer(&O, TO_TIMER_CANCEL, TT_DIRECT, 0));
	CHECK(req(&O, 0, "POST", "channels/mt1-em/play") && q(&O, 0, "media", "sound:pls-hold-while-try") && q(&O, 0, "playbackId", "mt1-try"));
	CHECK(req(&O, 1, "POST", "channels/mt1-em/play") && q(&O, 1, "media", "tone:ring") && q(&O, 1, "playbackId", "mt1-rb"));
	CHECK(req(&O, 2, "POST", "channels") && q(&O, 2, "endpoint", "Local/204@mobile-direct/n"));

	stasis_start("mt1-in", "Local/204@mobile-direct-00000001;1", "Up", "", 1, "in", NULL);
	CHECK(TR.st == TS_IN_BRIDGED);
	CHECK(count(&O, TO_EDGE) == 0);   /* already answered */
	CHECK(req(&O, 0, "DELETE", "playbacks/mt1-try"));
	CHECK(req(&O, 1, "DELETE", "playbacks/mt1-rb"));
	CHECK(req(&O, 2, "POST", "bridges") && q(&O, 2, "bridgeId", "mt1-br"));
	CHECK(req(&O, 3, "POST", "bridges/mt1-br/addChannel") && q(&O, 3, "channel", "mt1-in,mt1-em"));

	/* 8XX routes to isolated [house-local] (e.g. 811, 812) */
	fresh();
	strcpy(C.direct_allow[0], "0700000001");
	C.ndirect_allow = 1;
	ed("RING 700000001");
	ed("ACTIVE");
	stasis_start("mt1-em", "AudioSocket/127.0.0.1:4580-00000001", "Up", "", 0, NULL, NULL);
	ed("INDTMF 8"); ed("INDTMF 1"); ed("INDTMF 1");
	CHECK(TR.st == TS_IN_RINGING);
	CHECK(req(&O, 2, "POST", "channels") && q(&O, 2, "endpoint", "Local/811@house-local/n"));

	/* 100 routes to Local/ring@slic-in/n; '#' falls back immediately */
	fresh();
	strcpy(C.direct_allow[0], "0700000001");
	C.ndirect_allow = 1;
	ed("RING 700000001");
	ed("ACTIVE");
	stasis_start("mt1-em", "AudioSocket/127.0.0.1:4580-00000001", "Up", "", 0, NULL, NULL);
	ed("INDTMF 1"); ed("INDTMF 0"); ed("INDTMF 0");
	CHECK(TR.st == TS_IN_RINGING);
	CHECK(req(&O, 2, "POST", "channels") && q(&O, 2, "endpoint", "Local/ring@slic-in/n"));

	/* Dying -em channel during TS_IN_DIRECT aborts cleanly */
	fresh();
	edge_up("idle", "fibre");
	strcpy(C.direct_allow[0], "0700000001");
	C.ndirect_allow = 1;
	ed("RING 700000001");
	ed("ACTIVE");
	stasis_start("mt1-em", "AudioSocket/127.0.0.1:4580-00000001", "Up", "", 0, NULL, NULL);
	chan_event(ARI_CHANNEL_DESTROYED, "mt1-em");
	CHECK(TR.st == TS_NONE);
	CHECK(edge(&O, "HANGUP failed"));
}

T(direct_dial_toll_fraud_blocked)
{
	fresh();
	strcpy(C.direct_allow[0], "0700000001");
	C.ndirect_allow = 1;
	ed("RING 0700000001");
	ed("ACTIVE");
	stasis_start("mt1-em", "AudioSocket/127.0.0.1:4580-00000001", "Up", "", 0, NULL, NULL);
	ed("INDTMF 1"); ed("INDTMF 1"); ed("INDTMF 9");
	CHECK(TR.st == TS_IN_RINGING);
	/* 119 is NOT 100, 2XX, or 8XX: must fall back to normal house ring, never dial out */
	CHECK(req(&O, 2, "POST", "channels") && q(&O, 2, "endpoint", "Local/s@mobile-ring/n"));
}

T(direct_dial_timeout_fallback)
{
	fresh();
	strcpy(C.direct_allow[0], "0700000001");
	C.ndirect_allow = 1;
	ed("RING 0700000001");
	ed("ACTIVE");
	stasis_start("mt1-em", "AudioSocket/127.0.0.1:4580-00000001", "Up", "", 0, NULL, NULL);
	timer(TT_DIRECT);
	CHECK(TR.st == TS_IN_RINGING);
	CHECK(req(&O, 0, "DELETE", "playbacks/mt1-dp"));
	CHECK(req(&O, 1, "DELETE", "playbacks/mt1-dpb"));
	CHECK(req(&O, 2, "POST", "channels/mt1-em/play") && q(&O, 2, "media", "sound:pls-hold-while-try"));
	CHECK(req(&O, 3, "POST", "channels/mt1-em/play") && q(&O, 3, "media", "tone:ring"));
	CHECK(req(&O, 4, "POST", "channels") && q(&O, 4, "endpoint", "Local/s@mobile-ring/n"));
}

/* ---- keys pressed while an 8XX extension connects ------------------- */

/* An allow-listed caller has dialled ext, which now rings. No fresh(): the
 * ids follow the call's seq, so it also starts a second call. */
static void ring_direct(const char *ext)
{
	char em[40], line[16];

	strcpy(C.direct_allow[0], "0700000001");
	C.ndirect_allow = 1;
	edge_up("idle", "fibre");
	ed("RING 0700000001");
	ed("ACTIVE");
	snprintf(em, sizeof em, "mt%llu-em", (unsigned long long)TR.seq);
	stasis_start(em, "AudioSocket/127.0.0.1:4580-00000001", "Up", "", 0, NULL, NULL);
	for (; *ext; ext++) {
		snprintf(line, sizeof line, "INDTMF %c", *ext);
		ed(line);
	}
	CHECK(TR.st == TS_IN_RINGING);
}

/* Press keys while it rings: nothing goes out yet. */
static void press(const char *keys)
{
	char line[16];
	for (; *keys; keys++) {
		snprintf(line, sizeof line, "INDTMF %c", *keys);
		ed(line);
		CHECK(O.n == 0);
	}
}

static void ext_answers(void)
{
	char in[40];
	snprintf(in, sizeof in, "mt%llu-in", (unsigned long long)TR.seq);
	stasis_start(in, "Local/880@house-local-00000001;1", "Up", "", 1, "in", NULL);
	CHECK(TR.st == TS_IN_BRIDGED);
}

/* The keys of the RQ_DTMF requests, in order; all must follow RQ_ADD. */
static const char *keys_sent(void)
{
	static char buf[TRUNK_OUTS_MAX + 1];
	int n = 0, added = 0;

	for (int i = 0; i < O.n; i++) {
		const struct tout *v = &O.v[i];
		if (v->kind == TO_REST && v->tag == RQ_ADD) added = 1;
		if (v->kind != TO_REST || v->tag != RQ_DTMF) continue;
		CHECK(added);
		CHECK(!strcmp(v->method, "POST") && strstr(v->uri, "-in/dtmf"));
		CHECK(v->nq == 2 && !strcmp(v->q[0].name, "dtmf") && strlen(v->q[0].value) == 1);
		buf[n++] = v->q[0].value[0];
	}
	buf[n] = 0;
	return buf;
}

/* Every byte: the kept keys are PIN digits. */
static int wiped(void)
{
	for (size_t i = 0; i < sizeof TR.early; i++)
		if (TR.early[i]) return 0;
	return 1;
}

T(early_keys_sent_after_answer)
{
	fresh();
	ring_direct("880");
	press("112233#");
	ext_answers();
	CHECK(!strcmp(keys_sent(), "112233#"));
	CHECK(wiped());
	ed("INDTMF 4");            /* a later key goes behind them */
	CHECK(!strcmp(rest(&O, 0)->uri, "channels/mt1-in/dtmf") && q(&O, 0, "dtmf", "4"));
	CHECK(wiped());

	fresh();                   /* any 8XX, and '*' is a key */
	ring_direct("811");
	press("*5");
	ext_answers();
	CHECK(!strcmp(keys_sent(), "*5"));

	fresh();                   /* not a key: ignored (edge_parse lets none through) */
	ring_direct("880");
	static const char *const not_keys[] = { "A", "", "12" };
	for (int i = 0; i < 3; i++) {
		struct edge_msg m = { .kind = E_INDTMF };
		strcpy(m.a, not_keys[i]);
		trunk_on_edge(&TR, &m, &C, &O);
		CHECK(O.n == 0);
	}
	press("1");
	ext_answers();
	CHECK(!strcmp(keys_sent(), "1"));
}

T(early_keys_not_for_phones)
{
	/* "8#", "88#" and "119" start like 8XX or are no extension: the house rings */
	static const char *const ext[] = { "100", "204", "119", "8#", "88#" };

	for (size_t i = 0; i < sizeof ext / sizeof *ext; i++) {
		fresh();
		ring_direct(ext[i]);
		press("12#");
		CHECK(wiped());
		ext_answers();
		CHECK(!strcmp(keys_sent(), ""));
	}

	fresh();                   /* the normal ring */
	edge_up("idle", "fibre");
	ed("RING 0700000002");
	press("12#");
	CHECK(wiped());
}

T(early_keys_limit)
{
	fresh();
	ring_direct("880");
	press("123456789012");
	ext_answers();
	CHECK(!strcmp(keys_sent(), "123456789"));
	/* the other outputs of the answer: safety cancel, two stops, bridge, add */
	CHECK(O.n == 14 && nrest(&O) == 13);
	CHECK(!syslog_has(&O, "output list full"));
	CHECK(wiped());
}

T(early_hash_dropped)
{
	fresh();
	ring_direct("880");
	press("#12345678#");       /* '#' ends the dialling, the last one the PIN */
	ext_answers();
	CHECK(!strcmp(keys_sent(), "12345678#"));

	fresh();                   /* only the very first key */
	ring_direct("880");
	press("##1");
	ext_answers();
	CHECK(!strcmp(keys_sent(), "#1"));
}

T(early_keys_forgotten)
{
	static const char *const how[] = { "END", "originate", "destroyed", "stasis end", "em gone",
					   "safety", "ws", "edge" };

	for (int i = 0; i < 8; i++) {
		fresh();
		ring_direct("880");
		press("135790");
		CHECK(!wiped());
		switch (i) {
		case 0: ed("END 16"); break;
		case 1: failed(RQ_ORIGINATE, TR.seq); break;
		case 2: chan_event(ARI_CHANNEL_DESTROYED, "mt1-in"); break;
		case 3: chan_event(ARI_STASIS_END, "mt1-in"); break;
		case 4: chan_event(ARI_CHANNEL_DESTROYED, "mt1-em"); break;
		case 5: timer(TT_SAFETY); break;
		case 6: ws_connected(); break;
		case 7: edge_lost(); break;
		}
		if (TR.st != TS_NONE || !wiped()) fprintf(stderr, "  after %s\n", how[i]);
		CHECK(TR.st == TS_NONE && wiped());

		ring_direct("880");    /* the next call starts empty, '#' rule included */
		press("#7");
		ext_answers();
		CHECK(!strcmp(keys_sent(), "7"));
	}
}

int main(void)
{
	RUN(ring_originates);
	RUN(ring_paused);
	RUN(ring_withheld);
	RUN(ring_invalid_second_dropped);
	RUN(ring_while_in_call_ignored);
	RUN(answer_house);
	RUN(answer_second);
	RUN(active_bridges);
	RUN(far_end_hangs_up_in);
	RUN(caller_gives_up_ringing);
	RUN(our_side_hangs_up_in);
	RUN(nobody_answers);
	RUN(safety_timer);
	RUN(noaudio_in);
	RUN(dtmf_in);
	RUN(waiting_rejected);
	RUN(audio_fail_in);
	RUN(originate_failed);
	RUN(dial_softphone);
	RUN(dial_handset);
	RUN(dial_extension_from_name);
	RUN(alerting_bridges);
	RUN(active_without_alerting);
	RUN(audio_retry_then_fail);
	RUN(audio_retry_from_failed_step);
	RUN(audio_fail_at_active_retries_at_once);
	RUN(end_after_failed_audio_busy_tone);
	RUN(answer_failure_in_call);
	RUN(stale_answer_failure_ignored);
	RUN(stale_own_stasis_start_deleted);
	RUN(stale_safety_timer_ignored);
	RUN(ring_during_refusal_taken);
	RUN(stale_originate_failure_ignored);
	RUN(teardown_carries_ending_seq);
	RUN(harmless_failures);
	RUN(far_busy_tone);
	RUN(hangup_during_busy_tone);
	RUN(far_end_after_audio);
	RUN(our_side_hangs_up_out);
	RUN(dtmf_out);
	RUN(refusals);
	RUN(refusal_invalid_digits);
	RUN(refusal_prompt_cut_short);
	RUN(refusal_prompt_failed);
	RUN(emergency_exempt);
	RUN(noaudio_out);
	RUN(dial_while_call_held);
	RUN(edge_events_without_call);
	RUN(new_ws_connection_mid_call);
	RUN(edge_lost_mid_call);
	RUN(dial_before_hello);
	RUN(edge_lost_ringing);
	RUN(foreign_events_ignored);
	RUN(own_media_stasis_start_ignored);
	RUN(direct_dial_extension);
	RUN(direct_dial_toll_fraud_blocked);
	RUN(direct_dial_timeout_fallback);
	RUN(early_keys_sent_after_answer);
	RUN(early_keys_not_for_phones);
	RUN(early_keys_limit);
	RUN(early_hash_dropped);
	RUN(early_keys_forgotten);
	return t_exit();
}
