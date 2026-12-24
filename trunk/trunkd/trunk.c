/* trunkd call state machine. See trunk.h for the output contract and the
 * state list.
 *
 * One call at a time. A call ends (state NONE, seq + 1) the moment trunkd
 * acts on its end, so late events for its ids (a StasisEnd after our own
 * DELETE, a timer that was already due) find no call and do nothing. */
#include "trunk.h"
#include "mask.h"
#include <stdio.h>
#include <string.h>

#define APP         "mobiletrunk"
#define MEDIA_AT    "127.0.0.1:4580"
/* One media value, comma-separated: ARI keeps only the last of repeated
 * "media" query entries (res_ari_channels.c, ast_ari_channels_play_cb). */
#define PROMPT_BUSY       "sound:im-sorry,sound:all-circuits-busy-now"
#define PROMPT_RULE       "sound:im-sorry,sound:cannot-complete-as-dialed"
#define PROMPT_DIRECT_1   "sound:extension"
#define PROMPT_DIRECT_2   "sound:beep"
#define PROMPT_DIRECT_TRY "sound:pls-hold-while-try"
#define FALLTHROUGH __attribute__((fallthrough))

/* ---- outputs ---------------------------------------------------------- */

/* Next free slot, or NULL. The last slot is kept for one TO_SYSLOG saying
 * that outputs were dropped, so the list never overflows silently. Every
 * output is stamped with the seq of the call it belongs to (P33): the shell
 * hands it back on failure, and a failure of an ended call is ignored. */
static struct tout *push(const struct trunk *t, struct touts *o, enum tout_kind kind)
{
	struct tout *v;
	if (o->n >= TRUNK_OUTS_MAX) return NULL;
	v = &o->v[o->n++];
	memset(v, 0, sizeof *v);
	v->seq = t->seq;
	if (o->n == TRUNK_OUTS_MAX) {
		v->kind = TO_SYSLOG;
		snprintf(v->text, sizeof v->text, "trunk: output list full, outputs dropped");
		return NULL;
	}
	v->kind = kind;
	return v;
}

static void put_syslog(const struct trunk *t, struct touts *o, const char *text)
{
	struct tout *v = push(t, o, TO_SYSLOG);
	if (v) snprintf(v->text, sizeof v->text, "%s", text);
}

static void put_timer(const struct trunk *t, struct touts *o, int timer, int ms)
{
	struct tout *v = push(t, o, TO_TIMER);
	if (!v) return;
	v->timer = timer;
	v->ms = ms;
}

static void put_cancel(const struct trunk *t, struct touts *o, int timer)
{
	struct tout *v = push(t, o, TO_TIMER_CANCEL);
	if (v) v->timer = timer;
}

/* One edge line. NULL or "" arguments are left out. */
static void put_edge(const struct trunk *t, struct touts *o, enum edge_kind kind, const char *a, const char *b,
		     const char *c)
{
	struct edge_msg m;
	struct tout *v;
	char buf[128];
	int n;

	memset(&m, 0, sizeof m);
	m.kind = kind;
	snprintf(m.a, sizeof m.a, "%s", a ? a : "");
	snprintf(m.b, sizeof m.b, "%s", b ? b : "");
	snprintf(m.c, sizeof m.c, "%s", c ? c : "");
	n = edge_format(&m, buf, sizeof buf);
	if (n <= 0) {
		put_syslog(t, o, "trunk: could not format an edge line");
		return;
	}
	buf[n - 1] = 0;   /* drop "\n" */
	v = push(t, o, TO_EDGE);
	if (v) snprintf(v->text, sizeof v->text, "%s", buf);
}

static struct tout *put_rest(const struct trunk *t, struct touts *o, enum req_tag tag, const char *method,
			     const char *uri)
{
	struct tout *v = push(t, o, TO_REST);
	if (!v) return NULL;
	v->tag = tag;
	snprintf(v->method, sizeof v->method, "%s", method);
	snprintf(v->uri, sizeof v->uri, "%s", uri);
	return v;
}

static void add_q(struct tout *v, const char *name, const char *value)
{
	if (!v || v->nq >= (int)(sizeof v->q / sizeof v->q[0])) return;
	snprintf(v->q[v->nq].name, sizeof v->q[v->nq].name, "%s", name);
	snprintf(v->q[v->nq].value, sizeof v->q[v->nq].value, "%s", value);
	v->nq++;
}

/* ---- ids and names ------------------------------------------------------ */

/* "mt<seq>-<suffix>" (R5). */
static void id_of(const struct trunk *t, const char *suffix, char *buf, size_t n)
{
	snprintf(buf, n, "mt%llu-%s", (unsigned long long)t->seq, suffix);
}

