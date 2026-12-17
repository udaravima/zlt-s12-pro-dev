#include "t.h"
#include "ari.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Load a fixture and parse it. Returns ari_parse's result (-99 if unreadable). */
static int load(const char *name, struct ari_event *e)
{
	char path[128], buf[8192];
	snprintf(path, sizeof path, "tests/fixtures/ari/%s", name);
	FILE *f = fopen(path, "r");
	if (!f) { fprintf(stderr, "cannot open %s\n", path); return -99; }
	size_t n = fread(buf, 1, sizeof buf, f);
	fclose(f);
	return ari_parse(buf, n, e);
}

T(application_registered)
{
	struct ari_event e;
	CHECK(load("application_registered.json", &e) == 0);
	CHECK(e.type == ARI_APP_REGISTERED);
	CHECK_STR(e.app, "mobiletrunk");
}

T(stasis_start_in)
{
	struct ari_event e;
	CHECK(load("stasis_start_in.json", &e) == 0);
	CHECK(e.type == ARI_STASIS_START);
	CHECK_STR(e.app, "mobiletrunk");
	CHECK_STR(e.chan_id, "mt1-in");
	CHECK_STR(e.chan_name, "Local/s@mobile-ring-00000001;1");
	CHECK_STR(e.chan_state, "Up");
	CHECK_STR(e.connected_num, "202");
	CHECK(e.nargs == 1);
	CHECK_STR(e.args[0], "in");
}

T(stasis_start_dial_handset)
{
	struct ari_event e;
	CHECK(load("stasis_start_dial_handset.json", &e) == 0);
	CHECK(e.type == ARI_STASIS_START);
	CHECK_STR(e.chan_name, "AudioSocket/127.0.0.1:4573-00000002");
	CHECK_STR(e.chan_state, "Up");
	CHECK_STR(e.connected_num, "");
	CHECK(e.nargs == 2);
	CHECK_STR(e.args[0], "dial");
	CHECK_STR(e.args[1], "0700000001");
}

T(stasis_start_dial_pjsip)
{
	struct ari_event e;
	CHECK(load("stasis_start_dial_pjsip.json", &e) == 0);
	CHECK(e.type == ARI_STASIS_START);
	CHECK_STR(e.chan_name, "PJSIP/202-00000005");
	CHECK_STR(e.chan_state, "Ring");
	CHECK(e.nargs == 0);
}

T(stasis_end)
{
	struct ari_event e;
	CHECK(load("stasis_end.json", &e) == 0);
	CHECK(e.type == ARI_STASIS_END);
	CHECK_STR(e.chan_id, "mt1-in");
}

T(channel_destroyed)
{
	struct ari_event e;
	CHECK(load("channel_destroyed.json", &e) == 0);
	CHECK(e.type == ARI_CHANNEL_DESTROYED);
	CHECK_STR(e.chan_id, "mt1-in");
}

T(dtmf)
{
	struct ari_event e;
	CHECK(load("dtmf.json", &e) == 0);
	CHECK(e.type == ARI_DTMF);
	CHECK_STR(e.digit, "5");
	CHECK_STR(e.chan_id, "mt2");
}

T(connected_line)
{
	struct ari_event e;
	CHECK(load("connected_line.json", &e) == 0);
	CHECK(e.type == ARI_CONNECTED_LINE);
	CHECK_STR(e.chan_id, "mt5");
	CHECK_STR(e.connected_num, "0700000003");
}

T(playback_finished)
{
	struct ari_event e;
	CHECK(load("playback_finished.json", &e) == 0);
	CHECK(e.type == ARI_PLAYBACK_FINISHED);
	CHECK_STR(e.playback_id, "pb-1");
	CHECK_STR(e.chan_id, "");
}

T(rest_response_200)
{
	struct ari_event e;
	CHECK(load("rest_response_200.json", &e) == 0);
	CHECK(e.type == ARI_REST_RESPONSE);
	CHECK_STR(e.request_id, "r1");
	CHECK(e.status == 200);
}

T(rest_response_404)
{
	struct ari_event e;
	CHECK(load("rest_response_404.json", &e) == 0);
	CHECK(e.type == ARI_REST_RESPONSE);
	CHECK_STR(e.request_id, "r2");
	CHECK(e.status == 404);
}

