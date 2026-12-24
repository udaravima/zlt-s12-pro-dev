/* facts_read() against files in a scratch folder. */
#define _GNU_SOURCE
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "facts.h"
#include "t.h"

#define NOW 200000	/* the router's running time in every test that doesn't say */
#define ALL " internet fibre lte modem sms\n"	/* a tick that judged everything */

static char dir[] = "/tmp/test_facts.XXXXXX";
static char path[4][128];
static struct facts_paths paths;

static void put_bytes(const char *name, const char *data, size_t len)
{
	char p[160];
	FILE *f;

	snprintf(p, sizeof(p), "%s/%s", dir, name);
	f = fopen(p, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fwrite(data, 1, len, f);
	fclose(f);
}

static void put(const char *name, const char *text)
{
	put_bytes(name, text, strlen(text));
}

static void gone(const char *name)
{
	char p[160];

	snprintf(p, sizeof(p), "%s/%s", dir, name);
	unlink(p);
}

/* A house where all is well, as house-notify leaves it; no restart. */
static void world(void)
{
	gone("last-result");
	gone("last-restart");
	put("uptime", "200000.73 399000.10\n");
	put("boot_id", "boot-a\n");
	put("fibre.cur", "up 1700000000\n");
	put("internet.cur", "up 1700000000\n");
	put("lte.cur", "ok 1700000000\n");
	put("sms.cur", "ok 1700000000\n");
	put("fibre.up", "up 1000 boot-a\n");
	put("tick.up", "199990 boot-a" ALL);
}

static struct facts get(void)
{
	struct facts f;

	facts_read(&paths, &f);
	return f;
}

/* modem-restart's file, with the lines and texts of save_result */
static void mr(long long up, const char *boot, const char *res, const char *lte, const char *sms)
{
	char b[512];

	snprintf(b, sizeof(b), "up=%lld\nboot=%s\nkind=manual\nwho=manual\nres=%s\nlte=%s\nsms=%s\n",
		 up, boot, res, lte, sms);
	put("last-result", b);
}

static void own(long long up, const char *boot, const char *res)
{
	char b[256];

	snprintf(b, sizeof(b), "up=%lld\nboot=%s\nres=%s\n", up, boot, res);
	put("last-restart", b);
}

T(all_well)
{
	world();
	struct facts f = get();

	CHECK(f.fibre == F_GOOD && f.internet == F_GOOD && f.lte == F_GOOD && f.sms == F_GOOD);
	CHECK(f.fibre_for_s == NOW - 1000);
	CHECK(!f.stale);
	CHECK(f.last == LR_NONE);
	CHECK(f.up_s == NOW);
}

T(all_bad)
{
	world();
	put("fibre.cur", "down 1700000000\n");
	put("internet.cur", "down 1700000000\n");
	put("lte.cur", "broken 1700000000\n");
	put("sms.cur", "broken 1700000000\n");
	put("fibre.up", "down 192200 boot-a\n");
	struct facts f = get();

	CHECK(f.fibre == F_BAD && f.internet == F_BAD && f.lte == F_BAD && f.sms == F_BAD);
	CHECK(f.fibre_for_s == 7800);
}

T(each_key_has_its_own_words)
{
	world();
	put("fibre.cur", "ok 1700000000\n");
	put("internet.cur", "broken 1700000000\n");
	put("lte.cur", "up 1700000000\n");
	put("sms.cur", "down 1700000000\n");
	struct facts f = get();

	CHECK(f.fibre == F_UNKNOWN && f.internet == F_UNKNOWN);
	CHECK(f.lte == F_UNKNOWN && f.sms == F_UNKNOWN);
	CHECK(f.fibre_for_s == FOR_UNKNOWN);
}

T(missing_state_files)
{
	world();
	gone("fibre.cur");
	gone("internet.cur");
	gone("lte.cur");
	gone("sms.cur");
	struct facts f = get();

	CHECK(f.fibre == F_UNKNOWN && f.internet == F_UNKNOWN);
	CHECK(f.lte == F_UNKNOWN && f.sms == F_UNKNOWN);
}

T(odd_state_files)
{
	static const char *odd[] = {
		"", "\n", "up\n", "up \n", "up 1700000000", "up 17x\n", "up -5\n", "up +5\n",
		"up  5\n", " up 5\n", "UP 5\n", "upp 5\n", "u 5\n", "up 5 \n", "up 5\nup 5\n",
		"up 99999999999999999999\n", "up 5.5\n",
	};
	char big[600];
	size_t i;

	world();
	for (i = 0; i < sizeof(odd) / sizeof(*odd); i++) {
		put("fibre.cur", odd[i]);
		if (get().fibre != F_UNKNOWN) {
			fprintf(stderr, "odd file %zu was believed\n", i);
			CHECK(0);
		}
	}
	put_bytes("fibre.cur", "up 5\n\0\n", 7);
	CHECK(get().fibre == F_UNKNOWN);
	memset(big, '0', sizeof(big));
	memcpy(big, "up ", 3);
	big[sizeof(big) - 1] = '\n';
	put_bytes("fibre.cur", big, sizeof(big));
	CHECK(get().fibre == F_UNKNOWN);
}

/* a pipe in place of a file must not hang the call */
T(not_a_file)
{
	char p[160];

	world();
	gone("fibre.cur");
	snprintf(p, sizeof(p), "%s/fibre.cur", dir);
	CHECK(mkfifo(p, 0600) == 0);
	CHECK(get().fibre == F_UNKNOWN);
	gone("fibre.cur");
}

T(length_needs_a_start_time)
{
	world();
	gone("fibre.up");
	struct facts f = get();

	CHECK(f.fibre == F_GOOD);
	CHECK(f.fibre_for_s == FOR_UNKNOWN);
}

T(length_of_another_state_is_unknown)
{
	world();
	put("fibre.up", "down 1000 boot-a\n");
	CHECK(get().fibre_for_s == FOR_UNKNOWN);
	put("fibre.up", "down 1000 boot-b\n");
	CHECK(get().fibre_for_s == FOR_UNKNOWN);
}

T(another_boot_is_before_start)
{
	world();
	put("fibre.up", "up 1000 boot-b\n");
	CHECK(get().fibre_for_s == FOR_BEFORE_START);
	/* a running time of another start is not compared with this one */
	put("fibre.up", "up 900000 boot-b\n");
	CHECK(get().fibre_for_s == FOR_BEFORE_START);
}

T(odd_start_time_is_unknown_not_before_start)
{
	static const char *odd[] = {
		"up 1000\n", "up 1000 \n", "up x boot-b\n", "up -1 boot-b\n", "up 1000 boot-b",
		"up 1000 boot-b x\n", "up  boot-b\n",
	};
	size_t i;

	world();
	for (i = 0; i < sizeof(odd) / sizeof(*odd); i++) {
		put("fibre.up", odd[i]);
		if (get().fibre_for_s != FOR_UNKNOWN) {
			fprintf(stderr, "odd .up %zu was believed\n", i);
			CHECK(0);
		}
	}
}

T(start_in_the_future_is_never_negative)
{
	world();
	put("fibre.up", "up 200001 boot-a\n");
	CHECK(get().fibre_for_s == FOR_UNKNOWN);
	/* two seconds ahead: -2 would read as FOR_BEFORE_START */
	put("fibre.up", "up 200002 boot-a\n");
	CHECK(get().fibre_for_s == FOR_UNKNOWN);
	put("fibre.up", "up 200000 boot-a\n");
	CHECK(get().fibre_for_s == 0);
}

T(tick_age)
{
	world();
	put("tick.up", "199700 boot-a" ALL);
	CHECK(!get().stale);
	put("tick.up", "199699 boot-a" ALL);
	CHECK(get().stale);
	put("tick.up", "200000 boot-a" ALL);
	CHECK(!get().stale);
	put("tick.up", "200001 boot-a" ALL);
	CHECK(get().stale);
}

T(tick_missing_odd_or_of_another_start)
{
	world();
	put("tick.up", "199990 boot-b" ALL);
	CHECK(get().stale);
	put("tick.up", "199990\n");
	CHECK(get().stale);
	put("tick.up", "x boot-a" ALL);
	CHECK(get().stale);
	gone("tick.up");
	CHECK(get().stale);
}

/* which of the four facts are known, "fisl" for all of them */
static const char *known(const struct facts *f)
{
	static char s[5];

	s[0] = f->fibre != F_UNKNOWN ? 'f' : '-';
	s[1] = f->internet != F_UNKNOWN ? 'i' : '-';
	s[2] = f->sms != F_UNKNOWN ? 's' : '-';
	s[3] = f->lte != F_UNKNOWN ? 'l' : '-';
	return s;
}

static struct facts with_tick(const char *line)
{
	put("tick.up", line);
	return get();
}

/* a state file of a watcher that didn't run may be long out of date */
T(only_what_was_judged)
{
	world();
	struct facts f = with_tick("199990 boot-a internet fibre modem\n");
	CHECK_STR(known(&f), "fi--");
	CHECK(f.fibre_for_s == NOW - 1000 && !f.stale);
	f = with_tick("199990 boot-a lte sms\n");
	CHECK_STR(known(&f), "--sl");
	CHECK(f.fibre_for_s == FOR_UNKNOWN);
	f = with_tick("199990 boot-a sms\n");
	CHECK_STR(known(&f), "--s-");
	f = with_tick("199990 boot-a fibre\n");
	CHECK_STR(known(&f), "f---");
	f = with_tick("199990 boot-a internet\n");
	CHECK_STR(known(&f), "-i--");
	f = with_tick("199990 boot-a lte\n");
	CHECK_STR(known(&f), "---l");
}

T(whole_words_only)
{
	world();
	struct facts f = with_tick("199990 boot-a xinternet fibrex ltex asms\n");
	CHECK_STR(known(&f), "----");
	f = with_tick("199990 boot-a inter fib lt sm\n");
	CHECK_STR(known(&f), "----");
	/* nor the boot id taken as a key */
	put("boot_id", "sms\n");
	f = with_tick("199990 sms fibre\n");
	CHECK_STR(known(&f), "f---");
}

T(no_list_no_facts)
{
	static const char *none[] = {
		"199990 boot-a\n", "199990 boot-a \n", "199990\n", "", "x boot-a fibre\n",
		"199990  fibre\n", "199990 boot-a  fibre\n", "199990 boot-a fibre \n",
		"199990 boot-a fibre  sms\n", "199990 boot-a fibre", "199990 boot-a fibre\nsms\n",
	};
	size_t i;

	world();
	for (i = 0; i < sizeof(none) / sizeof(*none); i++) {
		struct facts f = with_tick(none[i]);
		if (strcmp(known(&f), "----") || f.fibre_for_s != FOR_UNKNOWN) {
			fprintf(stderr, "tick %zu gave facts\n", i);
			CHECK(0);
		}
	}
	gone("tick.up");
	struct facts f = get();
	CHECK_STR(known(&f), "----");
	CHECK(f.stale);
}

/* what was judged once stays judged; stale says it may be old */
T(an_old_list_still_counts)
{
	world();
	struct facts f = with_tick("1000 boot-a" ALL);
	CHECK_STR(known(&f), "fisl");
	CHECK(f.stale);
	f = with_tick("900000 boot-b" ALL);
	CHECK_STR(known(&f), "fisl");
	CHECK(f.stale);
}

static void no_clock_of_its_own(void)
{
	struct facts f = get();

	CHECK(f.fibre == F_GOOD && f.internet == F_GOOD && f.lte == F_GOOD && f.sms == F_GOOD);
	CHECK(f.fibre_for_s == FOR_UNKNOWN);
	CHECK(f.stale);
	CHECK(f.last == LR_NONE);
	CHECK(f.up_s == -1);
}

T(own_running_time_or_boot_id_unreadable)
{
	world();
	mr(199000, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	own(199500, "boot-a", "refused");
	gone("uptime");
	no_clock_of_its_own();
	put("uptime", "soon\n");
	no_clock_of_its_own();
	put("uptime", "200000x 1\n");
	no_clock_of_its_own();
	put("uptime", "200000.73 399000.10\n");
	gone("boot_id");
	no_clock_of_its_own();
	put("boot_id", "\n");
	no_clock_of_its_own();
}

T(restart_ok)
{
	world();
	mr(199400, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	struct facts f = get();

	CHECK(f.last == LR_OK);
	CHECK(f.last_ago_s == 600);
	CHECK(f.last_lte_back && f.last_sms_back);
}

T(restart_back_or_not)
{
	world();
	mr(199400, "boot-a", "ok", "ok ( ms)", "not back");
	struct facts f = get();
	CHECK(f.last == LR_OK && f.last_lte_back && !f.last_sms_back);

	mr(199400, "boot-a", "ok", "not back", "ok");
	f = get();
	CHECK(f.last == LR_OK && !f.last_lte_back && f.last_sms_back);

	mr(199400, "boot-a", "ok", "off on purpose", "off on purpose");
	f = get();
	CHECK(f.last == LR_OK && f.last_lte_back && f.last_sms_back);

	mr(199400, "boot-a", "ok", "not checked", "not checked");
	f = get();
	CHECK(f.last == LR_OK && !f.last_lte_back && !f.last_sms_back);
}

T(restart_failed)
{
	static const char *res[] = { "failed:vanish", "failed:back", "failed:proof" };
	size_t i;

	world();
	for (i = 0; i < 3; i++) {
		mr(199400, "boot-a", res[i], "ok (ping 40 ms)", "ok");
		struct facts f = get();
		CHECK(f.last == LR_FAILED && f.last_ago_s == 600);
		CHECK(!f.last_lte_back && !f.last_sms_back);
		CHECK(f.last_gone == !strcmp(res[i], "failed:back"));
	}
	mr(199400, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	CHECK(!get().last_gone);
	mr(199400, "boot-a", "failed:back", "not checked", "not checked");
	own(199500, "boot-a", "refused");	/* newer, and nothing was tried */
	CHECK(!get().last_gone);
}

/* What the service reads at its start, for the 15 minutes. */
T(own_last_done)
{
	world();
	CHECK(facts_last_done(&paths) == 0);
	own(199400, "boot-a", "done");
	CHECK(facts_last_done(&paths) == 199400);
	own(200000, "boot-a", "done");
	CHECK(facts_last_done(&paths) == 200000);
	own(1000, "boot-a", "done");		/* far back is no concern of this file */
	CHECK(facts_last_done(&paths) == 1000);
	own(199300, "boot-a", "started");	/* a stop or a crash before its end */
	CHECK(facts_last_done(&paths) == 199300);
	CHECK(get().last == LR_NONE);		/* nothing to say about it */
	own(199400, "boot-a", "failed");	/* ended, or hung, without a result */
	CHECK(facts_last_done(&paths) == 199400);
	own(199400, "boot-a", "no-details");
	CHECK(facts_last_done(&paths) == 199400);
	own(200001, "boot-a", "done");
	CHECK(facts_last_done(&paths) == 0);
	own(199400, "boot-b", "done");
	CHECK(facts_last_done(&paths) == 0);
	own(199400, "boot-a", "refused");
	CHECK(facts_last_done(&paths) == 0);
	own(199400, "boot-a", "gave-up");
	CHECK(facts_last_done(&paths) == 0);
	put("last-restart", "up=199400\nboot=boot-a\nres=done");	/* cut short */
	CHECK(facts_last_done(&paths) == 0);
	own(199400, "boot-a", "done");
	gone("uptime");
	CHECK(facts_last_done(&paths) == 0);
}

T(restart_not_done)
{
	world();
	own(199400, "boot-a", "refused");
	struct facts f = get();
	CHECK(f.last == LR_NOT_DONE && f.last_ago_s == 600);
	own(199000, "boot-a", "gave-up");
	f = get();
	CHECK(f.last == LR_NOT_DONE && f.last_ago_s == 1000);
}

T(own_done_is_ignored)
{
	world();
	own(199900, "boot-a", "done");
	CHECK(get().last == LR_NONE);
	mr(199400, "boot-a", "failed:vanish", "not checked", "not checked");
	struct facts f = get();
	CHECK(f.last == LR_FAILED && f.last_ago_s == 600);
}

/* killed, or it hung: modem-restart wrote nothing, so the service's note says it */
T(own_failed_is_said)
{
	world();
	own(199400, "boot-a", "failed");
	struct facts f = get();
	CHECK(f.last == LR_FAILED && f.last_ago_s == 600 && !f.last_gone);
	mr(192800, "boot-a", "ok", "ok (ping 40 ms)", "ok");	/* an older success */
	f = get();
	CHECK(f.last == LR_FAILED && f.last_ago_s == 600);
	CHECK(!f.last_lte_back && !f.last_sms_back);
	mr(199900, "boot-a", "ok", "not back", "ok");		/* it hung, and ended later */
	f = get();
	CHECK(f.last == LR_OK && f.last_ago_s == 100 && !f.last_lte_back);
	own(NOW - 86401, "boot-a", "failed");
	gone("last-result");
	CHECK(get().last == LR_NONE);
}

/* exit 0 and no last-result: whether 4G is back isn't known, so nothing is
 * said, and above all nothing about an older one */
T(no_details_hides_an_older_one)
{
	world();
	own(199400, "boot-a", "no-details");
	CHECK(get().last == LR_NONE);
	mr(192800, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	struct facts f = get();
	CHECK(f.last == LR_NONE && !f.last_lte_back && !f.last_sms_back);
	mr(199500, "boot-a", "failed:back", "not checked", "not checked");
	f = get();
	CHECK(f.last == LR_FAILED && f.last_ago_s == 500);
	mr(192800, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	own(199400, "boot-b", "no-details");		/* of another start */
	CHECK(get().last == LR_OK);
}

T(newer_restart_counts)
{
	world();
	mr(199400, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	own(199500, "boot-a", "gave-up");
	struct facts f = get();
	CHECK(f.last == LR_NOT_DONE && f.last_ago_s == 500);
	CHECK(!f.last_lte_back && !f.last_sms_back);

	own(199300, "boot-a", "gave-up");
	f = get();
	CHECK(f.last == LR_OK && f.last_ago_s == 600);

	/* the same second: modem-restart's file says what really happened */
	own(199400, "boot-a", "refused");
	CHECK(get().last == LR_OK);
}

/* a newer file that can't count must not hide an older one that can */
T(a_useless_newer_file_hides_nothing)
{
	world();
	mr(199400, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	own(199900, "boot-b", "refused");
	CHECK(get().last == LR_OK);
	own(200001, "boot-a", "refused");
	CHECK(get().last == LR_OK);
	own(199900, "boot-a", "maybe");
	CHECK(get().last == LR_OK);
}

T(restart_age)
{
	world();
	mr(NOW - 86400, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	struct facts f = get();
	CHECK(f.last == LR_OK && f.last_ago_s == 86400);
	mr(NOW - 86401, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	f = get();
	CHECK(f.last == LR_NONE && !f.last_lte_back && !f.last_sms_back);
	own(NOW - 86400, "boot-a", "refused");
	CHECK(get().last == LR_NOT_DONE);
	own(NOW - 86401, "boot-a", "refused");
	CHECK(get().last == LR_NONE);
}

T(restart_of_another_start_or_from_the_future)
{
	world();
	mr(199400, "boot-b", "ok", "ok (ping 40 ms)", "ok");
	own(199400, "boot-b", "refused");
	CHECK(get().last == LR_NONE);
	gone("last-restart");
	mr(200001, "boot-a", "ok", "ok (ping 40 ms)", "ok");
	CHECK(get().last == LR_NONE);
}

T(odd_restart_file)
{
	static const char *odd[] = {
		"",
		"up=199400\nboot=boot-a\nres=ok\nlte=not back\n",	/* no sms= */
		"up=199400\nboot=boot-a\nres=ok\nsms=ok\n",		/* no lte= */
		"up=199400\nboot=boot-a\nlte=not back\nsms=ok\n",	/* no res= */
		"up=199400\nres=failed:back\n",
		"boot=boot-a\nres=failed:back\n",
		"up=\nboot=boot-a\nres=failed:back\n",
		"up=19x\nboot=boot-a\nres=failed:back\n",
		"up=199400\nboot=boot-a\nres=failed\n",
		"up=199400\nboot=boot-a\nres=okay\nlte=not back\nsms=ok\n",
		"up=199400\nboot=boot-a\nres=failed:back",
		"up=199400\nboot=boot-a\nres=failed:back\nkind=man",	/* cut short */
		"up=199400\nboot=boot-ab\nres=failed:back\n",
		"who=up=199400\nboot=boot-a\nres=failed:back\n",
	};
	char big[5000];
	size_t i;

	world();
	for (i = 0; i < sizeof(odd) / sizeof(*odd); i++) {
		put("last-result", odd[i]);
		if (get().last != LR_NONE) {
			fprintf(stderr, "odd last-result %zu was believed\n", i);
			CHECK(0);
		}
	}
	/* too long: the whole file is dropped, not read in part */
	memset(big, 'x', sizeof(big));
	i = (size_t)snprintf(big, sizeof(big), "up=199400\nboot=boot-a\nres=failed:back\nwho=");
	big[i] = 'x';
	big[sizeof(big) - 1] = '\n';
	put_bytes("last-result", big, sizeof(big));
	CHECK(get().last == LR_NONE);
	/* also when the part that fits ends with a whole line */
	big[2047] = '\n';
	put_bytes("last-result", big, sizeof(big));
	CHECK(get().last == LR_NONE);
}

/* who= is free text: only the start of a line is a key */
T(keys_only_at_the_start_of_a_line)
{
	world();
	put("last-result", "up=199400\nboot=boot-a\nkind=manual\nwho=x res=ok\nres=failed:back\n"
			   "lte=not checked\nsms=not checked\n");
	CHECK(get().last == LR_FAILED);
}

int main(void)
{
	static const char *names[] = { "fibre.cur", "internet.cur", "lte.cur", "sms.cur", "fibre.up",
				       "tick.up", "last-result", "last-restart", "uptime", "boot_id" };
	static const char *file[] = { "last-result", "last-restart", "uptime", "boot_id" };
	size_t i;

	if (!mkdtemp(dir))
		return 1;
	for (i = 0; i < 4; i++)
		snprintf(path[i], sizeof(path[i]), "%s/%s", dir, file[i]);
	paths = (struct facts_paths){ dir, path[0], path[1], path[2], path[3] };

	RUN(all_well);
	RUN(all_bad);
	RUN(each_key_has_its_own_words);
	RUN(missing_state_files);
	RUN(odd_state_files);
	RUN(not_a_file);
	RUN(length_needs_a_start_time);
	RUN(length_of_another_state_is_unknown);
	RUN(another_boot_is_before_start);
	RUN(odd_start_time_is_unknown_not_before_start);
	RUN(start_in_the_future_is_never_negative);
	RUN(tick_age);
	RUN(tick_missing_odd_or_of_another_start);
	RUN(only_what_was_judged);
	RUN(whole_words_only);
	RUN(no_list_no_facts);
	RUN(an_old_list_still_counts);
	RUN(own_running_time_or_boot_id_unreadable);
	RUN(restart_ok);
	RUN(restart_back_or_not);
	RUN(restart_failed);
	RUN(own_last_done);
	RUN(restart_not_done);
	RUN(own_done_is_ignored);
	RUN(own_failed_is_said);
	RUN(no_details_hides_an_older_one);
	RUN(newer_restart_counts);
	RUN(a_useless_newer_file_hides_nothing);
	RUN(restart_age);
	RUN(restart_of_another_start_or_from_the_future);
	RUN(odd_restart_file);
	RUN(keys_only_at_the_start_of_a_line);

	for (i = 0; i < sizeof(names) / sizeof(*names); i++)
		gone(names[i]);
	rmdir(dir);
	return t_exit();
}
