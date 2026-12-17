#include "t.h"
#include "ws.h"
#include <stdlib.h>

static const char *REQ_FMT =
	"GET /events HTTP/1.1\r\nHost: 127.0.0.1:8765\r\nupgrade: WebSocket\r\n"
	"Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	"Sec-WebSocket-Version: 13\r\n%s%s\r\n";
#define AUTH_OK "authorization: Basic bW9iaWxldHJ1bms6c2VjcmV0\r\n"
#define PROTO   "Sec-WebSocket-Protocol: ari\r\n"

static int upg(const char *auth, const char *proto, const char *user, const char *pass, char *key, size_t kn)
{
	char req[1024];
	snprintf(req, sizeof req, REQ_FMT, auth, proto);
	return ws_check_upgrade(req, user, pass, key, kn);
}

/* Build a masked client frame (mask key 01 02 03 04). */
static size_t cframe(uint8_t *o, int fin, int op, const uint8_t *p, size_t n)
{
	size_t i = 0;
	o[i++] = (uint8_t)((fin ? 0x80 : 0) | op);
	if (n < 126) o[i++] = (uint8_t)(0x80 | n);
	else if (n < 65536) { o[i++] = 0x80 | 126; o[i++] = (uint8_t)(n >> 8); o[i++] = (uint8_t)n; }
	else { o[i++] = 0x80 | 127; for (int s = 56; s >= 0; s -= 8) o[i++] = (uint8_t)((uint64_t)n >> s); }
	static const uint8_t k[4] = {1, 2, 3, 4};
	memcpy(o + i, k, 4); i += 4;
	for (size_t j = 0; j < n; j++) o[i + j] = p[j] ^ k[j & 3];
	return i + n;
}

static struct ws_reader R;
static void rinit(void) { memset(&R, 0, sizeof R); }

