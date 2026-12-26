#include "t.h"
#include "rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* Write text to a temp file, load it, remove it. Returns conf_load's result. */
static int load_text(const char *text, struct mt_conf *c)
{
	char path[] = "/tmp/test_rules_XXXXXX";
	int fd = mkstemp(path);
	if (fd < 0) return -99;
	FILE *f = fdopen(fd, "w");
	fputs(text, f);
	fclose(f);
	int r = conf_load(path, c);
	unlink(path);
	return r;
}

T(conf_fixture)
{
	struct mt_conf c;
	CHECK(conf_load("tests/fixtures/mobiletrunk.conf", &c) == 0);
	CHECK(!c.enabled);
	CHECK_STR(c.second, "202");
	CHECK(!c.second_rejected);
	CHECK_STR(c.fibre, "pppoe-wan");
	CHECK(c.nemergency == 2);
	CHECK_STR(c.emergency[0], "119");
	CHECK_STR(c.emergency[1], "110");
}

/* Off unless the file says 1: the phone menu must not turn itself on. */
T(conf_house_menu)
{
	struct mt_conf c;
	const char *no[] = { "0", "on", "true", "yes", "01", "1 ", "" };
	CHECK(load_text("config trunk 'main'\n\toption house_menu '1'\n", &c) == 0);
	CHECK(c.house_menu);
	for (size_t i = 0; i < sizeof no / sizeof *no; i++) {
		char buf[96];
		snprintf(buf, sizeof buf, "config trunk 'main'\n\toption house_menu '%s'\n", no[i]);
		CHECK(load_text(buf, &c) == 0); CHECK(!c.house_menu);
	}
	CHECK(load_text("config trunk 'main'\n", &c) == 0); CHECK(!c.house_menu);
	CHECK(load_text("config trunk 'other'\n\toption house_menu '1'\n", &c) == 0); CHECK(!c.house_menu);
	c.house_menu = true; CHECK(conf_load("/nonexistent", &c) == 1); CHECK(!c.house_menu);
	c.house_menu = true; CHECK(conf_load("/tmp", &c) == -1); CHECK(!c.house_menu);
}

T(conf_missing)
{
	struct mt_conf c;
	CHECK(conf_load("/nonexistent", &c) == 1);
	CHECK(c.enabled); CHECK_STR(c.second, ""); CHECK(!c.second_rejected);
	CHECK_STR(c.fibre, "isp_internet_wan"); CHECK(c.nemergency == 4);
	CHECK_STR(c.emergency[0], "119"); CHECK_STR(c.emergency[1], "110");
	CHECK_STR(c.emergency[2], "1990"); CHECK_STR(c.emergency[3], "112");
}

T(conf_unreadable)
{
	struct mt_conf c;
	CHECK(conf_load("/tmp", &c) == -1);   /* a directory: exists, cannot be read */
	CHECK(c.enabled); CHECK(c.nemergency == 4); CHECK_STR(c.fibre, "isp_internet_wan");
}

T(conf_bad_second)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n\toption second '202,20,U(x)'\n", &c) == 0);
	CHECK_STR(c.second, ""); CHECK(c.second_rejected);
	CHECK(load_text("config trunk 'main'\n\toption second '202&203'\n", &c) == 0);
	CHECK_STR(c.second, ""); CHECK(c.second_rejected);
	CHECK(load_text("config trunk 'main'\n\toption second 'a23456789012345678901234567890123'\n", &c) == 0);
	CHECK_STR(c.second, ""); CHECK(c.second_rejected);
	CHECK(load_text("config trunk 'main'\n\toption second 'ext_1-b'\n", &c) == 0);
	CHECK_STR(c.second, "ext_1-b"); CHECK(!c.second_rejected);
	/* empty is simply "no second line", not a rejection */
	CHECK(load_text("config trunk 'main'\n\toption second ''\n", &c) == 0);
	CHECK_STR(c.second, ""); CHECK(!c.second_rejected);
}

T(conf_enabled_values)
{
	struct mt_conf c;
	const char *yes[] = { "1", "on", "true", "yes" }, *no[] = { "0", "off", "2", "", "enabled" };
	for (size_t i = 0; i < 4; i++) {
		char buf[96];
		snprintf(buf, sizeof buf, "config trunk 'main'\n\toption enabled '%s'\n", yes[i]);
		CHECK(load_text(buf, &c) == 0); CHECK(c.enabled);
	}
	for (size_t i = 0; i < 5; i++) {
		char buf[96];
		snprintf(buf, sizeof buf, "config trunk 'main'\n\toption enabled '%s'\n", no[i]);
		CHECK(load_text(buf, &c) == 0); CHECK(!c.enabled);
	}
}

