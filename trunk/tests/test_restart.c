/* The waiting restart. Times are running times in seconds; the limits are the
 * spec's: 15 s, 300 s, 900 s. */
#include "restart.h"
#include "t.h"

static struct restart r;

static void asked(int64_t at)
{
	memset(&r, 0, sizeof(r));
	restart_ask(&r, "Test Person", at);
}

T(fresh_start_allows)
{
	memset(&r, 0, sizeof(r));
	CHECK(restart_can(&r, 1) == ASK_OK);
	CHECK(restart_can(&r, 899) == ASK_OK);
	CHECK(restart_tick(&r, 5000, false) == RS_NOTHING);
}

T(runs_after_hangup)
{
	asked(1000);
	CHECK(r.waiting);
	CHECK_STR(r.name, "Test Person");
	CHECK(r.asked_s == 1000);
	CHECK(restart_tick(&r, 1000, true) == RS_NOTHING);
	CHECK(restart_tick(&r, 1100, true) == RS_NOTHING);
	CHECK(!r.running);
	CHECK(restart_tick(&r, 1101, false) == RS_RUN);
	CHECK(r.running);
	/* once per run */
	CHECK(restart_tick(&r, 1101, false) == RS_NOTHING);
	CHECK(restart_tick(&r, 9999, false) == RS_NOTHING);
	restart_done(&r, 0, 1200);
	CHECK(!r.waiting && !r.running);
	CHECK(r.last_done_s == 1200);
	CHECK(restart_tick(&r, 9999, false) == RS_NOTHING);
}

T(waits_for_other_call)
{
	int64_t t;

	/* hung up 400 s after asking: the 300 s count from the first try */
	asked(1000);
	CHECK(restart_tick(&r, 1399, true) == RS_NOTHING);
	for (t = 1400; t < 1700; t += 15) {
		if (t > 1400)
			CHECK(restart_tick(&r, t - 1, false) == RS_NOTHING);
		CHECK(restart_tick(&r, t, false) == RS_RUN);
		restart_done(&r, 3, t);
		CHECK(r.waiting && !r.running);
		CHECK(restart_can(&r, t) == ASK_WAITING);
	}
	CHECK(t == 1700);
	CHECK(restart_tick(&r, 1699, false) == RS_NOTHING);
	CHECK(restart_tick(&r, 1700, false) == RS_GIVE_UP);
	CHECK(!r.waiting && !r.running);
	CHECK(restart_tick(&r, 1700, false) == RS_NOTHING);
	CHECK(restart_tick(&r, 1715, false) == RS_NOTHING);
	CHECK(restart_can(&r, 1700) == ASK_OK);		/* nothing was done */
}

T(gives_up_even_with_a_call_open)
{
	asked(1000);
	CHECK(restart_tick(&r, 1000, false) == RS_RUN);
	restart_done(&r, 3, 1001);
	CHECK(restart_tick(&r, 1299, true) == RS_NOTHING);
	CHECK(restart_tick(&r, 1300, true) == RS_GIVE_UP);
}

/* a try that answers late must not start another after 300 s */
T(late_answer)
{
	asked(1000);
	CHECK(restart_tick(&r, 1000, false) == RS_RUN);
	CHECK(restart_tick(&r, 1400, false) == RS_NOTHING);	/* still running */
	restart_done(&r, 3, 1400);
	CHECK(restart_tick(&r, 1401, false) == RS_GIVE_UP);
}

/* the next restart has its own 300 s */
T(counts_again_for_the_next_one)
{
	asked(1000);
	CHECK(restart_tick(&r, 1000, false) == RS_RUN);
	restart_done(&r, 2, 1001);
	restart_ask(&r, "Another", 5000);
	CHECK(restart_tick(&r, 5000, false) == RS_RUN);
}

T(refused)
{
	static const int codes[] = { 2, 4, 127, -1 };
	unsigned i;

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		asked(1000);
		CHECK(restart_tick(&r, 1000, false) == RS_RUN);
		restart_done(&r, codes[i], 1010);
		CHECK(!r.waiting && !r.running);
		CHECK(r.last_done_s == 0);
		CHECK(restart_can(&r, 1011) == ASK_OK);
		CHECK(restart_tick(&r, 1100, false) == RS_NOTHING);
	}
}

T(limit_15_minutes)
{
	int rc;

	for (rc = 0; rc <= 1; rc++) {
		asked(1000);
		CHECK(restart_tick(&r, 1000, false) == RS_RUN);
		restart_done(&r, rc, 2000);
		CHECK(restart_can(&r, 2000) == ASK_TOO_SOON);
		CHECK(restart_can(&r, 2899) == ASK_TOO_SOON);
		CHECK(restart_can(&r, 2900) == ASK_OK);
	}
	/* a refused one later doesn't move the 15 minutes */
	restart_ask(&r, "Test Person", 3000);
	CHECK(restart_tick(&r, 3000, false) == RS_RUN);
	restart_done(&r, 2, 3001);
	CHECK(r.last_done_s == 2000);
}

T(one_at_a_time)
{
	asked(1000);
	CHECK(restart_can(&r, 1000) == ASK_WAITING);
	CHECK(restart_tick(&r, 1000, false) == RS_RUN);
	CHECK(restart_can(&r, 1001) == ASK_WAITING);
}

T(second_ask_ignored)
{
	struct restart was;

	asked(1000);
	was = r;
	restart_ask(&r, "Another", 1005);
	CHECK(!memcmp(&r, &was, sizeof(r)));
	CHECK(restart_tick(&r, 1010, false) == RS_RUN);
	was = r;
	restart_ask(&r, "Another", 1015);
	CHECK(!memcmp(&r, &was, sizeof(r)));
	restart_done(&r, 3, 1020);
	was = r;
	restart_ask(&r, "Another", 1025);
	CHECK(!memcmp(&r, &was, sizeof(r)));
}

T(done_without_a_run)
{
	memset(&r, 0, sizeof(r));
	restart_done(&r, 0, 1000);
	CHECK(r.last_done_s == 0 && !r.waiting);
	asked(1000);
	restart_done(&r, 0, 1001);
	CHECK(r.waiting && r.last_done_s == 0);
}

T(long_name_is_cut)
{
	memset(&r, 0, sizeof(r));
	restart_ask(&r, "abcdefghijklmnopqrstuvwxyz0123", 1000);
	CHECK_STR(r.name, "abcdefghijklmnopqrstuvwx");
}

int main(void)
{
	RUN(fresh_start_allows);
	RUN(runs_after_hangup);
	RUN(waits_for_other_call);
	RUN(gives_up_even_with_a_call_open);
	RUN(late_answer);
	RUN(counts_again_for_the_next_one);
	RUN(refused);
	RUN(limit_15_minutes);
	RUN(one_at_a_time);
	RUN(second_ask_ignored);
	RUN(done_without_a_run);
	RUN(long_name_is_cut);
	return t_exit();
}
