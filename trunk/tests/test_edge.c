#include "t.h"
#include "edge.h"
#include "linebuf.h"

T(edge_ring)            { struct edge_msg m; CHECK(edge_parse("RING 0700000001", &m) == E_RING); CHECK_STR(m.a, "0700000001"); }
T(edge_withheld)        { struct edge_msg m; CHECK(edge_parse("RING -", &m) == E_RING); CHECK_STR(m.a, "-"); }
T(edge_bad_number)      { struct edge_msg m; CHECK(edge_parse("RING 07;reboot", &m) == E_UNKNOWN);
                          CHECK(edge_parse("RING 070000000100000000001", &m) == E_UNKNOWN);   /* 21 chars */
                          CHECK(edge_parse("RING 07000000010000000000", &m) == E_RING);        /* 20 chars */
                          CHECK(edge_parse("RING", &m) == E_UNKNOWN);
                          CHECK(edge_parse("RING +447", &m) == E_RING); }
T(edge_dial)            { struct edge_msg m; CHECK(edge_parse("DIAL 0700000001 202", &m) == E_DIAL);
                          CHECK_STR(m.a, "0700000001"); CHECK_STR(m.b, "202");
                          CHECK(edge_parse("DIAL 0700000001 20,2", &m) == E_UNKNOWN);
                          CHECK(edge_parse("DIAL 0700000001", &m) == E_UNKNOWN);
                          CHECK(edge_parse("DIAL 0700000001 202 x", &m) == E_UNKNOWN); }
T(edge_refused)         { struct edge_msg m; CHECK(edge_parse("REFUSED 0044123 100 paused", &m) == E_REFUSED);
                          CHECK_STR(m.c, "paused"); CHECK(edge_parse("REFUSED 0044123 100 maybe", &m) == E_UNKNOWN);
                          CHECK(edge_parse("REFUSED 0044123 100 busy", &m) == E_REFUSED);
                          CHECK(edge_parse("REFUSED 0044123 100 outage", &m) == E_REFUSED);
                          CHECK(edge_parse("REFUSED 0044123 100 rule", &m) == E_REFUSED); }
T(edge_wan)             { struct edge_msg m; CHECK(edge_parse("WAN lte", &m) == E_WAN); CHECK(edge_parse("WAN up", &m) == E_UNKNOWN);
                          CHECK(edge_parse("WAN fibre", &m) == E_WAN); CHECK(edge_parse("WAN none", &m) == E_WAN); }
T(edge_state)           { struct edge_msg m; CHECK(edge_parse("STATE idle", &m) == E_STATE); CHECK(edge_parse("STATE busy", &m) == E_STATE);
                          CHECK(edge_parse("STATE ringing", &m) == E_UNKNOWN); CHECK(edge_parse("STATE", &m) == E_UNKNOWN); }
T(edge_dtmf)            { struct edge_msg m; CHECK(edge_parse("DTMF #", &m) == E_DTMF);
                          CHECK(edge_parse("DTMF 55", &m) == E_UNKNOWN); CHECK(edge_parse("DTMF A", &m) == E_UNKNOWN);
                          CHECK(edge_parse("DTMF *", &m) == E_DTMF); CHECK(edge_parse("DTMF 9", &m) == E_DTMF); }
T(edge_hangup_failed)   { struct edge_msg m; CHECK(edge_parse("HANGUP", &m) == E_HANGUP); CHECK_STR(m.a, "");
                          CHECK(edge_parse("HANGUP failed", &m) == E_HANGUP); CHECK_STR(m.a, "failed");
                          CHECK(edge_parse("HANGUP busy", &m) == E_UNKNOWN); }
T(edge_answer_ext)      { struct edge_msg m; CHECK(edge_parse("ANSWER 100", &m) == E_ANSWER);
                          CHECK(edge_parse("ANSWER abcdefghijklmnopqrstuvwxyz012345", &m) == E_ANSWER);   /* 32 */
                          CHECK(edge_parse("ANSWER abcdefghijklmnopqrstuvwxyz0123456", &m) == E_UNKNOWN); /* 33 */
                          CHECK(edge_parse("ANSWER 1;0", &m) == E_UNKNOWN); }
T(edge_misc)            { struct edge_msg m; CHECK(edge_parse("HELLO 1", &m) == E_HELLO); CHECK(edge_parse("HELLO 12345", &m) == E_UNKNOWN);
                          CHECK(edge_parse("HELLO x", &m) == E_UNKNOWN);
                          CHECK(edge_parse("END 16", &m) == E_END); CHECK(edge_parse("END 1234", &m) == E_UNKNOWN);
                          CHECK(edge_parse("END -", &m) == E_END);
                          CHECK(edge_parse("ERR nosim", &m) == E_ERR); CHECK(edge_parse("ERR No1", &m) == E_UNKNOWN);
                          CHECK(edge_parse("WAITING 0700", &m) == E_WAITING); CHECK(edge_parse("WAITING x", &m) == E_UNKNOWN);
                          CHECK(edge_parse("ALERTING", &m) == E_ALERTING); CHECK(edge_parse("ALERTING x", &m) == E_UNKNOWN);
                          CHECK(edge_parse("ACTIVE", &m) == E_ACTIVE); CHECK(edge_parse("REJECTWAIT", &m) == E_REJECTWAIT);
                          CHECK(edge_parse("BOGUS", &m) == E_UNKNOWN); CHECK(edge_parse("", &m) == E_UNKNOWN);
                          CHECK(edge_parse("RING  1", &m) == E_UNKNOWN); CHECK(edge_parse("ring 1", &m) == E_UNKNOWN); }