T(conf_fibre)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n\toption fibre 'wan.6-x'\n", &c) == 0);
	CHECK_STR(c.fibre, "wan.6-x");
	CHECK(load_text("config trunk 'main'\n\toption fibre 'a b;c'\n", &c) == 0);
	CHECK_STR(c.fibre, "isp_internet_wan");
}

T(conf_emergency_replaces)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n\tlist emergency '999'\n", &c) == 0);
	CHECK(c.nemergency == 1); CHECK_STR(c.emergency[0], "999");   /* defaults gone */
	CHECK(dial_classify("119", &c) == DIAL_RULE);
	CHECK(dial_classify("999", &c) == DIAL_EMERGENCY);
	/* no list lines at all keeps the defaults */
	CHECK(load_text("config trunk 'main'\n\toption enabled '1'\n", &c) == 0);
	CHECK(c.nemergency == 4);
}

T(conf_emergency_invalid_and_cap)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n\tlist emergency '1'\n\tlist emergency '1234567'\n"
			"\tlist emergency '11a'\n\tlist emergency '999'\n", &c) == 0);
	CHECK(c.nemergency == 1); CHECK_STR(c.emergency[0], "999");
	CHECK(load_text("config trunk 'main'\n\tlist emergency '11'\n\tlist emergency '12'\n"
			"\tlist emergency '13'\n\tlist emergency '14'\n\tlist emergency '15'\n"
			"\tlist emergency '16'\n\tlist emergency '17'\n\tlist emergency '18'\n"
			"\tlist emergency '19'\n\toption second '5'\n", &c) == 0);
	CHECK(c.nemergency == 8); CHECK_STR(c.emergency[7], "18");   /* 9th ignored */
	CHECK(dial_classify("19", &c) == DIAL_RULE);
	CHECK_STR(c.second, "5");                                    /* file still loaded */
}

/* Task 5 (with M17): a repeated entry takes no slot, so it can't push a
 * later entry past the 8 kept (that one would be refused as `rule`). */
T(conf_emergency_duplicates_skipped)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n\tlist emergency '119'\n\tlist emergency '119'\n"
			"\tlist emergency '11'\n\tlist emergency '12'\n\tlist emergency '13'\n"
			"\tlist emergency '119'\n\tlist emergency '14'\n\tlist emergency '15'\n"
			"\tlist emergency '16'\n\tlist emergency '17'\n", &c) == 0);
	CHECK(c.nemergency == 8);
	CHECK_STR(c.emergency[0], "119"); CHECK_STR(c.emergency[1], "11");
	CHECK_STR(c.emergency[7], "17");
	CHECK(dial_classify("17", &c) == DIAL_EMERGENCY);
}

T(emergency_all_invalid_keeps_defaults)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n\tlist emergency '11;9'\n\tlist emergency 'x'\n", &c) == 0);
	CHECK(c.nemergency == 4);
	CHECK_STR(c.emergency[0], "119"); CHECK_STR(c.emergency[1], "110");
	CHECK_STR(c.emergency[2], "1990"); CHECK_STR(c.emergency[3], "112");
	CHECK(dial_classify("119", &c) == DIAL_EMERGENCY);
}

T(emergency_invalid_first_then_valid)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n\tlist emergency '11;9'\n\tlist emergency '911'\n", &c) == 0);
	CHECK(c.nemergency == 1); CHECK_STR(c.emergency[0], "911");
}

T(conf_syntax)
{
	struct mt_conf c;
	char longline[400];
	memset(longline, 'x', sizeof longline - 1); longline[sizeof longline - 1] = 0;
	char buf[1024];
	snprintf(buf, sizeof buf, "config trunk 'main'\n\toption fibre \"%s\"\n\toption second 7\n"
		 "option enabled 0 # off\r\n", longline);
	CHECK(load_text(buf, &c) == 0);
	CHECK_STR(c.fibre, "isp_internet_wan");   /* over-long line ignored */
	CHECK_STR(c.second, "7"); CHECK(!c.enabled);
	/* options before any section, or in another section, are ignored */
	CHECK(load_text("option second '1'\nconfig other 'main'\n\toption second '2'\n"
			"config trunk 'main'\n\toption fibre 'w'\n", &c) == 0);
	CHECK_STR(c.second, ""); CHECK_STR(c.fibre, "w");
}