T(sha1_abc) {
	uint8_t d[20]; char hex[41];
	sha1("abc", 3, d);
	for (int i = 0; i < 20; i++) sprintf(hex + 2 * i, "%02x", d[i]);
	CHECK_STR(hex, "a9993e364706816aba3e25717850c26c9cd0d89d");
}
T(sha1_long) {		/* 2 blocks: 56-byte FIPS vector */
	uint8_t d[20]; char hex[41];
	const char *s = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	sha1(s, strlen(s), d);
	for (int i = 0; i < 20; i++) sprintf(hex + 2 * i, "%02x", d[i]);
	CHECK_STR(hex, "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
}
T(b64) {
	char o[16];
	CHECK(b64_encode((const uint8_t *)"Man", 3, o, sizeof o) == 4); CHECK_STR(o, "TWFu");
	CHECK(b64_encode((const uint8_t *)"Ma", 2, o, sizeof o) == 4); CHECK_STR(o, "TWE=");
	CHECK(b64_encode((const uint8_t *)"M", 1, o, sizeof o) == 4); CHECK_STR(o, "TQ==");
	CHECK(b64_encode((const uint8_t *)"Man", 3, o, 4) == 0);	/* no room for NUL */
}
T(accept_rfc6455) { char o[29]; CHECK(ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", o) == 0); CHECK_STR(o, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="); }
T(upgrade_ok) {
	char k[64];
	CHECK(upg(AUTH_OK, PROTO, "mobiletrunk", "secret", k, sizeof k) == 0);
	CHECK_STR(k, "dGhlIHNhbXBsZSBub25jZQ==");
	CHECK(upg(AUTH_OK, "sec-websocket-protocol: foo , ARI2, ari\r\n", "mobiletrunk", "secret", k, sizeof k) == 0);
	CHECK(upg("AUTHORIZATION: basic bW9iaWxldHJ1bms6c2VjcmV0\r\n", PROTO, "mobiletrunk", "secret", k, sizeof k) == 0);
}
T(upgrade_badpw) {
	char k[64];
	CHECK(upg(AUTH_OK, PROTO, "mobiletrunk", "nope", k, sizeof k) == -2);
	CHECK(upg("", PROTO, "mobiletrunk", "secret", k, sizeof k) == -2);
	CHECK(upg("Authorization: Bearer bW9iaWxldHJ1bms6c2VjcmV0\r\n", PROTO, "mobiletrunk", "secret", k, sizeof k) == -2);
	CHECK(upg("Authorization: Basic bW9iaWxldHJ1bms6c2VjcmV0X\r\n", PROTO, "mobiletrunk", "secret", k, sizeof k) == -2);
}
T(upgrade_noproto) {
	char k[64];
	CHECK(upg(AUTH_OK, "", "mobiletrunk", "secret", k, sizeof k) == -1);
	CHECK(upg(AUTH_OK, "Sec-WebSocket-Protocol: ari2\r\n", "mobiletrunk", "secret", k, sizeof k) == -1);
	CHECK(upg("", "", "mobiletrunk", "wrong", k, sizeof k) == -1);	/* shape before auth */
	CHECK(upg(AUTH_OK, PROTO, "mobiletrunk", "secret", k, 5) == -1);	/* key does not fit */
	CHECK(ws_check_upgrade("POST / HTTP/1.1\r\nUpgrade: websocket\r\n\r\n", "a", "b", k, sizeof k) == -1);
}
T(masked_hello) {
	const uint8_t f[] = {0x81,0x85,0x37,0xfa,0x21,0x3d,0x7f,0x9f,0x4d,0x51,0x58};
	struct ws_msg m; rinit();
	CHECK(ws_reader_feed(&R, f, sizeof f) == 0);
	CHECK(ws_reader_next(&R, &m) == 1);
	CHECK(m.opcode == 1 && m.len == 5 && memcmp(m.data, "Hello", 5) == 0);
	CHECK(ws_reader_next(&R, &m) == 0);
}
T(unmasked_rejected) {
	const uint8_t f[] = {0x81,0x05,'H','e','l','l','o'};
	struct ws_msg m; rinit();
	ws_reader_feed(&R, f, sizeof f);
	CHECK(ws_reader_next(&R, &m) == -1);
}
T(len126) {
	uint8_t p[300], f[400]; struct ws_msg m; rinit();
	for (int i = 0; i < 300; i++) p[i] = (uint8_t)i;
	size_t n = cframe(f, 1, 1, p, 300);
	CHECK(ws_reader_feed(&R, f, n) == 0);
	CHECK(ws_reader_next(&R, &m) == 1);
	CHECK(m.opcode == 1 && m.len == 300 && memcmp(m.data, p, 300) == 0);
}
T(len127_and_big) {
	static uint8_t p[60000], f[60100]; struct ws_msg m; rinit();
	memset(p, 'z', sizeof p);
	size_t n = cframe(f, 1, 2, p, 60000);	/* 16-bit form */
	CHECK(ws_reader_feed(&R, f, n) == 0 && ws_reader_next(&R, &m) == 1 && m.len == 60000 && m.opcode == 2);
	uint8_t g[20] = {0x82, 0xff, 0,0,0,0,0,0,0,3, 1,2,3,4, 'a'^1,'b'^2,'c'^3};	/* 64-bit form */
	CHECK(ws_reader_feed(&R, g, 17) == 0 && ws_reader_next(&R, &m) == 1 && m.len == 3 && memcmp(m.data, "abc", 3) == 0);
	uint8_t h[14] = {0x82, 0xff, 0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff, 1,2,3,4};	/* absurd length */
	CHECK(ws_reader_feed(&R, h, 14) == 0 && ws_reader_next(&R, &m) == -1);
}
T(fragments) {
	uint8_t f[64]; struct ws_msg m; rinit();
	size_t n = cframe(f, 0, 1, (const uint8_t *)"Hel", 3);
	n += cframe(f + n, 1, 0, (const uint8_t *)"lo", 2);
	ws_reader_feed(&R, f, n);
	CHECK(ws_reader_next(&R, &m) == 1);
	CHECK(m.opcode == 1 && m.len == 5 && memcmp(m.data, "Hello", 5) == 0);
	CHECK(ws_reader_next(&R, &m) == 0);
}
T(control_between_fragments) {
	uint8_t f[64]; struct ws_msg m; rinit();
	size_t n = cframe(f, 0, 1, (const uint8_t *)"Hel", 3);
	n += cframe(f + n, 1, 9, (const uint8_t *)"p", 1);
	n += cframe(f + n, 1, 0, (const uint8_t *)"lo", 2);
	ws_reader_feed(&R, f, n);
	CHECK(ws_reader_next(&R, &m) == 1 && m.opcode == 9 && m.len == 1 && m.data[0] == 'p');
	CHECK(ws_reader_next(&R, &m) == 1 && m.opcode == 1 && m.len == 5 && memcmp(m.data, "Hello", 5) == 0);
}
T(ping) {
	uint8_t f[16], o[16]; struct ws_msg m; rinit();
	size_t n = cframe(f, 1, 9, (const uint8_t *)"x", 1);
	ws_reader_feed(&R, f, n);
	CHECK(ws_reader_next(&R, &m) == 1 && m.opcode == 9 && m.len == 1 && m.data[0] == 'x');
	CHECK(ws_frame_build(10, "x", 1, o, sizeof o) == 3);
	CHECK(o[0] == 0x8a && o[1] == 0x01 && o[2] == 'x');
	CHECK(ws_frame_build(10, "x", 1, o, 2) == 0);
}
T(frame_build_long) {
	static uint8_t p[70000], o[70100];
	memset(p, 'a', sizeof p);
	CHECK(ws_frame_build(1, p, 300, o, sizeof o) == 304);
	CHECK(o[0] == 0x81 && o[1] == 126 && o[2] == 1 && o[3] == 44);
	CHECK(ws_frame_build(2, p, 70000, o, sizeof o) == 70010);
	CHECK(o[0] == 0x82 && o[1] == 127 && o[7] == 1 && o[8] == 0x11 && o[9] == 0x70);
	CHECK(ws_frame_build(2, p, 70000, o, 70009) == 0);
}
T(split_feed) {
	const uint8_t f[] = {0x81,0x85,0x37,0xfa,0x21,0x3d,0x7f,0x9f,0x4d,0x51,0x58};
	struct ws_msg m; int got = 0; rinit();
	for (size_t i = 0; i < sizeof f; i++) {
		CHECK(ws_reader_feed(&R, f + i, 1) == 0);
		int r = ws_reader_next(&R, &m);
		if (r == 1) { got++; CHECK(m.len == 5 && memcmp(m.data, "Hello", 5) == 0); }
		else CHECK(r == 0);
	}
	CHECK(got == 1);
}
T(protocol_errors) {
	uint8_t f[64]; struct ws_msg m; size_t n;
	rinit(); n = cframe(f, 1, 0, (const uint8_t *)"x", 1); ws_reader_feed(&R, f, n); CHECK(ws_reader_next(&R, &m) == -1);	/* stray continuation */
	rinit(); n = cframe(f, 1, 3, (const uint8_t *)"x", 1); ws_reader_feed(&R, f, n); CHECK(ws_reader_next(&R, &m) == -1);	/* unknown opcode */
	rinit(); n = cframe(f, 0, 9, (const uint8_t *)"x", 1); ws_reader_feed(&R, f, n); CHECK(ws_reader_next(&R, &m) == -1);	/* fragmented ping */
	rinit(); n = cframe(f, 1, 1, (const uint8_t *)"x", 1); f[0] |= 0x40; ws_reader_feed(&R, f, n); CHECK(ws_reader_next(&R, &m) == -1);	/* RSV */
	rinit(); n = cframe(f, 0, 1, (const uint8_t *)"a", 1); n += cframe(f + n, 1, 1, (const uint8_t *)"b", 1);
	ws_reader_feed(&R, f, n); CHECK(ws_reader_next(&R, &m) == -1);	/* new text inside a fragmented message */
	rinit(); { static uint8_t p[200], g[220]; n = cframe(g, 1, 9, p, 126); ws_reader_feed(&R, g, n); CHECK(ws_reader_next(&R, &m) == -1); }	/* ping > 125 */
}
T(too_big_message) {
	static uint8_t p[60000], f[60100]; struct ws_msg m; int r = 0; rinit();
	memset(p, 'q', sizeof p);
	size_t n = cframe(f, 0, 2, p, sizeof p);
	for (int i = 0; i < 5; i++) {	/* 5 x 60000 = 300000 > 262144 */
		CHECK(ws_reader_feed(&R, f, n) == 0);
		r = ws_reader_next(&R, &m);
		if (r != 0) break;
	}
	CHECK(r == -1);
}
T(feed_overflow) {
	static uint8_t big[70000]; rinit();
	CHECK(ws_reader_feed(&R, big, 65537) == -1);
	CHECK(ws_reader_feed(&R, big, 65536) == 0);
	CHECK(ws_reader_feed(&R, big, 1) == -1);
}

int main(void)
{
	RUN(sha1_abc); RUN(sha1_long); RUN(b64); RUN(accept_rfc6455);
	RUN(upgrade_ok); RUN(upgrade_badpw); RUN(upgrade_noproto);
	RUN(masked_hello); RUN(unmasked_rejected); RUN(len126); RUN(len127_and_big);
	RUN(fragments); RUN(control_between_fragments); RUN(ping); RUN(frame_build_long);
	RUN(split_feed); RUN(protocol_errors); RUN(too_big_message); RUN(feed_overflow);
	return t_exit();
}
