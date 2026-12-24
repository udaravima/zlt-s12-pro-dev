/* The restart asked for by phone; see asked.h. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "asked.h"
#include "facts.h"
#include "fileio.h"
#include "hclog.h"
#include "tell.h"

/* modem-restart's exit codes */
enum { RC_DONE = 0, RC_FAILED = 1, RC_REFUSED = 2, RC_CALL_UP = 3 };
#define RC_NOT_RUN	127	/* hc_start()'s */
#define HUNG_S		1800	/* it takes some minutes; then nobody waits for it any more */

static const struct hc_paths *paths;
static struct restart rs;
static struct {
	pid_t pid;		/* modem-restart, 0 = not running */
	int64_t start_s;	/* running time at its start */
	char at[16];		/* " at HH:MM" of its start, or empty */
	char phone[25];		/* whose call asked */
	char before[160];	/* last-restart before this try, empty = none */
} run;

/* Never 0 again once it could be read: what waits must not wait for ever. */
static int64_t now_s(void)
{
	static int64_t last;
	int64_t up = hc_uptime(paths);

	if (up > 0)
		last = up;
	return last;
}

void asked_open(const struct hc_paths *p)
{
	paths = p;
	rs.last_done_s = facts_last_done(&p->facts);
}

enum ask_result asked_can(void)
{
	return restart_can(&rs, now_s());
}

void asked_for(const char *person, const char *phone)
{
	restart_ask(&rs, person, now_s());
	snprintf(run.phone, sizeof run.phone, "%s", phone);
	run.at[0] = '\0';	/* it was the time of the one before */
}

bool asked_busy(void)
{
	return rs.waiting;
}

static void save(const char *res)
{
	char text[160], boot[64];

	if (hc_boot_id(paths, boot, sizeof boot))
		boot[0] = '\0';
	snprintf(text, sizeof text, "up=%lld\nboot=%s\nres=%s\n", (long long)now_s(), boot, res);
	if (!boot[0] || hc_put_file(paths->last_restart, 0600, text))
		hc_log(LOG_ERR, "can't write %s", paths->last_restart);
}

/* Before a try: if this program is gone before its end, the 15 minutes count
 * from here. */
static void save_started(void)
{
	if (hc_read_short(paths->last_restart, run.before, sizeof run.before) < 0)
		run.before[0] = '\0';
	save("started");
}

/* After a try that did nothing: last-restart as it was. */
static void take_back_started(void)
{
	if (run.before[0] ? hc_put_file(paths->last_restart, 0600, run.before)
			  : unlink(paths->last_restart) && errno != ENOENT)
		hc_log(LOG_ERR, "can't take back %s", paths->last_restart);
}

static void not_done(const char *result, const char *why)
{
	char text[200], subject[80], body[200];

	hc_log(LOG_WARNING, "restart %s, asked by %s: %s", result, rs.name, why);
	save(result);
	tell_row(rs.name, run.phone, "restart", result);
	snprintf(text, sizeof text, "House modem not restarted%s (asked by %s): %s.", run.at, rs.name, why);
	tell_text(text);
	/* modem-restart sends none then, and the voice has promised one */
	snprintf(subject, sizeof subject, "Modem not restarted, as %s asked", rs.name);
	snprintf(body, sizeof body, "%s asked for it by phone. It was not done%s: %s.", rs.name, run.at, why);
	tell_mail("housecall-restart", subject, body);
}

/* Nobody knows how it went, and modem-restart may not have sent its mail. */
static void mail_no_result(bool ended)
{
	char subject[80], body[320], how[48];

	if (ended)
		snprintf(how, sizeof how, "ended without a known result");
	else
		snprintf(how, sizeof how, "has not ended after %d minutes", HUNG_S / 60);
	snprintf(subject, sizeof subject, "Modem restart, asked by %s: result not known", rs.name);
	snprintf(body, sizeof body, "%s asked for it by phone. It was started%s and %s. Check the modem: run "
		 "\"modem-restart status\" on the router. If calls and 4G stay dead, switch the router's power "
		 "off and on.", rs.name, run.at, how);
	tell_mail("housecall-restart", subject, body);
}

