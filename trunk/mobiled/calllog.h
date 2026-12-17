/* Call-log rows (/srv/log/mobiletrunk/calls.csv) and missed-call mail text.
 * Pure formatting plus one append helper; nothing here logs or spawns. */
#ifndef CALLLOG_H
#define CALLLOG_H
#include <stddef.h>
#include <time.h>

struct call_record {
	time_t start;
	char dir[4];
	char number[24];
	char ext[33];
	char result[16];
	int talk_s;
	char cause[8];
	char note[16];
};

/* One CSV row ending "\n" (local time, no quoting). Returns the length
 * written, or -1 if it does not fit n (never a truncated row) or a text
 * field holds ',', '\r' or '\n' (never a row that breaks the columns). */
int calllog_format(const struct call_record *r, char *buf, size_t n);

/* Append row with one write() (O_APPEND|O_CREAT, 0640). 0, or -1 on any
 * failure including a short write; the caller then falls back to syslog. */
int calllog_append(const char *path, const char *row);

/* Missed-call mail text; number "" or "-" reads as a withheld number. */
void missed_mail(const struct call_record *r, char *subject, size_t sn, char *body, size_t bn);

/* argv for execv: {notify, "notice", "missed-call", "0", subject, body, NULL}. */
void missed_mail_argv(const char *notify, const char *subject, const char *body, const char *argv[7]);
#endif