/* An id trunkd makes: "mt", digits, "-". *seq gets the digits' value. */
static bool own_id(const char *id, uint64_t *seq)
{
	size_t i = 2;
	uint64_t v = 0;
	bool wrap = false;
	if (strncmp(id, "mt", 2)) return false;
	for (; id[i] >= '0' && id[i] <= '9'; i++) {
		if (v > (UINT64_MAX - 9) / 10) wrap = true;   /* too long: never ours */
		v = v * 10 + (uint64_t)(id[i] - '0');
	}
	*seq = wrap ? ~(uint64_t)0 : v;
	return i > 2 && id[i] == '-';
}

static bool is_handset(const char *chan_name) { return !strncmp(chan_name, "AudioSocket/", 12); }

/* AudioSocket/… is the handset (100); PJSIP/<ext>-<n> gives <ext> (cut at
 * the last '-', since an extension may hold one); anything else "-". */
static void ext_of(const char *chan_name, char out[33])
{
	char tmp[96];
	char *dash;

	strcpy(out, "-");
	if (is_handset(chan_name)) {
		strcpy(out, "100");
		return;
	}
	if (strncmp(chan_name, "PJSIP/", 6)) return;
	snprintf(tmp, sizeof tmp, "%s", chan_name + 6);
	dash = strrchr(tmp, '-');
	if (!dash) return;
	*dash = 0;
	if (ext_valid(tmp)) snprintf(out, 33, "%.32s", tmp);
}

/* ^[0-9+]{1,20}$ (P4). */
static bool digits_ok(const char *s)
{
	size_t n = strlen(s);
	if (n < 1 || n > 20) return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || s[i] == '+')) return false;
	return true;
}

/* ---- requests ----------------------------------------------------------- */

static void del_channel(const struct trunk *t, struct touts *o, const char *id, const char *reason)
{
	char uri[128];
	struct tout *v;
	snprintf(uri, sizeof uri, "channels/%.63s", id);
	v = put_rest(t, o, RQ_DELETE, "DELETE", uri);
	if (reason) add_q(v, "reason", reason);
}

/* Play media on the house channel with playback id mt<seq>-<suffix>. */
static void play(struct trunk *t, struct touts *o, const char *media, const char *suffix)
{
	char uri[128], pb[40];
	struct tout *v;
	snprintf(uri, sizeof uri, "channels/%.63s/play", t->chan);
	id_of(t, suffix, pb, sizeof pb);
	v = put_rest(t, o, RQ_PLAY, "POST", uri);
	add_q(v, "media", media);
	add_q(v, "playbackId", pb);
}

/* Play media on the externalMedia channel (caller's leg) before bridging. */
static void play_em(struct trunk *t, struct touts *o, const char *media, const char *suffix)
{
	char em[40], uri[128], pb[40];
	struct tout *v;
	id_of(t, "em", em, sizeof em);
	id_of(t, suffix, pb, sizeof pb);
	snprintf(uri, sizeof uri, "channels/%s/play", em);
	v = put_rest(t, o, RQ_PLAY, "POST", uri);
	add_q(v, "media", media);
	add_q(v, "playbackId", pb);
}

static void stop_playback(struct trunk *t, struct touts *o, const char *suffix)
{
	char uri[128], pb[40];
	id_of(t, suffix, pb, sizeof pb);
	snprintf(uri, sizeof uri, "playbacks/%s", pb);
	put_rest(t, o, RQ_STOP, "DELETE", uri);
}

static void stop_ringback(struct trunk *t, struct touts *o)
{
	stop_playback(t, o, "rb");
}

static bool is_key(const char *s)
{
	return ((s[0] >= '0' && s[0] <= '9') || s[0] == '*' || s[0] == '#') && !s[1];
}

/* 8XX: a program that asks for keys, such as the 880 menu. */
static bool to_8xx(const struct trunk *t)
{
	return strlen(t->direct_digits) == 3 && t->direct_digits[0] == '8';
}

/* Inject out-of-band DTMF onto the house channel (e.g. Local/820@house-local;1
 * -> AudioSocket 0x03 DTMF frame, or PJSIP RFC 4733). */
static void send_dtmf(struct trunk *t, struct touts *o, const char *digit)
{
	char uri[128];
	struct tout *v;
	if (!t->chan[0]) return;
	snprintf(uri, sizeof uri, "channels/%.63s/dtmf", t->chan);
	v = put_rest(t, o, RQ_DTMF, "POST", uri);
	add_q(v, "dtmf", digit);
	add_q(v, "duration", "100");
}

/* The extmedia channel and the bridge, once bridge-up was tried (spec
 * "Every end": ARI bridges never dissolve by themselves). */
static void del_media(struct trunk *t, struct touts *o)
{
	char em[40], br[40], uri[128];
	if (!t->audio_tries) return;
	id_of(t, "em", em, sizeof em);
	id_of(t, "br", br, sizeof br);
	del_channel(t, o, em, NULL);
	snprintf(uri, sizeof uri, "bridges/%s", br);
	put_rest(t, o, RQ_DELETE, "DELETE", uri);
}

