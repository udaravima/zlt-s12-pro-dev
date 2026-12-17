#include "ari.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSMN_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#include "jsmn.h"
#pragma GCC diagnostic pop

#define MAXTOK 512

struct pj {
	const char *js;
	const jsmntok_t *t;
	int nt;
};

/* Index of the token after the subtree rooted at i; never exceeds p->nt. */
static int skip(const struct pj *p, int i)
{
	if (i >= p->nt) return p->nt;
	jsmntype_t ty = p->t[i].type;	/* the container's type, fixed before looping */
	int cnt = p->t[i].size;
	i++;
	if (ty == JSMN_OBJECT) {
		/* size counts keys; each key token is followed by one value subtree */
		for (int k = 0; k < cnt && i < p->nt; k++)
			i = skip(p, i + 1);
	} else if (ty == JSMN_ARRAY) {
		for (int k = 0; k < cnt && i < p->nt; k++)
			i = skip(p, i);
	}
	return i > p->nt ? p->nt : i;
}

/* Token index of the value for key in object obj, or -1. */
static int get(const struct pj *p, int obj, const char *key)
{
	if (obj < 0 || obj >= p->nt || p->t[obj].type != JSMN_OBJECT) return -1;
	size_t kl = strlen(key);
	int i = obj + 1;
	for (int k = 0; k < p->t[obj].size && i + 1 < p->nt; k++) {
		const jsmntok_t *kt = &p->t[i];
		int v = i + 1;
		if (kt->type == JSMN_STRING && (size_t)(kt->end - kt->start) == kl &&
		    memcmp(p->js + kt->start, key, kl) == 0)
			return v;
		i = skip(p, v);
	}
	return -1;
}

/* Copy a JSON string token into out[sz], decoding escapes, truncating. */
static void str(const struct pj *p, int tok, char *out, size_t sz)
{
	size_t o = 0;
	out[0] = 0;
	if (tok < 0 || p->t[tok].type != JSMN_STRING) return;
	const char *s = p->js + p->t[tok].start, *end = p->js + p->t[tok].end;
	while (s < end && o + 1 < sz) {
		char c = *s++;
		if (c == '\\' && s < end) {
			char x = *s++;
			switch (x) {
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'u': {
				unsigned v = 0;
				int d = 0;
				while (d < 4 && s < end) {
					char h = *s;
					if (h >= '0' && h <= '9') v = v * 16 + (unsigned)(h - '0');
					else if (h >= 'a' && h <= 'f') v = v * 16 + (unsigned)(h - 'a' + 10);
					else if (h >= 'A' && h <= 'F') v = v * 16 + (unsigned)(h - 'A' + 10);
					else break;
					s++; d++;
				}
				c = (d == 4 && v < 0x80) ? (char)v : '?';
				break;
			}
			default: c = x;	/* \" \\ \/ */
			}
		}
		out[o++] = c;
	}
	out[o] = 0;
}

static int path(const struct pj *p, const char *a, const char *b)
{
	int i = get(p, 0, a);
	return (b && i >= 0) ? get(p, i, b) : i;
}

static const struct { const char *name; enum ari_type type; } types[] = {
	{ "ApplicationRegistered", ARI_APP_REGISTERED },
	{ "StasisStart", ARI_STASIS_START },
	{ "StasisEnd", ARI_STASIS_END },
	{ "ChannelDestroyed", ARI_CHANNEL_DESTROYED },
	{ "ChannelDtmfReceived", ARI_DTMF },
	{ "ChannelConnectedLine", ARI_CONNECTED_LINE },
	{ "PlaybackFinished", ARI_PLAYBACK_FINISHED },
	{ "RESTResponse", ARI_REST_RESPONSE },
};