T(ext_rules)
{
	CHECK(ext_valid("202")); CHECK(!ext_valid("202&203")); CHECK(!ext_valid(""));
	CHECK(!ext_valid("a23456789012345678901234567890123"));
	CHECK(ext_valid("a2345678901234567890123456789012"));
	CHECK(ext_valid("a_b-C")); CHECK(!ext_valid("20,2")); CHECK(!ext_valid("U(x)"));
	CHECK(!ext_valid("a b")); CHECK(!ext_valid("a\n"));
}

T(classify)
{
	struct mt_conf c; conf_load("/nonexistent", &c);
	CHECK(dial_classify("0700000001", &c) == DIAL_NORMAL);
	CHECK(dial_classify("070000000", &c) == DIAL_RULE);
	CHECK(dial_classify("0070000000", &c) == DIAL_RULE);
	CHECK(dial_classify("+447000000000", &c) == DIAL_RULE);
	CHECK(dial_classify("119", &c) == DIAL_EMERGENCY);
	CHECK(dial_classify("1990", &c) == DIAL_EMERGENCY);
	CHECK(dial_classify("911", &c) == DIAL_RULE);
	CHECK(dial_classify("", &c) == DIAL_RULE);
	CHECK(dial_classify("07000000011", &c) == DIAL_RULE);
	CHECK(dial_classify("070000000a", &c) == DIAL_RULE);
	CHECK(dial_classify("1190", &c) == DIAL_RULE);
	CHECK(dial_classify(NULL, &c) == DIAL_RULE);
}

T(decide_order)
{
	struct mt_conf c; conf_load("/nonexistent", &c);
	const char *n = "0700000001";
	/* rule beats all */
	c.enabled = false;
	CHECK(dial_decide("911", &c, true, WAN_LTE) == REF_RULE);
	CHECK(dial_decide("", &c, true, WAN_LTE) == REF_RULE);
	/* paused: normal refused, emergency goes out */
	CHECK(dial_decide(n, &c, false, WAN_FIBRE) == REF_PAUSED);
	CHECK(dial_decide("119", &c, false, WAN_FIBRE) == REF_NONE);
	CHECK(dial_decide("119", &c, false, WAN_LTE) == REF_NONE);
	CHECK(dial_decide(n, &c, true, WAN_LTE) == REF_PAUSED);   /* paused before busy/outage */
	c.enabled = true;
	/* busy applies to emergency too */
	CHECK(dial_decide(n, &c, true, WAN_FIBRE) == REF_BUSY);
	CHECK(dial_decide("119", &c, true, WAN_FIBRE) == REF_BUSY);
	CHECK(dial_decide(n, &c, true, WAN_LTE) == REF_BUSY);     /* busy before outage */
	/* outage: normal refused, emergency exempt */
	CHECK(dial_decide(n, &c, false, WAN_LTE) == REF_OUTAGE);
	CHECK(dial_decide("119", &c, false, WAN_LTE) == REF_NONE);
	CHECK(dial_decide(n, &c, false, WAN_NONE) == REF_NONE);
	CHECK(dial_decide(n, &c, false, WAN_FIBRE) == REF_NONE);
}

T(refusal_names)
{
	CHECK_STR(refusal_name(REF_BUSY), "busy"); CHECK_STR(refusal_name(REF_OUTAGE), "outage");
	CHECK_STR(refusal_name(REF_RULE), "rule"); CHECK_STR(refusal_name(REF_PAUSED), "paused");
}

T(direct_allow_matching)
{
	struct mt_conf c;
	CHECK(load_text("config trunk 'main'\n"
		"\tlist direct_allow '0700000001'\n"
		"\tlist direct_allow '+94700000002'\n"
		"\tlist direct_allow '123'\n", &c) == 0);
	CHECK(c.ndirect_allow == 2);
	CHECK(direct_allowed("0700000001", &c));
	CHECK(direct_allowed("700000001", &c));
	CHECK(direct_allowed("+94700000001", &c));
	CHECK(direct_allowed("700000002", &c));
	CHECK(!direct_allowed("0700000003", &c));
	CHECK(!direct_allowed("-", &c));
	CHECK(!direct_allowed("123", &c));
}

int main(void)
{
	RUN(conf_fixture); RUN(conf_house_menu); RUN(conf_missing); RUN(conf_unreadable); RUN(conf_bad_second);
	RUN(conf_enabled_values); RUN(conf_fibre); RUN(conf_emergency_replaces);
	RUN(conf_emergency_invalid_and_cap); RUN(emergency_all_invalid_keeps_defaults); RUN(conf_emergency_duplicates_skipped); RUN(emergency_invalid_first_then_valid); RUN(conf_syntax); RUN(ext_rules);
	RUN(classify); RUN(decide_order); RUN(refusal_names); RUN(direct_allow_matching);
	return t_exit();
}