/* ended: by itself, so that last-result can be about it */
static void done(bool worked, bool ended)
{
	const char *result = worked ? "ok" : "failed";
	char text[200];
	struct facts f;

	facts_read(&paths->facts, &f);
	/* last-result may be of an earlier restart, if this one couldn't write it */
	bool known = ended && f.last == (worked ? LR_OK : LR_FAILED) && f.up_s - f.last_ago_s >= run.start_s;
	if (worked && known && !(f.last_lte_back && f.last_sms_back))
		result = f.last_lte_back ? "ok-no-texts" : f.last_sms_back ? "ok-no-4g" : "ok-neither";
	hc_log(LOG_NOTICE, "restart %s, asked by %s%s", result, rs.name, known ? "" : "; no details");
	save(known ? "done" : worked ? "no-details" : "failed");
	tell_row(rs.name, run.phone, "restart", result);
	if (worked)
		snprintf(text, sizeof text, "House modem restarted%s, as %s asked. %s", run.at, rs.name,
			 known && !f.last_lte_back ? "4G is still not back." : "The house is still offline.");
	else
		snprintf(text, sizeof text, "House modem restart%s, asked by %s, didn't work.%s", run.at, rs.name,
			 known ? " The modem is still running." : "");
	/* Without the modem a text would wait, and go out once the fault is gone. */
	if (!(known && f.last_gone))
		tell_text(text);
	/* Exit 0 comes after its mail, also when it couldn't write last-result. */
	if (!known && !worked)
		mail_no_result(ended);
}

static void ended(int rc)
{
	restart_done(&rs, rc == RC_NOT_RUN ? RC_REFUSED : rc, now_s());
	switch (rc) {
	case RC_CALL_UP:
		take_back_started();
		hc_log(LOG_NOTICE, "restart put off, a call is up");
		break;
	case RC_REFUSED:
		not_done("refused", "the modem is missing or another restart was running");
		break;
	case RC_NOT_RUN:
		not_done("refused", "the program that restarts it could not be started");
		break;
	default:
		done(rc == RC_DONE, true);
	}
}

/* modem-restart hangs. It isn't killed: it may be in the middle of something. */
static void forget(void)
{
	hc_log(LOG_ERR, "modem-restart, process %ld, has not ended after %d minutes: no longer waiting for it",
	       (long)run.pid, HUNG_S / 60);
	run.pid = 0;
	restart_done(&rs, RC_FAILED, now_s());
	done(false, false);
}

void asked_step(bool call_up)
{
	char reason[48];
	char *argv[] = { (char *)paths->modem_restart, "restart", "--reason", reason, NULL };

	if (run.pid) {
		if (now_s() - run.start_s >= HUNG_S)
			forget();
		return;
	}
	switch (restart_tick(&rs, now_s(), call_up)) {
	case RS_NOTHING:
		break;
	case RS_RUN:
		run.start_s = now_s();
		tell_at(run.at, sizeof run.at, "%H:%M");
		snprintf(reason, sizeof reason, "asked by phone: %s", rs.name);
		hc_log(LOG_NOTICE, "restarting the modem, %s", reason);
		save_started();
		run.pid = hc_start(argv);
		if (run.pid < 0) {
			run.pid = 0;
			ended(RC_NOT_RUN);
		}
		break;
	case RS_GIVE_UP:
		not_done("gave-up", "calls kept the line busy");
		break;
	}
}

bool asked_ended(pid_t pid, int status)
{
	int rc = RC_FAILED;	/* killed, or a code it doesn't have: it may have got anywhere */

	if (!run.pid || pid != run.pid)
		return false;
	run.pid = 0;
	if (WIFEXITED(status) && (WEXITSTATUS(status) <= RC_CALL_UP || WEXITSTATUS(status) == RC_NOT_RUN))
		rc = WEXITSTATUS(status);
	ended(rc);
	return true;
}

void asked_stop(void)
{
	if (run.pid)
		hc_log(LOG_WARNING, "stopping while a restart is running: its result will not be recorded");
	else if (rs.waiting)
		not_done("gave-up", "the phone menu was stopped");
}
