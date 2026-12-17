#include "calllog.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *dash_if_empty(const char *s)
{
	return *s ? s : "-";
}

static int fmt_start(time_t t, char *out, size_t n)
{
	struct tm tm;
	if (!localtime_r(&t, &tm))
		return -1;
	return strftime(out, n, "%Y-%m-%d %H:%M:%S", &tm) ? 0 : -1;
}

static int withheld(const char *num)
{
	return !*num || strcmp(num, "-") == 0;
}

/* A field that would break the 8-column CSV (M5). */
static int csv_unsafe(const char *s)
{
	return s[strcspn(s, ",\r\n")] != 0;
}

int calllog_format(const struct call_record *r, char *buf, size_t n)
{
	char ts[24];
	if (n)
		buf[0] = 0;
	if (!n || fmt_start(r->start, ts, sizeof ts) < 0)
		return -1;
	if (csv_unsafe(r->dir) || csv_unsafe(r->number) || csv_unsafe(r->ext) || csv_unsafe(r->result) ||
	    csv_unsafe(r->cause) || csv_unsafe(r->note))
		return -1;
	int len = snprintf(buf, n, "%s,%s,%s,%s,%s,%d,%s,%s\n", ts, r->dir,
			   dash_if_empty(r->number), dash_if_empty(r->ext), r->result,
			   r->talk_s, dash_if_empty(r->cause), r->note);
	if (len < 0 || (size_t)len >= n) {
		buf[0] = 0;
		return -1;
	}
	return len;
}

int calllog_append(const char *path, const char *row)
{
	size_t len = strlen(row);
	int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0640);
	if (fd < 0)
		return -1;
	ssize_t w = write(fd, row, len);
	int ok = w >= 0 && (size_t)w == len;
	if (close(fd) < 0)
		ok = 0;
	return ok ? 0 : -1;
}

void missed_mail(const struct call_record *r, char *subject, size_t sn, char *body, size_t bn)
{
	char ts[24];
	const char *who = withheld(r->number) ? "a withheld number" : r->number;
	if (fmt_start(r->start, ts, sizeof ts) < 0)
		strcpy(ts, "unknown time");
	if (sn)
		snprintf(subject, sn, "Missed call from %s", who);
	if (bn)
		snprintf(body, bn, "Missed call on the mobile line at %s from %s.", ts, who);
}

void missed_mail_argv(const char *notify, const char *subject, const char *body, const char *argv[7])
{
	argv[0] = notify;
	argv[1] = "notice";
	argv[2] = "missed-call";
	argv[3] = "0";
	argv[4] = subject;
	argv[5] = body;
	argv[6] = NULL;
}