static bool outgoing(const struct trunk *t) { return t->st == TS_OUT_DIALLING || t->st == TS_OUT_BRIDGED; }

/* Bridge-up from step `from`: RQ_EXTMEDIA for a first try; a retry starts
 * at the request that failed, since the ones before it succeeded. On an
 * outgoing call, stop_ringback MUST precede addChannel: Asterisk's Stasis
 * control queue blocks addChannel behind an infinite tone:ring playback. */
static void audio_up(struct trunk *t, struct touts *o, enum req_tag from)
{
	char em[40], br[40], data[48], uri[128], both[128];
	struct tout *v;
	bool out = outgoing(t);

	id_of(t, "em", em, sizeof em);
	id_of(t, "br", br, sizeof br);
	t->audio_tries++;
	t->audio_failed = false;
	switch (from) {
	case RQ_EXTMEDIA:
		snprintf(data, sizeof data, "00000000-0000-4000-8000-%012llx",
			 (unsigned long long)(t->seq & 0xffffffffffffULL));
		v = put_rest(t, o, RQ_EXTMEDIA, "POST", "channels/externalMedia");
		add_q(v, "channelId", em);
		add_q(v, "app", APP);
		add_q(v, "external_host", MEDIA_AT);
		add_q(v, "encapsulation", "audiosocket");
		add_q(v, "transport", "tcp");
		add_q(v, "format", "slin");
		add_q(v, "data", data);
		FALLTHROUGH;
	case RQ_BRIDGE:
		v = put_rest(t, o, RQ_BRIDGE, "POST", "bridges");
		add_q(v, "bridgeId", br);
		add_q(v, "type", "mixing");
		FALLTHROUGH;
	default:
		if (out) stop_ringback(t, o);
		snprintf(uri, sizeof uri, "bridges/%s/addChannel", br);
		snprintf(both, sizeof both, "%.63s,%s", t->chan, em);
		v = put_rest(t, o, RQ_ADD, "POST", uri);
		add_q(v, "channel", both);
	}
	t->st = out ? TS_OUT_BRIDGED : TS_IN_BRIDGED;
}

/* ---- call end ----------------------------------------------------------- */

static void end_call(struct trunk *t)
{
	t->st = TS_NONE;
	t->chan[0] = 0;
	t->second[0] = 0;
	t->direct_caller[0] = 0;
	t->direct_digits[0] = 0;
	memset(t->early, 0, sizeof t->early);
	t->early_seen = false;
	t->direct_em_up = false;
	t->direct_prompt_on = false;
	t->active = false;
	t->audio_tries = 0;
	t->audio_failed = false;
	t->audio_step = RQ_EXTMEDIA;
	t->mobiled_live = false;
	t->prompt = false;
	t->tm_safety = t->tm_busy = t->tm_direct = false;
	/* (c) ids never repeat. Every caller runs this after the call's last
	 * output, so all of them carry the ending call's seq (P33). */
	t->seq++;
}

static void cancel_timers(struct trunk *t, struct touts *o)
{
	if (t->tm_safety) put_cancel(t, o, TT_SAFETY);
	if (t->tm_busy) put_cancel(t, o, TT_BUSY);
	if (t->tm_direct) put_cancel(t, o, TT_DIRECT);
	t->tm_safety = t->tm_busy = t->tm_direct = false;
}

/* HANGUP [why], only if mobiled still has the call and the edge is up. */
static void hangup_edge(struct trunk *t, struct touts *o, const char *why)
{
	if (t->edge_up && t->mobiled_live) put_edge(t, o, E_HANGUP, why, NULL, NULL);
	t->mobiled_live = false;
}

/* End the call from our side: timers off, HANGUP if mobiled has it, delete
 * the house channel and the media. */
static void abort_call(struct trunk *t, struct touts *o, const char *why)
{
	cancel_timers(t, o);
	hangup_edge(t, o, why);
	if (t->chan[0]) del_channel(t, o, t->chan, NULL);
	del_media(t, o);
	end_call(t);
}

/* No network audio was bridged: busy tone for TRUNK_BUSY_MS, then hang up. */
static void busy_tone(struct trunk *t, struct touts *o)
{
	stop_ringback(t, o);   /* ARI queues playbacks, and the ringback never ends */
	play(t, o, "tone:busy", "bt");
	put_timer(t, o, TT_BUSY, TRUNK_BUSY_MS);
	t->tm_busy = true;
	t->st = TS_ENDING;
}

/* ---- edge --------------------------------------------------------------- */

/* Bring up externalMedia for an allow-listed direct-dial caller and arm
 * TT_DIRECT as a safety timeout. The voice prompt plays once StasisStart
 * arrives on mt<seq>-em (avoids racing Stasis control init). */
