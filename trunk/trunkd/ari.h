/* ARI event decode and REST-over-websocket request building (no sockets). */
#ifndef ARI_H
#define ARI_H
#include <stddef.h>

enum ari_type {
	ARI_OTHER, ARI_APP_REGISTERED, ARI_STASIS_START, ARI_STASIS_END,
	ARI_CHANNEL_DESTROYED, ARI_DTMF, ARI_CONNECTED_LINE,
	ARI_PLAYBACK_FINISHED, ARI_REST_RESPONSE
};

struct ari_event {
	enum ari_type type;
	char app[32];
	char chan_id[64];
	char chan_name[96];
	char chan_state[16];
	char caller_num[33];
	char connected_num[33];
	char args[3][33];
	int nargs;
	char digit[2];
	char playback_id[64];
	char request_id[40];
	int status;
};

/* Decode one ARI JSON message. Returns 0 (unknown types give ARI_OTHER) or -1
 * on malformed JSON, a non-object top level, or more than 512 tokens.
 * Strings longer than a field are truncated, always NUL-terminated. */
int ari_parse(const char *json, size_t n, struct ari_event *e);

struct ari_query { const char *name, *value; };

/* Build a RESTRequest message. Returns length written (excluding NUL) or -1
 * if it does not fit in n. query_strings only if nq > 0; message_body only if
 * json_body is non-NULL. */
int ari_request(char *buf, size_t n, const char *request_id, const char *method,
		const char *uri, const struct ari_query *q, int nq,
		const char *json_body);
#endif