T(unknown_event)
{
	struct ari_event e;
	CHECK(load("unknown_event.json", &e) == 0);
	CHECK(e.type == ARI_OTHER);
}

T(malformed_json)
{
	struct ari_event e;
	const char *s = "{\"type\":";
	CHECK(ari_parse(s, strlen(s), &e) == -1);
	s = "[1,2]";
	CHECK(ari_parse(s, strlen(s), &e) == -1);
	CHECK(ari_parse("", 0, &e) == -1);
}

T(too_many_tokens)
{
	static char big[8192];
	struct ari_event e;
	size_t n = 0;
	n += (size_t)sprintf(big + n, "{\"type\":\"StasisEnd\",\"x\":[");
	for (int i = 0; i < 600; i++) n += (size_t)sprintf(big + n, "%s1", i ? "," : "");
	n += (size_t)sprintf(big + n, "]}");
	CHECK(ari_parse(big, n, &e) == -1);
}

T(long_name_truncated)
{
	char js[1024], name[501];
	struct ari_event e;
	memset(name, 'a', 500); name[500] = 0;
	snprintf(js, sizeof js, "{\"type\":\"StasisEnd\",\"channel\":{\"id\":\"x\",\"name\":\"%s\"}}", name);
	CHECK(ari_parse(js, strlen(js), &e) == 0);
	CHECK(strlen(e.chan_name) == 95);
	CHECK_STR(e.chan_id, "x");
}

T(escapes_decoded)
{
	struct ari_event e;
	const char *s = "{\"type\":\"StasisEnd\",\"channel\":{\"id\":\"a\\\"b\\\\c\\/d\\u0041\\u00e9\\n\"}}";
	CHECK(ari_parse(s, strlen(s), &e) == 0);
	CHECK_STR(e.chan_id, "a\"b\\c/dA?\n");
}

T(args_extra_ignored)
{
	struct ari_event e;
	const char *s = "{\"type\":\"StasisStart\",\"args\":[\"a\",\"b\",\"c\",\"d\",\"e\"]}";
	CHECK(ari_parse(s, strlen(s), &e) == 0);
	CHECK(e.nargs == 3);
	CHECK_STR(e.args[2], "c");
}

T(path_not_tree_wide)
{
	/* "id" at top level and inside a nested object other than channel must not leak. */
	struct ari_event e;
	const char *s = "{\"type\":\"StasisEnd\",\"id\":\"top\",\"other\":{\"channel\":{\"id\":\"deep\"}}}";
	CHECK(ari_parse(s, strlen(s), &e) == 0);
	CHECK_STR(e.chan_id, "");
}

T(skip_arrays_of_empty_objects)
{
	struct ari_event e;
	const char *s = "{\"x\":[{},\"a\",\"b\"],\"channel\":{\"id\":\"z\"},\"digit\":\"7\"}";
	CHECK(ari_parse(s, strlen(s), &e) == 0);
	CHECK_STR(e.chan_id, "z");
	CHECK_STR(e.digit, "7");
	s = "{\"x\":[{},{},[{}],[]],\"channel\":{\"id\":\"y\"},\"digit\":\"8\"}";
	CHECK(ari_parse(s, strlen(s), &e) == 0);
	CHECK_STR(e.chan_id, "y");
	CHECK_STR(e.digit, "8");
}

T(skip_empty_containers)
{
	struct ari_event e;
	const char *s = "{\"a\":[],\"b\":{},\"c\":{\"d\":[]},\"channel\":{\"id\":\"w\"},\"digit\":\"9\"}";
	CHECK(ari_parse(s, strlen(s), &e) == 0);
	CHECK_STR(e.chan_id, "w");
	CHECK_STR(e.digit, "9");
	s = "{\"a\":[],\"b\":{}}";
	CHECK(ari_parse(s, strlen(s), &e) == 0);
	CHECK_STR(e.chan_id, "");
}

