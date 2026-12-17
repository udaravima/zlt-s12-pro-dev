#include "ws.h"
#include <ctype.h>
#include <string.h>

/* ---- SHA-1 (FIPS 180-1) ---- */
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(uint32_t h[5], const uint8_t *p)
{
	uint32_t w[80], a, b, c, d, e, t;
	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4*i] << 24 | (uint32_t)p[4*i+1] << 16 | (uint32_t)p[4*i+2] << 8 | p[4*i+3];
	for (int i = 16; i < 80; i++) w[i] = ROL(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
	a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4];
	for (int i = 0; i < 80; i++) {
		uint32_t f, k;
		if (i < 20)      { f = (b & c) | (~b & d);           k = 0x5a827999; }
		else if (i < 40) { f = b ^ c ^ d;                    k = 0x6ed9eba1; }
		else if (i < 60) { f = (b & c) | (b & d) | (c & d);  k = 0x8f1bbcdc; }
		else             { f = b ^ c ^ d;                    k = 0xca62c1d6; }
		t = ROL(a, 5) + f + e + k + w[i];
		e = d; d = c; c = ROL(b, 30); b = a; a = t;
	}
	h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void sha1(const void *data, size_t n, uint8_t out[20])
{
	uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
	const uint8_t *p = data;
	size_t full = n / 64;
	for (size_t i = 0; i < full; i++) sha1_block(h, p + 64 * i);
	uint8_t tail[128] = {0};
	size_t rem = n - full * 64;
	if (rem) memcpy(tail, p + full * 64, rem);
	tail[rem] = 0x80;
	size_t tl = rem < 56 ? 64 : 128;
	uint64_t bits = (uint64_t)n * 8;
	for (int i = 0; i < 8; i++) tail[tl - 1 - i] = (uint8_t)(bits >> (8 * i));
	sha1_block(h, tail);
	if (tl == 128) sha1_block(h, tail + 64);
	for (int i = 0; i < 5; i++) {
		out[4*i] = (uint8_t)(h[i] >> 24); out[4*i+1] = (uint8_t)(h[i] >> 16);
		out[4*i+2] = (uint8_t)(h[i] >> 8); out[4*i+3] = (uint8_t)h[i];
	}
}

/* ---- base64 ---- */
size_t b64_encode(const uint8_t *in, size_t n, char *out, size_t cap)
{
	static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t need = (n + 2) / 3 * 4;
	if (cap < need + 1) return 0;
	size_t o = 0;
	for (size_t i = 0; i < n; i += 3) {
		uint32_t v = (uint32_t)in[i] << 16;
		if (i + 1 < n) v |= (uint32_t)in[i+1] << 8;
		if (i + 2 < n) v |= in[i+2];
		out[o++] = A[(v >> 18) & 63];
		out[o++] = A[(v >> 12) & 63];
		out[o++] = i + 1 < n ? A[(v >> 6) & 63] : '=';
		out[o++] = i + 2 < n ? A[v & 63] : '=';
	}
	out[o] = '\0';
	return o;
}

int ws_accept_key(const char *client_key, char out[29])
{
	static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	char cat[128 + sizeof GUID];
	size_t kl = strlen(client_key);
	uint8_t d[20];
	if (kl > 128) return -1;
	memcpy(cat, client_key, kl);
	memcpy(cat + kl, GUID, sizeof GUID - 1);
	sha1(cat, kl + sizeof GUID - 1, d);
	return b64_encode(d, 20, out, 29) == 28 ? 0 : -1;
}

/* ---- HTTP upgrade check ---- */
static int ieq(const char *a, size_t an, const char *b)
{
	size_t bn = strlen(b);
	if (an != bn) return 0;
	for (size_t i = 0; i < an; i++)
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
	return 1;
}

/* Does the comma-separated list contain the token "ari" (spaces trimmed)? */
static int has_ari(const char *v, size_t n)
{
	size_t i = 0;
	while (i <= n) {
		size_t s = i;
		while (i < n && v[i] != ',') i++;
		size_t e = i;
		while (s < e && (v[s] == ' ' || v[s] == '\t')) s++;
		while (e > s && (v[e-1] == ' ' || v[e-1] == '\t')) e--;
		if (e - s == 3 && memcmp(v + s, "ari", 3) == 0) return 1;
		i++;
	}
	return 0;
}

