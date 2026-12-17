#include "t.h"
#include "calllog.h"
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>

static void init_tz(void) { setenv("TZ", "UTC", 1); tzset(); }

T(row_answered)
{
	struct call_record r = { .start = 1797214205, .dir = "in", .number = "0700000001", .ext = "100",
		.result = "answered", .talk_s = 42, .cause = "16" };
	char b[160];
	CHECK(calllog_format(&r, b, sizeof b) == (int)strlen("2026-12-14 02:10:05,in,0700000001,100,answered,42,16,\n"));
	CHECK_STR(b, "2026-12-14 02:10:05,in,0700000001,100,answered,42,16,\n");
}

T(row_withheld)
{
	struct call_record r = { .start = 1797214205, .dir = "in", .number = "", .ext = "",
		.result = "missed", .talk_s = 0, .cause = "", .note = "forwarded" };
	char b[160];
	CHECK(calllog_format(&r, b, sizeof b) > 0);
	CHECK_STR(b, "2026-12-14 02:10:05,in,-,-,missed,0,-,forwarded\n");
}

T(row_refused)
{
	struct call_record r = { .start = 1797214205, .dir = "out", .number = "0700000002", .ext = "101",
		.result = "refused-paused", .talk_s = 0, .cause = "21" };
	char b[160];
	calllog_format(&r, b, sizeof b);
	CHECK_STR(b, "2026-12-14 02:10:05,out,0700000002,101,refused-paused,0,21,\n");
}

T(row_too_small)
{
	struct call_record r = { .start = 1797214205, .dir = "in", .number = "0700000001", .ext = "100",
		.result = "answered", .talk_s = 42, .cause = "16" };
	char b[160];
	int len = (int)strlen("2026-12-14 02:10:05,in,0700000001,100,answered,42,16,\n");
	CHECK(calllog_format(&r, b, len) == -1);        /* no room for the NUL */
	CHECK(calllog_format(&r, b, len + 1) == len);   /* exact fit */
	CHECK(calllog_format(&r, b, 5) == -1);
	CHECK(calllog_format(&r, b, 0) == -1);
}

/* M5: the Calls page parses this file as strict 8-column CSV, so a text
 * field holding , CR or LF is refused here (the caller then logs to
 * syslog), not trusted to the validation upstream. */
T(row_refuses_csv_breakers)
{
	const char *bad[] = { ",", "\r", "\n", "a,b", "07\n00" };
	char b[160];
	for (int i = 0; i < 5; i++) {
		struct call_record r = { .start = 1797214205, .dir = "in", .number = "0700000001", .ext = "100",
			.result = "answered", .talk_s = 1, .cause = "16", .note = "" };
		snprintf(r.number, sizeof r.number, "%s", bad[i]);
		CHECK(calllog_format(&r, b, sizeof b) == -1);
		snprintf(r.number, sizeof r.number, "0700000001");
		snprintf(r.ext, sizeof r.ext, "%s", bad[i]);
		CHECK(calllog_format(&r, b, sizeof b) == -1);
		snprintf(r.ext, sizeof r.ext, "100");
		snprintf(r.dir, sizeof r.dir, "%s", bad[i][0] == 'a' || bad[i][0] == '0' ? "i," : bad[i]);
		CHECK(calllog_format(&r, b, sizeof b) == -1);
		snprintf(r.dir, sizeof r.dir, "in");
		snprintf(r.result, sizeof r.result, "%s", bad[i]);
		CHECK(calllog_format(&r, b, sizeof b) == -1);
		snprintf(r.result, sizeof r.result, "answered");
		snprintf(r.cause, sizeof r.cause, "%s", bad[i]);
		CHECK(calllog_format(&r, b, sizeof b) == -1);
		snprintf(r.cause, sizeof r.cause, "16");
		snprintf(r.note, sizeof r.note, "%s", bad[i]);
		CHECK(calllog_format(&r, b, sizeof b) == -1);
		snprintf(r.note, sizeof r.note, "modem-reset");
		CHECK(calllog_format(&r, b, sizeof b) > 0);   /* clean again */
	}
}

T(append_ok)
{
	char path[] = "/tmp/test_calllog_XXXXXX";
	int fd = mkstemp(path);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	close(fd);
	CHECK(calllog_append(path, "row one\n") == 0);
	CHECK(calllog_append(path, "row two\n") == 0);
	char got[64] = "";
	FILE *f = fopen(path, "r");
	CHECK(f != NULL);
	if (f) {
		size_t n = fread(got, 1, sizeof got - 1, f);
		got[n] = 0;
		fclose(f);
	}
	CHECK_STR(got, "row one\nrow two\n");
	unlink(path);
}

T(append_fails)
{
	CHECK(calllog_append("/nonexistent-dir/calls.csv", "x\n") == -1);
}

T(mail_text)
{
	struct call_record r = { .start = 1797214205, .dir = "in", .number = "0700000001", .result = "missed" };
	char s[96], b[160];
	missed_mail(&r, s, sizeof s, b, sizeof b);
	CHECK_STR(s, "Missed call from 0700000001");
	CHECK_STR(b, "Missed call on the mobile line at 2026-12-14 02:10:05 from 0700000001.");

	r.number[0] = 0;
	missed_mail(&r, s, sizeof s, b, sizeof b);
	CHECK_STR(s, "Missed call from a withheld number");
	CHECK_STR(b, "Missed call on the mobile line at 2026-12-14 02:10:05 from a withheld number.");

	strcpy(r.number, "-");
	missed_mail(&r, s, sizeof s, b, sizeof b);
	CHECK_STR(s, "Missed call from a withheld number");
	CHECK_STR(b, "Missed call on the mobile line at 2026-12-14 02:10:05 from a withheld number.");
}

T(mail_argv)
{
	const char *a[7];
	missed_mail_argv("/usr/bin/house-notify", "subj", "body", a);
	CHECK_STR(a[0], "/usr/bin/house-notify");
	CHECK_STR(a[1], "notice");
	CHECK_STR(a[2], "missed-call");
	CHECK_STR(a[3], "0");
	CHECK_STR(a[4], "subj");
	CHECK_STR(a[5], "body");
	CHECK(a[6] == NULL);
}

int main(void)
{
	init_tz();
	RUN(row_answered);
	RUN(row_withheld);
	RUN(row_refused);
	RUN(row_too_small);
	RUN(row_refuses_csv_breakers);
	RUN(append_ok);
	RUN(append_fails);
	RUN(mail_text);
	RUN(mail_argv);
	return t_exit();
}