static void direct_audio_up(struct trunk *t, struct touts *o)
{
	char em[40], data[48];
	struct tout *v;

	id_of(t, "em", em, sizeof em);
	t->audio_tries = 1;
	t->audio_failed = false;
	t->direct_em_up = false;
	snprintf(data, sizeof data, "00000000-0000-4000-8000-%012llx",
		 (unsigned long long)(t->seq & 0xffffffffffffULL));
	v = put_rest(t, o, RQ_EXTMEDIA, "POST", "channels/externalMedia");
	add_q(v, "channelId", em);
	add_q(v, "app", APP);
	add_q(v, "external_host", MEDIA_AT);
	add_q(v, "encapsulation", "audiosocket");
	add_q(v, "transport", "tcp");
	add_q(v, "format", "slin");
	add_q(v, "data", data);

	put_timer(t, o, TT_DIRECT, TRUNK_DIRECT_MS);
	t->tm_direct = true;
}

/* Originate only internal house extensions (100, 2XX, 8XX) or fall back to
 * Local/s@mobile-ring/n. Strict toll-fraud isolation: never dials [house]. */
static void direct_dial(struct trunk *t, struct touts *o)
{
	char ep[48], body[96], other[40];
	struct tout *v;

	if (t->tm_direct) {
		put_cancel(t, o, TT_DIRECT);
		t->tm_direct = false;
	}
	if (t->direct_prompt_on) {
		stop_playback(t, o, "dp");
		stop_playback(t, o, "dpb");
		t->direct_prompt_on = false;
	}
	if (!strcmp(t->direct_digits, "100")) {
		snprintf(ep, sizeof ep, "Local/ring@slic-in/n");
	} else if (strlen(t->direct_digits) == 3 && t->direct_digits[0] == '2' &&
		   t->direct_digits[1] >= '0' && t->direct_digits[1] <= '9' &&
		   t->direct_digits[2] >= '0' && t->direct_digits[2] <= '9') {
		snprintf(ep, sizeof ep, "Local/%s@mobile-direct/n", t->direct_digits);
	} else if (to_8xx(t)) {
		snprintf(ep, sizeof ep, "Local/%s@house-local/n", t->direct_digits);
	} else {
		snprintf(ep, sizeof ep, "Local/s@mobile-ring/n");
	}

	id_of(t, "in", t->chan, sizeof t->chan);
	id_of(t, "in2", other, sizeof other);
	t->st = TS_IN_RINGING;

	/* Separate 1-URI playbacks so DELETE cancels both cleanly even if the
	 * target (e.g. an 8XX AudioSocket agent) answers in 0 ms while the
	 * voice prompt is still playing (cancelling a multi-URI playback mid-item-0
	 * advances Asterisk into infinite tone:ring, blocking addChannel). */
	play_em(t, o, PROMPT_DIRECT_TRY, "try");
	play_em(t, o, "tone:ring", "rb");
	v = put_rest(t, o, RQ_ORIGINATE, "POST", "channels");
	add_q(v, "endpoint", ep);
	add_q(v, "app", APP);
	add_q(v, "appArgs", "in");
	add_q(v, "formats", "slin");
	if (t->direct_caller[0] && strcmp(t->direct_caller, "-"))
		add_q(v, "callerId", t->direct_caller);
	add_q(v, "timeout", "45");
	add_q(v, "channelId", t->chan);
	add_q(v, "otherChannelId", other);
	if (!strcmp(ep, "Local/s@mobile-ring/n")) {
		snprintf(body, sizeof body, "{\"variables\":{\"__SECOND\":\"%s\"}}", t->second);
		if (v) snprintf(v->body, sizeof v->body, "%s", body);
	}
	put_timer(t, o, TT_SAFETY, TRUNK_SAFETY_MS);
	t->tm_safety = true;
}