static void roundtrip_one(const char *line)
{
	struct edge_msg m, m2;
	char buf[256];
	enum edge_kind k = edge_parse(line, &m);
	CHECK(k != E_UNKNOWN);
	int n = edge_format(&m, buf, sizeof buf);
	CHECK(n > 0 && (size_t)n == strlen(buf) && buf[n - 1] == '\n');
	if (n > 0) buf[n - 1] = 0;
	CHECK_STR(buf, line);
	CHECK(edge_parse(buf, &m2) == k);
	CHECK(m2.kind == m.kind);
	CHECK_STR(m2.a, m.a); CHECK_STR(m2.b, m.b); CHECK_STR(m2.c, m.c);
}

T(edge_roundtrip)
{
	static const char *const lines[] = {
		"HELLO 1", "STATE idle", "STATE busy", "WAN fibre", "WAN lte", "WAN none",
		"RING 0700000001", "RING -", "ALERTING", "ACTIVE", "END 16", "END -",
		"WAITING +447000000000", "ERR nosim", "ANSWER 100",
		"ANSWER abcdefghijklmnopqrstuvwxyz012345",
		"DIAL 0700000001 202", "HANGUP", "HANGUP failed", "REJECTWAIT",
		"DTMF #", "REFUSED 0044123 100 paused",
	};
	for (size_t i = 0; i < sizeof lines / sizeof *lines; i++) roundtrip_one(lines[i]);
	char small[4];
	struct edge_msg m; edge_parse("RING 0700000001", &m);
	CHECK(edge_format(&m, small, sizeof small) < 0);
	CHECK_STR(wan_name(WAN_FIBRE), "fibre"); CHECK_STR(wan_name(WAN_LTE), "lte"); CHECK_STR(wan_name(WAN_NONE), "none");
}

struct sink { char lines[8][1100]; int n; };
static void collect(const char *line, void *ctx)
{
	struct sink *s = ctx;
	if (s->n < 8) { strncpy(s->lines[s->n], line, sizeof s->lines[0] - 1); s->lines[s->n][sizeof s->lines[0] - 1] = 0; }
	s->n++;
}

T(linebuf_partial_crlf)
{
	struct linebuf lb = {0}; struct sink s = {0};
	linebuf_feed(&lb, "RI", 2, collect, &s);
	CHECK(s.n == 0);
	const char rest[] = "NG -\r\nEND 16\n";
	linebuf_feed(&lb, rest, sizeof rest - 1, collect, &s);
	CHECK(s.n == 2);
	CHECK_STR(s.lines[0], "RING -"); CHECK_STR(s.lines[1], "END 16");
	linebuf_feed(&lb, "\r\n\n\r", 4, collect, &s);   /* empty lines are not delivered */
	CHECK(s.n == 2);
}

T(linebuf_overlong)
{
	struct linebuf lb = {0}; struct sink s = {0};
	char x[2000]; memset(x, 'x', sizeof x);
	linebuf_feed(&lb, x, sizeof x, collect, &s);
	linebuf_feed(&lb, "\nOK\n", 4, collect, &s);
	CHECK(s.n == 1); CHECK_STR(s.lines[0], "OK");
	/* boundary: 1023 bytes delivered, 1024 dropped */
	struct sink b = {0}; memset(x, 'y', 1023);
	linebuf_feed(&lb, x, 1023, collect, &b); linebuf_feed(&lb, "\n", 1, collect, &b);
	CHECK(b.n == 1 && strlen(b.lines[0]) == 1023);
	memset(x, 'z', 1024);
	linebuf_feed(&lb, x, 1024, collect, &b); linebuf_feed(&lb, "\n", 1, collect, &b);
	CHECK(b.n == 1);
}

int main(void)
{
	RUN(edge_ring); RUN(edge_withheld); RUN(edge_bad_number); RUN(edge_dial);
	RUN(edge_refused); RUN(edge_wan); RUN(edge_state); RUN(edge_dtmf);
	RUN(edge_hangup_failed); RUN(edge_answer_ext); RUN(edge_misc);
	RUN(edge_roundtrip); RUN(linebuf_partial_crlf); RUN(linebuf_overlong);
	return t_exit();
}