int ari_parse(const char *json, size_t n, struct ari_event *e)
{
	jsmntok_t tok[MAXTOK];
	jsmn_parser jp;
	memset(e, 0, sizeof *e);
	jsmn_init(&jp);
	int nt = jsmn_parse(&jp, json, n, tok, MAXTOK);
	if (nt < 1 || tok[0].type != JSMN_OBJECT) return -1;
	struct pj p = { json, tok, nt };

	char ty[32];
	str(&p, path(&p, "type", NULL), ty, sizeof ty);
	for (size_t i = 0; i < sizeof types / sizeof *types; i++)
		if (strcmp(ty, types[i].name) == 0) e->type = types[i].type;

	str(&p, path(&p, "application", NULL), e->app, sizeof e->app);
	int ch = get(&p, 0, "channel");
	str(&p, get(&p, ch, "id"), e->chan_id, sizeof e->chan_id);
	str(&p, get(&p, ch, "name"), e->chan_name, sizeof e->chan_name);
	str(&p, get(&p, ch, "state"), e->chan_state, sizeof e->chan_state);
	str(&p, get(&p, get(&p, ch, "caller"), "number"), e->caller_num, sizeof e->caller_num);
	str(&p, get(&p, get(&p, ch, "connected"), "number"), e->connected_num, sizeof e->connected_num);

	int args = get(&p, 0, "args");
	if (args >= 0 && tok[args].type == JSMN_ARRAY) {
		int i = args + 1;
		for (int k = 0; k < tok[args].size && i < nt; k++) {
			if (e->nargs < 3 && tok[i].type == JSMN_STRING) {
				str(&p, i, e->args[e->nargs], sizeof e->args[0]);
				e->nargs++;
			}
			i = skip(&p, i);
		}
	}
	str(&p, path(&p, "digit", NULL), e->digit, sizeof e->digit);
	str(&p, path(&p, "playback", "id"), e->playback_id, sizeof e->playback_id);
	str(&p, path(&p, "request_id", NULL), e->request_id, sizeof e->request_id);
	int sc = path(&p, "status_code", NULL);
	if (sc >= 0 && tok[sc].type == JSMN_PRIMITIVE) {
		char b[16];
		size_t l = (size_t)(tok[sc].end - tok[sc].start);
		if (l < sizeof b) {
			memcpy(b, json + tok[sc].start, l);
			b[l] = 0;
			e->status = atoi(b);
		}
	}
	return 0;
}

/* Bounded appender; any overflow poisons the whole message. */
struct out { char *b; size_t n, len; int bad; };

static void put(struct out *o, const char *s, size_t l)
{
	if (o->bad || o->len + l + 1 > o->n) { o->bad = 1; return; }
	memcpy(o->b + o->len, s, l);
	o->len += l;
	o->b[o->len] = 0;
}

static void puts_(struct out *o, const char *s) { put(o, s, strlen(s)); }

static void putq(struct out *o, const char *s)
{
	put(o, "\"", 1);
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') { char x[2] = { '\\', (char)c }; put(o, x, 2); }
		else if (c < 0x20) { char x[8]; snprintf(x, sizeof x, "\\u%04X", c); put(o, x, 6); }
		else put(o, s, 1);
	}
	put(o, "\"", 1);
}

int ari_request(char *buf, size_t n, const char *request_id, const char *method,
		const char *uri, const struct ari_query *q, int nq, const char *json_body)
{
	struct out o = { buf, n, 0, 0 };
	if (n == 0) return -1;
	buf[0] = 0;
	puts_(&o, "{\"type\":\"RESTRequest\",\"transaction_id\":\"mt\",\"request_id\":");
	putq(&o, request_id);
	puts_(&o, ",\"method\":"); putq(&o, method);
	puts_(&o, ",\"uri\":"); putq(&o, uri);
	if (nq > 0) {
		puts_(&o, ",\"query_strings\":[");
		for (int i = 0; i < nq; i++) {
			if (i) puts_(&o, ",");
			puts_(&o, "{\"name\":"); putq(&o, q[i].name);
			puts_(&o, ",\"value\":"); putq(&o, q[i].value);
			puts_(&o, "}");
		}
		puts_(&o, "]");
	}
	if (json_body) {
		puts_(&o, ",\"content_type\":\"application/json\",\"message_body\":");
		putq(&o, json_body);
	}
	puts_(&o, "}");
	return o.bad ? -1 : (int)o.len;
}