int ws_check_upgrade(const char *req, const char *user, const char *pass,
                     char *key_out, size_t kn)
{
	int have_upgrade = 0, have_proto = 0, have_key = 0, auth_ok = 0;
	const char *p = req;
	size_t ul = strlen(user), pl = strlen(pass);
	char cred[256], exp[360];
	size_t explen = 0;

	if (strncmp(p, "GET ", 4) != 0) return -1;
	/* Expected Authorization value: base64(user:pass); too long = never matches. */
	if (ul + 1 + pl <= sizeof cred) {
		memcpy(cred, user, ul); cred[ul] = ':'; memcpy(cred + ul + 1, pass, pl);
		explen = b64_encode((const uint8_t *)cred, ul + 1 + pl, exp, sizeof exp);
	}
	const char *eol = strstr(p, "\r\n");
	while (eol) {
		p = eol + 2;			/* start of next header line */
		eol = strstr(p, "\r\n");
		if (!eol || eol == p) break;	/* end of head */
		const char *colon = memchr(p, ':', (size_t)(eol - p));
		if (!colon) continue;
		const char *v = colon + 1, *ve = eol;
		while (v < ve && (*v == ' ' || *v == '\t')) v++;
		while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
		size_t nl = (size_t)(colon - p), vl = (size_t)(ve - v);
		if (ieq(p, nl, "upgrade")) {
			if (ieq(v, vl, "websocket")) have_upgrade = 1;
		} else if (ieq(p, nl, "sec-websocket-protocol")) {
			if (has_ari(v, vl)) have_proto = 1;
		} else if (ieq(p, nl, "sec-websocket-key")) {
			if (vl == 0 || vl + 1 > kn) return -1;
			memcpy(key_out, v, vl); key_out[vl] = '\0';
			have_key = 1;
		} else if (ieq(p, nl, "authorization")) {
			if (vl > 5 && ieq(v, 5, "basic") && (v[5] == ' ' || v[5] == '\t')) {
				const char *c = v + 5;
				while (c < ve && (*c == ' ' || *c == '\t')) c++;
				size_t cl = (size_t)(ve - c);
				/* constant-time compare (length is not secret) */
				if (explen && cl == explen) {
					unsigned char diff = 0;
					for (size_t i = 0; i < cl; i++) diff |= (unsigned char)(c[i] ^ exp[i]);
					if (diff == 0) auth_ok = 1;
				}
			}
		}
	}
	if (!have_upgrade || !have_key || !have_proto) return -1;
	return auth_ok ? 0 : -2;
}

/* ---- frame reader ---- */
static void reader_settle(struct ws_reader *r)
{
	if (r->pending) {
		memmove(r->buf, r->buf + r->pending, r->len - r->pending);
		r->len -= r->pending;
		r->pending = 0;
	}
	if (r->done) { r->msg_len = 0; r->msg_op = 0; r->done = 0; }
}

int ws_reader_feed(struct ws_reader *r, const uint8_t *in, size_t n)
{
	reader_settle(r);
	if (n > sizeof r->buf - r->len) return -1;
	memcpy(r->buf + r->len, in, n);
	r->len += n;
	return 0;
}

int ws_reader_next(struct ws_reader *r, struct ws_msg *m)
{
	reader_settle(r);
	for (;;) {
		if (r->len < 2) return 0;
		const uint8_t *b = r->buf;
		int fin = b[0] & 0x80, op = b[0] & 0x0f;
		if (b[0] & 0x70) return -1;			/* RSV bits */
		if (!(b[1] & 0x80)) return -1;			/* client frames must be masked */
		uint64_t plen = b[1] & 0x7f;
		size_t hdr = 2;
		if (plen == 126) hdr = 4;
		else if (plen == 127) hdr = 10;
		if (op != 0 && op != 1 && op != 2 && op != 8 && op != 9 && op != 10) return -1;
		int ctl = op >= 8;
		if (ctl && !fin) return -1;
		if (r->len < hdr) return 0;
		if (plen == 126) plen = (uint64_t)b[2] << 8 | b[3];
		else if (plen == 127) {
			plen = 0;
			for (int i = 0; i < 8; i++) plen = plen << 8 | b[2 + i];
		}
		if (ctl && plen > 125) return -1;
		if (plen > sizeof r->buf) return -1;		/* also stops overflow below */
		size_t total = hdr + 4 + (size_t)plen;
		if (total > sizeof r->buf) return -1;
		if (op == 0 && r->msg_op == 0) return -1;	/* continuation, nothing open */
		if ((op == 1 || op == 2) && r->msg_op != 0) return -1;
		if (r->len < total) return 0;

		uint8_t *pl = r->buf + hdr + 4;
		const uint8_t *k = r->buf + hdr;
		for (size_t i = 0; i < (size_t)plen; i++) pl[i] ^= k[i & 3];

		if (ctl) {
			m->opcode = op; m->data = pl; m->len = (size_t)plen;
			r->pending = total;
			return 1;
		}
		if (r->msg_len + (size_t)plen > sizeof r->msg) return -1;
		memcpy(r->msg + r->msg_len, pl, (size_t)plen);
		r->msg_len += (size_t)plen;
		if (op != 0) r->msg_op = op;
		memmove(r->buf, r->buf + total, r->len - total);
		r->len -= total;
		if (fin) {
			m->opcode = r->msg_op; m->data = r->msg; m->len = r->msg_len;
			r->done = 1;
			return 1;
		}
	}
}

size_t ws_frame_build(int opcode, const void *payload, size_t n, uint8_t *out, size_t cap)
{
	size_t hdr = n < 126 ? 2 : n < 65536 ? 4 : 10;
	if (cap < hdr || cap - hdr < n) return 0;
	out[0] = (uint8_t)(0x80 | (opcode & 0x0f));
	if (n < 126) out[1] = (uint8_t)n;
	else if (n < 65536) { out[1] = 126; out[2] = (uint8_t)(n >> 8); out[3] = (uint8_t)n; }
	else {
		out[1] = 127;
		for (int i = 0; i < 8; i++) out[2 + i] = (uint8_t)((uint64_t)n >> (56 - 8 * i));
	}
	if (n) memcpy(out + hdr, payload, n);
	return hdr + n;
}
