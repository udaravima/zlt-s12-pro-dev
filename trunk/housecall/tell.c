/* See tell.h. */
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "hclog.h"
#include "history.h"
#include "tell.h"

#define ROWS_MAX	16	/* two calls can't make more in one turn */
#define SENDING_MAX	8

static const struct hc_paths *paths;
static struct hist_row rows[ROWS_MAX];
static int nrows;
static struct { pid_t pid; bool mail; } sending[SENDING_MAX];	/* pid 0 = free */

void tell_open(const struct hc_paths *p)
{
	paths = p;
}

static bool clock_set(void)
{
	return !access(paths->clock_set, F_OK);
}

static void local_time(char *out, size_t cap, const char *format)
{
	time_t t = time(NULL);
	struct tm tm;

	if (!localtime_r(&t, &tm) || !strftime(out, cap, format, &tm))
		out[0] = '\0';
}

void tell_row(const char *person, const char *phone, const char *what, const char *result)
{
	struct hist_row *r;

	if (nrows == ROWS_MAX)
		tell_rows();
	r = &rows[nrows++];
	local_time(r->time, sizeof r->time, "%Y-%m-%d %H:%M:%S");
	snprintf(r->clock, sizeof r->clock, "%s", clock_set() ? "ok" : "unset");
	snprintf(r->person, sizeof r->person, "%s", person);
	snprintf(r->phone, sizeof r->phone, "%s", phone);
	snprintf(r->what, sizeof r->what, "%s", what);
	snprintf(r->result, sizeof r->result, "%s", result);
}

void tell_rows(void)
{
	for (int i = 0; i < nrows; i++)
		if (history_add(paths->history, &rows[i]))
			hc_log(LOG_WARNING, "not in the history, the file can't be written: %s: %s %s",
			       rows[i].person[0] ? rows[i].person : "unknown", rows[i].what, rows[i].result);
	nrows = 0;
}

void tell_at(char *out, size_t cap, const char *format)
{
	char now[32];

	out[0] = '\0';
	local_time(now, sizeof now, format);
	if (now[0] && clock_set())
		snprintf(out, cap, " at %s", now);
}

static void house_notify(char *const argv[], bool mail)
{
	pid_t pid = hc_start(argv);
	int i = 0;

	if (pid < 0) {
		hc_log(LOG_ERR, "no %s, house-notify can't be started: %m", mail ? "mail" : "text");
		return;
	}
	while (i < SENDING_MAX && sending[i].pid)
		i++;
	if (i < SENDING_MAX) {		/* else only its end isn't logged */
		sending[i].pid = pid;
		sending[i].mail = mail;
	}
}

void tell_mail(const char *key, const char *subject, const char *body)
{
	char *argv[] = { (char *)paths->notify, "notice", (char *)key, "0", (char *)subject, (char *)body, NULL };

	house_notify(argv, true);
}

void tell_text(const char *message)
{
	char *argv[] = { (char *)paths->notify, "offline-text", (char *)message, NULL };

	house_notify(argv, false);
}

void tell_ended(pid_t pid, int status)
{
	int rc = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);

	for (int i = 0; i < SENDING_MAX; i++) {
		if (sending[i].pid != pid)
			continue;
		sending[i].pid = 0;
		if (sending[i].mail) {
			if (rc)
				hc_log(LOG_WARNING, "a mail could not be queued: house-notify ended with %d", rc);
		} else if (rc == 0)
			hc_log(LOG_NOTICE, "the house is offline: a text is on its way");
		else if (rc == 1)
			hc_log(LOG_WARNING, "the house is offline, but nobody could be texted");
		else if (rc == 3)
			hc_log(LOG_NOTICE, "no text, the house is online");
		else
			hc_log(LOG_WARNING, "no text: house-notify ended with %d", rc);
		return;
	}
}