T(request_plain)
{
	char b[512];
	int n = ari_request(b, sizeof b, "r1", "POST", "channels/mt1-in/answer", NULL, 0, NULL);
	const char *want = "{\"type\":\"RESTRequest\",\"transaction_id\":\"mt\",\"request_id\":\"r1\","
		"\"method\":\"POST\",\"uri\":\"channels/mt1-in/answer\"}";
	CHECK_STR(b, want);
	CHECK(n == (int)strlen(want));
}

T(request_two_media)
{
	char b[512];
	struct ari_query q[2] = { {"media", "sound:a"}, {"media", "sound:b"} };
	int n = ari_request(b, sizeof b, "r2", "POST", "channels/c/play", q, 2, NULL);
	const char *want = "{\"type\":\"RESTRequest\",\"transaction_id\":\"mt\",\"request_id\":\"r2\","
		"\"method\":\"POST\",\"uri\":\"channels/c/play\",\"query_strings\":["
		"{\"name\":\"media\",\"value\":\"sound:a\"},{\"name\":\"media\",\"value\":\"sound:b\"}]}";
	CHECK_STR(b, want);
	CHECK(n == (int)strlen(want));
}

T(request_body_escaped)
{
	char b[512];
	int n = ari_request(b, sizeof b, "r3", "POST", "channels", NULL, 0,
			    "{\"variables\":{\"__SECOND\":\"202\"}}");
	const char *want = "{\"type\":\"RESTRequest\",\"transaction_id\":\"mt\",\"request_id\":\"r3\","
		"\"method\":\"POST\",\"uri\":\"channels\",\"content_type\":\"application/json\","
		"\"message_body\":\"{\\\"variables\\\":{\\\"__SECOND\\\":\\\"202\\\"}}\"}";
	CHECK_STR(b, want);
	CHECK(n == (int)strlen(want));
}

T(request_escapes_all_strings)
{
	char b[512];
	struct ari_query q[1] = { {"n\"", "v\\\x01"} };
	CHECK(ari_request(b, sizeof b, "r\"4", "PO\nST", "u\\ri", q, 1, "a\tb") > 0);
	CHECK(strstr(b, "\"request_id\":\"r\\\"4\"") != NULL);
	CHECK(strstr(b, "\"method\":\"PO\\u000AST\"") != NULL || strstr(b, "\"method\":\"PO\\u000aST\"") != NULL);
	CHECK(strstr(b, "\"uri\":\"u\\\\ri\"") != NULL);
	CHECK(strstr(b, "\"name\":\"n\\\"\"") != NULL);
	CHECK(strstr(b, "\"value\":\"v\\\\\\u0001\"") != NULL);
	CHECK(strstr(b, "\"message_body\":\"a\\u0009b\"") != NULL);
}

T(request_too_small)
{
	char b[512];
	int full = ari_request(b, sizeof b, "r1", "POST", "channels/mt1-in/answer", NULL, 0, NULL);
	CHECK(full > 0);
	char small[512];
	CHECK(ari_request(small, (size_t)full + 1, "r1", "POST", "channels/mt1-in/answer", NULL, 0, NULL) == full);
	CHECK(ari_request(small, (size_t)full, "r1", "POST", "channels/mt1-in/answer", NULL, 0, NULL) == -1);
	CHECK(ari_request(small, 5, "r1", "POST", "x", NULL, 0, NULL) == -1);
	CHECK(ari_request(small, 0, "r1", "POST", "x", NULL, 0, NULL) == -1);
}

int main(void)
{
	RUN(application_registered); RUN(stasis_start_in); RUN(stasis_start_dial_handset);
	RUN(stasis_start_dial_pjsip); RUN(stasis_end); RUN(channel_destroyed); RUN(dtmf);
	RUN(connected_line); RUN(playback_finished); RUN(rest_response_200);
	RUN(rest_response_404); RUN(unknown_event); RUN(malformed_json);
	RUN(too_many_tokens); RUN(long_name_truncated); RUN(escapes_decoded);
	RUN(args_extra_ignored); RUN(skip_arrays_of_empty_objects); RUN(skip_empty_containers); RUN(path_not_tree_wide); RUN(request_plain);
	RUN(request_two_media); RUN(request_body_escaped);
	RUN(request_escapes_all_strings); RUN(request_too_small);
	return t_exit();
}
