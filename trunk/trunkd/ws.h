/* WebSocket server codec (RFC 6455) for trunkd: handshake check, frame
 * parser, frame builder, SHA-1, base64. Pure code, no sockets.
 * Asterisk is the client, so frames we read are masked and ours are not. */
#ifndef WS_H
#define WS_H
#include <stddef.h>
#include <stdint.h>

#define WS_BUF_MAX 65536
#define WS_MSG_MAX 262144

void   sha1(const void *data, size_t n, uint8_t out[20]);
/* NUL-terminates; returns length written (without NUL), 0 if cap too small. */
size_t b64_encode(const uint8_t *in, size_t n, char *out, size_t cap);
/* out = base64(sha1(key + GUID)), 28 chars + NUL. 0 ok, -1 key too long. */
int    ws_accept_key(const char *client_key, char out[29]);
/* req = full HTTP request head (CRLF lines). 0 ok, -1 bad request (also: key
 * does not fit key_out incl. NUL), -2 bad auth. Shape is checked before auth. */
int    ws_check_upgrade(const char *req, const char *user, const char *pass,
                        char *key_out, size_t kn);

struct ws_msg { int opcode; const uint8_t *data; size_t len; };

/* ~320 KiB: keep static or heap, never on the stack. Zero-initialised = ready. */
struct ws_reader {
	uint8_t buf[WS_BUF_MAX]; size_t len;
	uint8_t msg[WS_MSG_MAX]; size_t msg_len; int msg_op;	/* msg_op 0 = no message open */
	size_t pending;		/* bytes of buf returned by the last control frame */
	int done;		/* last returned message lives in msg */
};

/* 0 ok; -1 if n does not fit in the free space of buf (drain with next first). */
int ws_reader_feed(struct ws_reader *r, const uint8_t *in, size_t n);
/* 1 message (m->data valid until the next ws_reader_* call), 0 need more, -1 protocol error. */
int ws_reader_next(struct ws_reader *r, struct ws_msg *m);
/* Server frame, FIN=1, unmasked. Returns bytes written, 0 if cap too small. */
size_t ws_frame_build(int opcode, const void *payload, size_t n, uint8_t *out, size_t cap);
#endif