static void on_ring(struct trunk *t, const struct edge_msg *m, const struct mt_conf *c, struct touts *o)
{
	char num[40], msg[128], body[96], other[40];
	struct tout *v;

	mask_digits(m->a, num, sizeof num);
	if ((t->st == TS_REFUSING || t->st == TS_ENDING) && !t->mobiled_live) {
		/* M8 (refines P8): mobiled is idle, so this SIM call is real. The
		 * prompt or busy tone gives way; the RING takes the line. */
		put_syslog(t, o, "ring during a refusal or busy tone: that call ends");
		abort_call(t, o, NULL);
	}
	if (t->st != TS_NONE) {   /* (e), P8 */
		snprintf(msg, sizeof msg, "ring ignored: line in use (%s)", num);
		put_syslog(t, o, msg);
		return;
	}
	if (!c->enabled) {        /* paused: the SIM rings out unanswered */
		snprintf(msg, sizeof msg, "ring ignored: trunk paused (%s)", num);
		put_syslog(t, o, msg);
		return;
	}
	if (c->second[0] && !ext_valid(c->second))
		put_syslog(t, o, "second phone setting invalid: house phone only");
	snprintf(t->second, sizeof t->second, "%s", ext_valid(c->second) ? c->second : "");
	if (direct_allowed(m->a, c)) {
		snprintf(t->direct_caller, sizeof t->direct_caller, "%s", m->a);
		t->direct_digits[0] = 0;
		t->direct_prompt_on = false;
		t->st = TS_IN_DIRECT;
		t->mobiled_live = true;
		put_edge(t, o, E_ANSWER, "direct", NULL, NULL);
		return;
	}
	id_of(t, "in", t->chan, sizeof t->chan);
	id_of(t, "in2", other, sizeof other);
	t->st = TS_IN_RINGING;
	t->mobiled_live = true;

	v = put_rest(t, o, RQ_ORIGINATE, "POST", "channels");
	add_q(v, "endpoint", "Local/s@mobile-ring/n");
	add_q(v, "app", APP);
	add_q(v, "appArgs", "in");
	add_q(v, "formats", "slin");
	if (strcmp(m->a, "-")) add_q(v, "callerId", m->a);
	add_q(v, "timeout", "45");
	add_q(v, "channelId", t->chan);
	add_q(v, "otherChannelId", other);
	snprintf(body, sizeof body, "{\"variables\":{\"__SECOND\":\"%s\"}}", t->second);
	if (v) snprintf(v->body, sizeof v->body, "%s", body);
	put_timer(t, o, TT_SAFETY, TRUNK_SAFETY_MS);
	t->tm_safety = true;
}

static void on_end(struct trunk *t, struct touts *o)
{
	switch (t->st) {
	case TS_IN_DIRECT:
	case TS_IN_RINGING:   /* the caller gave up */
	case TS_IN_ANSWERED:
	case TS_IN_BRIDGED:
		t->mobiled_live = false;
		abort_call(t, o, NULL);
		return;
	case TS_OUT_BRIDGED:
		if (!t->audio_failed) {
			t->mobiled_live = false;
			abort_call(t, o, NULL);
			return;
		}
		FALLTHROUGH;      /* the ringback still plays: no network audio */
	case TS_OUT_DIALLING:
		t->mobiled_live = false;
		busy_tone(t, o);
		return;
	case TS_ENDING:       /* after ERR noaudio the prompt plays on */
		t->mobiled_live = false;
		return;
	default:              /* (d) no call, or a refusal mobiled never saw */
		return;
	}
}

void trunk_on_edge(struct trunk *t, const struct edge_msg *m, const struct mt_conf *c, struct touts *o)
{
	o->n = 0;
	switch (m->kind) {
	case E_HELLO:
		t->edge_up = true;
		return;
	case E_STATE:
		t->line_busy = strcmp(m->a, "idle") != 0;
		return;
	case E_WAN:
		t->wan = !strcmp(m->a, "fibre") ? WAN_FIBRE : !strcmp(m->a, "lte") ? WAN_LTE : WAN_NONE;
		return;
	case E_RING:
		on_ring(t, m, c, o);
		return;
	case E_ALERTING:
		if (t->st == TS_OUT_DIALLING) audio_up(t, o, RQ_EXTMEDIA);
		return;
	case E_ACTIVE:
		if (t->st == TS_IN_DIRECT && !t->active) {
			t->active = true;
			direct_audio_up(t, o);
		} else if (t->st == TS_IN_ANSWERED || t->st == TS_OUT_DIALLING) {
			t->active = true;
			audio_up(t, o, RQ_EXTMEDIA);
		} else if (t->st == TS_OUT_BRIDGED && !t->active) {
			t->active = true;   /* spec Outgoing 4: retry the audio once here */
			if (t->audio_failed && t->audio_tries == 1) audio_up(t, o, t->audio_step);
		}
		return;
	case E_INDTMF:
		if (t->st == TS_IN_DIRECT && t->active) {
			if (t->direct_prompt_on) {
				stop_playback(t, o, "dp");
				stop_playback(t, o, "dpb");
				t->direct_prompt_on = false;
			}
			if (m->a[0] == '#') {
				direct_dial(t, o);
			} else if (m->a[0] >= '0' && m->a[0] <= '9') {
				size_t dl = strlen(t->direct_digits);
				if (dl < 3) {
					t->direct_digits[dl] = m->a[0];
					t->direct_digits[dl + 1] = 0;
					dl++;
				}
				if (dl >= 3) {
					direct_dial(t, o);
				} else {
					put_timer(t, o, TT_DIRECT, TRUNK_DIRECT_DIGIT_MS);
					t->tm_direct = true;
				}
			}
		} else if (t->active && (t->st == TS_IN_BRIDGED || t->st == TS_OUT_BRIDGED) && is_key(m->a)) {
			send_dtmf(t, o, m->a);
		} else if (t->active && t->st == TS_IN_RINGING && to_8xx(t) && is_key(m->a)) {
			/* Kept until the extension answers. A '#' as the very first
			 * key only ends the dialling. */
			size_t n = strlen(t->early);
			if ((t->early_seen || m->a[0] != '#') && n < sizeof t->early - 1)
				t->early[n] = m->a[0];   /* the rest of early is 0 */
			t->early_seen = true;
		}
		return;
	case E_END:
		on_end(t, o);
		return;
	case E_ERR:
		/* No READY, no dial: the caller hears why. mobiled sends END next. */
		if (!strcmp(m->a, "noaudio") && t->st == TS_OUT_DIALLING) {
			stop_ringback(t, o);
			play(t, o, PROMPT_BUSY, "pb");
			t->prompt = true;
			t->st = TS_ENDING;
		}
		return;
	case E_WAITING:       /* spec Incoming 7: call waiting is refused */
		put_edge(t, o, E_REJECTWAIT, NULL, NULL, NULL);
		return;
	default:              /* trunkd->mobiled kinds */
		return;
	}
}

