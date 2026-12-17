#include "t.h"
#include <string.h>
#include "at.h"

T(dsci_incoming)  { struct at_line l; CHECK(at_parse("^DSCI: 1,1,4,0,0,0700000001,161", &l) == AT_DSCI);
                    CHECK(l.id == 1 && l.dir == 1 && l.state == 4); CHECK_STR(l.num, "0700000001"); CHECK_STR(l.cause, ""); }
T(dsci_released)  { struct at_line l; at_parse("^DSCI: 1,1,6,0,0,0700000001,161,,16", &l); CHECK(l.state == 6); CHECK_STR(l.cause, "16"); }
T(dsci_withheld)  { struct at_line l; at_parse("^DSCI: 1,1,4,0,0,,128", &l); CHECK_STR(l.num, ""); }
T(dsci_injection) { struct at_line l; at_parse("^DSCI: 1,1,4,0,0,07;reboot,161", &l); CHECK_STR(l.num, ""); }
T(dsci_waiting)   { struct at_line l; at_parse("^DSCI: 2,1,5,0,0,0700000002,161", &l); CHECK(l.id == 2 && l.state == 5); }
T(dsci_outgoing)  { struct at_line l; at_parse("^DSCI: 1,0,3,0,0,0700000001,129", &l); CHECK(l.dir == 0 && l.state == 3); }
T(clip)           { struct at_line l; CHECK(at_parse("+CLIP: \"0700000001\",161,\"\",0,,0", &l) == AT_CLIP); CHECK_STR(l.num, "0700000001");
                    at_parse("+CLIP: \"\",128,\"\",0,,0", &l); CHECK_STR(l.num, ""); }
T(conn_and_ends)  { struct at_line l; CHECK(at_parse("^CONN: 1,0", &l) == AT_CONN && l.id == 1);
                    CHECK(at_parse("NO CARRIER", &l) == AT_NOCARRIER); CHECK(at_parse("BUSY", &l) == AT_BUSY);
                    CHECK(at_parse("NO ANSWER", &l) == AT_NOANSWER); }
T(cssi)           { struct at_line l; CHECK(at_parse("+CSSI: 2", &l) == AT_CSSI && l.cssi == 2); }
T(clcc)           { struct at_line l; CHECK(at_parse("+CLCC: 1,1,4,0,0,\"0700000001\",161", &l) == AT_CLCC && l.id == 1); }
T(ignored)        { struct at_line l; const char *s[] = { "^CEND: 1,,104,16", "+CMTI: \"SM\",3", "+CRING: VOICE", "RING", "OK", "^DSCI: garbage" };
                    for (int i = 0; i < 6; i++) CHECK(at_parse(s[i], &l) == AT_NONE); }
T(number_bounds)  { struct at_line l;
                    at_parse("^DSCI: 1,1,4,0,0,+447000000001,145", &l); CHECK_STR(l.num, "+447000000001");
                    at_parse("^DSCI: 1,1,4,0,0,07000000010000000000,161", &l); CHECK_STR(l.num, "07000000010000000000");   /* 20 */
                    at_parse("^DSCI: 1,1,4,0,0,070000000100000000001,161", &l); CHECK_STR(l.num, "");                      /* 21 */
                    at_parse("^DSCI: 1,1,4,0,0,+,161", &l); CHECK_STR(l.num, "");
                    at_parse("^DSCI: 1,1,4,0,0,07+1,161", &l); CHECK_STR(l.num, "");
                    at_parse("+CLIP: \"07;reboot\",161,\"\",0,,0", &l); CHECK_STR(l.num, ""); }
T(num_reset)      { struct at_line l; at_parse("^DSCI: 1,1,4,0,0,0700000001,161,,16", &l);
                    at_parse("^DSCI: 1,1,4,0,0,,128", &l); CHECK_STR(l.num, ""); CHECK_STR(l.cause, ""); }
T(cause_bad)      { struct at_line l;
                    at_parse("^DSCI: 1,1,6,0,0,0700000001,161,,1x", &l); CHECK_STR(l.cause, "");
                    at_parse("^DSCI: 1,1,6,0,0,0700000001,161,,12345678", &l); CHECK_STR(l.cause, "");
                    at_parse("^DSCI: 1,1,6,0,0,0700000001,161,,1234567", &l); CHECK_STR(l.cause, "1234567"); }
T(dsci_short)     { struct at_line l;
                    CHECK(at_parse("^DSCI: 1,1,4,0,0,0700000001", &l) == AT_NONE);
                    CHECK(at_parse("^DSCI: 1,x,4,0,0,0700000001,161", &l) == AT_NONE);
                    CHECK(at_parse("^DSCI: ,1,4,0,0,0700000001,161", &l) == AT_NONE);
                    CHECK(at_parse("", &l) == AT_NONE); }
T(clip_bad)       { struct at_line l;
                    CHECK(at_parse("+CLIP: 0700000001,161", &l) == AT_CLIP); CHECK_STR(l.num, "");
                    CHECK(at_parse("+CLIP: ", &l) == AT_CLIP); CHECK_STR(l.num, ""); }
T(long_line)      { struct at_line l; char b[600]; memset(b, '1', sizeof b); memcpy(b, "^DSCI: ", 7); b[599] = 0;
                    CHECK(at_parse(b, &l) == AT_NONE); }

int main(void)
{
	RUN(dsci_incoming); RUN(dsci_released); RUN(dsci_withheld); RUN(dsci_injection);
	RUN(dsci_waiting); RUN(dsci_outgoing); RUN(clip); RUN(conn_and_ends); RUN(cssi);
	RUN(clcc); RUN(ignored); RUN(number_bounds); RUN(num_reset); RUN(cause_bad);
	RUN(dsci_short); RUN(clip_bad); RUN(long_line);
	return t_exit();
}