/* ---- ARI ---------------------------------------------------------------- */

/* A refusal without a prompt: the channel goes at once, never answered.
 * The handset gets no reason on busy, so slicctl plays busy ([sub-busy]). */
static void refuse_now(const struct trunk *t, struct touts *o, const char *id, bool hand, enum refusal r)
{
	if (r == REF_BUSY) del_channel(t, o, id, hand ? NULL : "busy");
	else del_channel(t, o, id, "congestion");
}

static void on_dial(struct trunk *t, const struct ari_event *e, const struct mt_conf *c, struct touts *o)
{
	const char *digits = e->args[1];
	bool hand = is_handset(e->chan_name);
	bool ok = digits_ok(digits);
	const char *shown = ok ? digits : "-";   /* P4, P23 */
	char ext[33], num[40], msg[128];
	enum refusal r;

	ext_of(e->chan_name, ext);
	mask_digits(shown, num, sizeof num);

	if (t->st != TS_NONE) {   /* one call at a time; the held call keeps its ids */
		snprintf(msg, sizeof msg, "dial refused: a call is in progress (%s from %s)", num, ext);
		put_syslog(t, o, msg);
		if (t->edge_up) put_edge(t, o, E_REFUSED, shown, ext, refusal_name(REF_BUSY));
		refuse_now(t, o, e->chan_id, hand, REF_BUSY);
		return;
	}
	snprintf(t->chan, sizeof t->chan, "%s", e->chan_id);
	if (!t->edge_up) {        /* R16, P13: mobiled can't log what it never hears */
		snprintf(msg, sizeof msg, "dial refused: mobile line unreachable (%s from %s)", num, ext);
		put_syslog(t, o, msg);
		if (hand) {
			play(t, o, PROMPT_BUSY, "pb");
			t->prompt = true;
			t->st = TS_REFUSING;
		} else {
			refuse_now(t, o, e->chan_id, hand, REF_OUTAGE);
			end_call(t);
		}
		return;
	}
	r = ok ? dial_decide(digits, c, t->line_busy, t->wan) : REF_RULE;
	if (r == REF_NONE) {
		if (strcmp(e->chan_state, "Up")) {
			char uri[128];
			snprintf(uri, sizeof uri, "channels/%.63s/answer", e->chan_id);
			put_rest(t, o, RQ_ANSWER, "POST", uri);
		}
		play(t, o, "tone:ring", "rb");
		put_edge(t, o, E_DIAL, digits, ext, NULL);
		t->st = TS_OUT_DIALLING;
		t->mobiled_live = true;
		return;
	}
	put_edge(t, o, E_REFUSED, shown, ext, refusal_name(r));
	if (hand && r != REF_BUSY) {   /* the handset hears why */
		play(t, o, r == REF_RULE ? PROMPT_RULE : PROMPT_BUSY, "pb");
		t->prompt = true;
		t->st = TS_REFUSING;
		return;
	}
	refuse_now(t, o, e->chan_id, hand, r);
	end_call(t);
}

static bool chan_id_ok(const char *id)
{
	if (!id[0]) return false;
	for (const char *q = id; *q; q++) {
		char c = *q;
		if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
		      (c >= 'a' && c <= 'z') || c == '.' || c == '_' || c == '-'))
			return false;
	}
	return true;
}

static void on_stasis_start(struct trunk *t, const struct ari_event *e, const struct mt_conf *c, struct touts *o)
{
	const char *a0 = e->nargs > 0 ? e->args[0] : "";
	char msg[128], tmp[64];
	uint64_t seq;

	if (!chan_id_ok(e->chan_id)) return;

	if (!strcmp(a0, "dial") && e->nargs == 2) {
		on_dial(t, e, c, o);
		return;
	}
	if (own_id(e->chan_id, &seq) && seq != t->seq) {
		/* P44 (amends P10): another call's id, e.g. one an earlier trunkd
		 * left ringing a phone, or in a dead bridge. Nobody else will
		 * ever hang it up. */
		mask_digits(e->chan_id, tmp, sizeof tmp);
		snprintf(msg, sizeof msg, "stale StasisStart on %.60s (an ended call): hung up", tmp);
		put_syslog(t, o, msg);
		del_channel(t, o, e->chan_id, NULL);
		return;
	}
	if (own_id(e->chan_id, &seq)) {   /* (b): the current call's -em or -in2 */
		if (t->st == TS_IN_DIRECT && t->active && !t->direct_em_up) {
			char em[40];
			id_of(t, "em", em, sizeof em);
			if (!strcmp(e->chan_id, em)) {
				t->direct_em_up = true;
				if (!t->direct_digits[0]) {
					play_em(t, o, PROMPT_DIRECT_1, "dp");
					play_em(t, o, PROMPT_DIRECT_2, "dpb");
					t->direct_prompt_on = true;
					put_timer(t, o, TT_DIRECT, TRUNK_DIRECT_MS);
					t->tm_direct = true;
				}
			}
			return;
		}
		if (t->st == TS_IN_RINGING && !strcmp(e->chan_id, t->chan) && !strcmp(a0, "in")) {
			cancel_timers(t, o);
			if (t->active) {
				/* Direct-dial: -em is already up and playing ringback; stop
				 * ringback BEFORE addChannel, create the bridge, and join
				 * both the answering house channel and -em. */
				char em[40], br[40], uri[128], both[128];
				struct tout *v;
				id_of(t, "em", em, sizeof em);
				id_of(t, "br", br, sizeof br);
				stop_playback(t, o, "try");
				stop_ringback(t, o);
				v = put_rest(t, o, RQ_BRIDGE, "POST", "bridges");
				add_q(v, "bridgeId", br);
				add_q(v, "type", "mixing");
				snprintf(uri, sizeof uri, "bridges/%s/addChannel", br);
				snprintf(both, sizeof both, "%.63s,%s", t->chan, em);
				v = put_rest(t, o, RQ_ADD, "POST", uri);
				add_q(v, "channel", both);
				for (const char *k = t->early; *k; k++) {
					const char key[2] = { *k, 0 };
					send_dtmf(t, o, key);
				}
				memset(t->early, 0, sizeof t->early);
				t->st = TS_IN_BRIDGED;
			} else {
				/* R6: SECOND if it answered, otherwise the house phone. On a Local
				 * originate (;1), the answering peer's party ID lands on caller.number
				 * (mapped from ;2's CONNECTEDLINE) or connected.number. */
				const char *ext = t->second[0]
					&& (!strcmp(e->connected_num, t->second)
					    || !strcmp(e->caller_num, t->second))
					? t->second : "100";
				put_edge(t, o, E_ANSWER, ext, NULL, NULL);
				t->st = TS_IN_ANSWERED;
			}
		}
		return;
	}
	/* R17: otherwise it would sit in Stasis forever */
	mask_digits(e->chan_id, tmp, sizeof tmp);
	snprintf(msg, sizeof msg, "unexpected StasisStart on %.60s: hung up", tmp);
	put_syslog(t, o, msg);
	del_channel(t, o, e->chan_id, NULL);
}

/* The house-side channel left Stasis or was destroyed. */
static void house_gone(struct trunk *t, struct touts *o)
{
	cancel_timers(t, o);
	hangup_edge(t, o, NULL);   /* says nothing in REFUSING / ENDING */
	del_media(t, o);
	end_call(t);
}

void trunk_on_ari(struct trunk *t, const struct ari_event *e, const struct mt_conf *c, struct touts *o)
{
	char pb[40];

	o->n = 0;
	switch (e->type) {
	case ARI_STASIS_START:
		on_stasis_start(t, e, c, o);
		return;
	case ARI_STASIS_END:
	case ARI_CHANNEL_DESTROYED:
		if (t->st != TS_NONE && t->chan[0] && !strcmp(e->chan_id, t->chan)) {
			house_gone(t, o);
		} else if ((t->st == TS_IN_DIRECT || (t->st == TS_IN_RINGING && t->active)) && t->audio_tries) {
			char em[40];
			id_of(t, "em", em, sizeof em);
			if (!strcmp(e->chan_id, em)) abort_call(t, o, "failed");
		}
		return;
	case ARI_DTMF:   /* only on an active call (mobiled ignores it otherwise too) */
		if (t->active && (t->st == TS_IN_BRIDGED || t->st == TS_OUT_BRIDGED)
		    && !strcmp(e->chan_id, t->chan))
			put_edge(t, o, E_DTMF, e->digit, NULL, NULL);
		return;
	case ARI_PLAYBACK_FINISHED:
		id_of(t, "pb", pb, sizeof pb);
		if (t->prompt && (t->st == TS_REFUSING || t->st == TS_ENDING) && !strcmp(e->playback_id, pb))
			abort_call(t, o, NULL);
		id_of(t, "dpb", pb, sizeof pb);
		if (t->direct_prompt_on && t->st == TS_IN_DIRECT && !strcmp(e->playback_id, pb))
			t->direct_prompt_on = false;
		return;
	default:
		return;
	}
}

/* ---- timers, REST failures, connections ---------------------------------- */

void trunk_on_timer(struct trunk *t, int timer, uint64_t seq, struct touts *o)
{
	o->n = 0;
	if (seq != t->seq) return;   /* M2: armed by a call that has ended */
	if (timer == TT_SAFETY && t->tm_safety && t->st == TS_IN_RINGING) {
		t->tm_safety = false;
		abort_call(t, o, NULL);
	} else if (timer == TT_BUSY && t->tm_busy && t->st == TS_ENDING) {
		t->tm_busy = false;
		abort_call(t, o, NULL);
	} else if (timer == TT_DIRECT && t->tm_direct && t->st == TS_IN_DIRECT) {
		t->tm_direct = false;
		direct_dial(t, o);
	}
}

void trunk_on_rest_failed(struct trunk *t, enum req_tag tag, uint64_t seq, struct touts *o)
{
	o->n = 0;
	if (seq != t->seq) return;   /* P33: from a call that has ended, not this one */
	switch (tag) {
	case RQ_ORIGINATE:   /* nobody can answer; DELETE in case it was only slow */
		if (t->st != TS_IN_RINGING) return;
		put_syslog(t, o, "incoming call: originate failed");
		abort_call(t, o, "failed");
		return;
	case RQ_ANSWER:      /* the shell dropped the ringback and DIAL behind it */
		if (t->st != TS_OUT_DIALLING) return;
		put_syslog(t, o, "outgoing call: answer failed");
		abort_call(t, o, "failed");   /* HANGUP as a safety net: harmless if no DIAL went */
		return;
	case RQ_PLAY:
		/* A prompt that never plays never finishes: hang up now. A failed
		 * ringback or busy tone changes nothing (the busy timer still runs). */
		if (t->st == TS_IN_DIRECT && t->direct_prompt_on)
			t->direct_prompt_on = false;
		if (t->prompt && (t->st == TS_REFUSING || t->st == TS_ENDING))
			abort_call(t, o, NULL);
		else if (t->st != TS_NONE)
			put_syslog(t, o, "tone failed to play");
		return;
	case RQ_EXTMEDIA:
	case RQ_BRIDGE:
	case RQ_ADD:
		if (t->st == TS_IN_DIRECT) {
			put_syslog(t, o, "direct-dial audio failed: hung up");
			abort_call(t, o, "failed");
			return;
		}
		if ((t->st != TS_IN_BRIDGED && t->st != TS_OUT_BRIDGED) || t->audio_failed) return;
		t->audio_failed = true;
		t->audio_step = tag;
		if (t->audio_tries >= 2) {   /* retried once: give up, log failed */
			put_syslog(t, o, "call audio failed: hung up");
			abort_call(t, o, "failed");
		} else if (t->active) {      /* no later ACTIVE to wait for */
			audio_up(t, o, tag);
		}                            /* else keep the ringback; retry at ACTIVE */
		return;
	default:             /* RQ_STOP, RQ_DELETE: already gone is fine */
		return;
	}
}

void trunk_on_ws_connected(struct trunk *t, struct touts *o)
{
	o->n = 0;
	if (t->st == TS_NONE) return;
	put_syslog(t, o, "ARI connection renewed: call ended");
	abort_call(t, o, NULL);   /* HANGUP if mobiled has it; DELETE in case it survived */
}

void trunk_on_edge_lost(struct trunk *t, struct touts *o)
{
	o->n = 0;
	t->edge_up = false;
	t->line_busy = true;
	t->wan = WAN_NONE;
	t->mobiled_live = false;
	switch (t->st) {
	case TS_IN_DIRECT:
	case TS_IN_RINGING:
	case TS_IN_ANSWERED:
	case TS_IN_BRIDGED:
	case TS_OUT_DIALLING:
	case TS_OUT_BRIDGED:
		put_syslog(t, o, "edge to mobiled lost: call ended");
		abort_call(t, o, NULL);
		return;
	default:   /* NONE; REFUSING and ENDING finish on their own */
		return;
	}
}

void trunk_init(struct trunk *t, uint64_t seq_start)
{
	memset(t, 0, sizeof *t);
	t->seq = seq_start;
	t->line_busy = true;   /* until the first HELLO's STATE */
	t->wan = WAN_NONE;
	t->audio_step = RQ_EXTMEDIA;
}
