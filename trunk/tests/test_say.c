/* What say_status() says: whole lists of clips, compared as text. */
#include <stdlib.h>
#include "say.h"
#include "t.h"

/* a house where all is well, the router up for days and no restart */
static const struct facts well = {
	.fibre = F_GOOD, .internet = F_GOOD, .lte = F_GOOD, .sms = F_GOOD,
	.fibre_for_s = 7200, .up_s = 500000,
};

static const char *joined(const struct say *s)
{
	static char out[1024];
	size_t len = 0;
	int i;

	out[0] = '\0';
	for (i = 0; i < s->n && len < sizeof(out); i++)
		len += (size_t)snprintf(out + len, sizeof(out) - len, "%s%s", i ? " " : "", s->clip[i]);
	return out;
}

static const char *status(struct facts f)
{
	struct say s = { .n = 0 };

	say_status(&s, &f);
	return joined(&s);
}

static const char *length(int64_t seconds)
{
	struct say s = { .n = 0 };

	say_length(&s, seconds);
	return joined(&s);
}

T(fibre_down_2h10)
{
	struct facts f = well;

	f.fibre = f.internet = F_BAD;
	f.fibre_for_s = 7800;
	CHECK_STR(status(f), "fibre_down for n2 hours and n10 minutes lte_no_data");
}

T(one_of_each)
{
	CHECK_STR(length(60), "n1 minute");
	CHECK_STR(length(3600), "n1 hour");
	CHECK_STR(length(3660), "n1 hour and n1 minute");
	CHECK_STR(length(172800), "n2 days");
	CHECK_STR(length(47 * 3600 + 59 * 60), "n40 n7 hours and n50 n9 minutes");
}

T(length_limits)
{
	CHECK_STR(length(0), "less_than_a_minute");
	CHECK_STR(length(59), "less_than_a_minute");
	CHECK_STR(length(119), "n1 minute");
	CHECK_STR(length(120), "n2 minutes");
	CHECK_STR(length(3599), "n50 n9 minutes");
	CHECK_STR(length(3659), "n1 hour");
	CHECK_STR(length(172799), "n40 n7 hours and n50 n9 minutes");
	CHECK_STR(length(259199), "n2 days");
	CHECK_STR(length(99 * 86400 + 86399), "n90 n9 days");
	CHECK_STR(length(100 * 86400), "over_99_days");
	CHECK_STR(length(INT64_MAX), "over_99_days");
	CHECK_STR(length(-1), "");
	CHECK_STR(length(INT64_MIN), "");
}

T(numbers)
{
	CHECK_STR(length(19 * 60), "n19 minutes");
	CHECK_STR(length(20 * 60), "n20 minutes");
	CHECK_STR(length(21 * 60), "n20 n1 minutes");
	CHECK_STR(length(30 * 60), "n30 minutes");
	CHECK_STR(length(41 * 3600), "n40 n1 hours");
}

T(all_well)
{
	CHECK_STR(status(well), "fibre_up for n2 hours lte_ready");
}

T(before_start)
{
	struct facts f = well;

	f.fibre_for_s = FOR_BEFORE_START;
	/* the router holds the fibre session, so it can't have been up across a start */
	CHECK_STR(status(f), "fibre_is_up lte_ready");
	f.fibre = F_BAD;
	CHECK_STR(status(f), "fibre_down before_start lte_carries");
}

T(length_unknown)
{
	struct facts f = well;

	f.fibre_for_s = FOR_UNKNOWN;
	CHECK_STR(status(f), "fibre_is_up lte_ready");
	f.fibre = F_BAD;
	CHECK_STR(status(f), "fibre_is_down lte_carries");
}

T(internet_sentences)
{
	struct facts f = well;

	f.internet = F_BAD;
	CHECK_STR(status(f), "fibre_up for n2 hours no_data lte_ready");
	f.fibre = F_BAD;
	CHECK_STR(status(f), "fibre_down for n2 hours lte_no_data");
	f.internet = F_UNKNOWN;
	CHECK_STR(status(f), "fibre_down for n2 hours");
}

T(lte_not_judged_when_fibre_down)
{
	struct facts f = well;

	f.fibre = F_BAD;
	f.lte = F_BAD;
	CHECK_STR(status(f), "fibre_down for n2 hours lte_carries");
	f.lte = F_GOOD;
	CHECK_STR(status(f), "fibre_down for n2 hours lte_carries");
	/* nor when nobody knows how the fibre is */
	f.fibre = F_UNKNOWN;
	CHECK_STR(status(f), "no_status");
	f = well;
	f.lte = F_BAD;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_broken");
	f.lte = F_UNKNOWN;
	CHECK_STR(status(f), "fibre_up for n2 hours");
}

T(sms_only_when_broken)
{
	struct facts f = well;

	f.sms = F_BAD;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready sms_broken");
	f.sms = F_UNKNOWN;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready");
}

T(stale_status)
{
	struct facts f = well;

	f.stale = true;
	CHECK_STR(status(f), "stale fibre_up for n2 hours lte_ready");
}

T(nothing_known)
{
	struct facts f = { .fibre_for_s = FOR_UNKNOWN, .up_s = 60 };

	CHECK_STR(status(f), "no_status");
	f.stale = true;
	f.last = LR_OK;
	CHECK_STR(status(f), "no_status");
}

T(one_fact_is_not_nothing)
{
	struct facts f = { .fibre_for_s = FOR_UNKNOWN, .up_s = 500000, .sms = F_BAD };

	CHECK_STR(status(f), "sms_broken");
	f.stale = true;
	CHECK_STR(status(f), "stale sms_broken");
}

/* facts, but none of them has a sentence: say so, never nothing or only "stale" */
T(nothing_to_say_about_the_house)
{
	struct facts f = { .fibre_for_s = FOR_UNKNOWN, .up_s = 500000, .sms = F_GOOD };

	CHECK_STR(status(f), "no_status");
	f.internet = F_BAD;
	f.lte = F_BAD;
	CHECK_STR(status(f), "no_status");
	f.stale = true;
	CHECK_STR(status(f), "no_status");
	f.last = LR_FAILED;
	f.last_ago_s = 120;
	f.up_s = 180;
	CHECK_STR(status(f), "no_status restart n2 minutes ago failed router_started n3 minutes ago");
}

T(restart_partly)
{
	struct facts f = well;

	f.last = LR_OK;
	f.last_ago_s = 600;
	f.last_sms_back = true;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready restart n10 minutes ago worked_no_lte");
}

T(restart_outcomes)
{
	struct facts f = well;

	f.last = LR_OK;
	f.last_ago_s = 30;
	f.last_lte_back = f.last_sms_back = true;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready restart less_than_a_minute ago worked");
	f.last_sms_back = false;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready restart less_than_a_minute ago worked_no_sms");
	f.last_lte_back = false;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready restart less_than_a_minute ago worked_neither");
	f.last = LR_FAILED;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready restart less_than_a_minute ago failed");
	f.last = LR_NOT_DONE;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready restart less_than_a_minute ago not_done");
}

T(router_start)
{
	struct facts f = well;

	f.up_s = 86400;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready router_started n20 n4 hours ago");
	f.up_s = 86401;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready");
	f.up_s = 0;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready router_started less_than_a_minute ago");
	f.up_s = -1;
	CHECK_STR(status(f), "fibre_up for n2 hours lte_ready");
}

T(all_sentences_in_order)
{
	struct facts f = {
		.fibre = F_GOOD, .internet = F_BAD, .lte = F_BAD, .sms = F_BAD, .fibre_for_s = 60,
		.stale = true, .last = LR_FAILED, .last_ago_s = 120, .up_s = 180,
	};

	CHECK_STR(status(f), "stale fibre_up for n1 minute no_data lte_broken sms_broken "
			     "restart n2 minutes ago failed router_started n3 minutes ago");
}

T(status_is_appended)
{
	struct say s = { .n = 0 };

	say_add(&s, "greet");
	say_status(&s, &well);
	CHECK_STR(joined(&s), "greet fibre_up for n2 hours lte_ready");
}

T(full_list_takes_no_more)
{
	struct say s = { .n = 0 };
	int i;

	for (i = 0; i < SAY_MAX + 5; i++)
		say_add(&s, i < SAY_MAX ? "and" : "bye");
	CHECK(s.n == SAY_MAX);
	CHECK_STR(s.clip[SAY_MAX - 1], "and");
	say_status(&s, &well);
	say_length(&s, 60);
	CHECK(s.n == SAY_MAX);
}

/* --- every combination of facts --- */

/* one of each kind of length, the longest ones among them */
static const int64_t lengths[] = {
	FOR_UNKNOWN, FOR_BEFORE_START, 0, 60, 47 * 60 + 0, 3600, 23 * 3600 + 59 * 60,
	47 * 3600 + 59 * 60, 172800, 99 * 86400, 100 * 86400,
};
#define LENGTHS (sizeof(lengths) / sizeof(*lengths))

static void every_status(void (*check)(const struct say *s, const struct facts *f))
{
	struct facts f;
	size_t d, r, u;
	int a, b, c, e, st, lr, back;

	for (a = 0; a < 3; a++)
	for (b = 0; b < 3; b++)
	for (c = 0; c < 3; c++)
	for (e = 0; e < 3; e++)
	for (st = 0; st < 2; st++)
	for (lr = 0; lr < 4; lr++)
	for (back = 0; back < 4; back++)
	for (d = 0; d < LENGTHS; d++)
	for (r = 0; r < LENGTHS; r++)
	for (u = 0; u < LENGTHS; u++) {
		f = (struct facts){
			.fibre = a, .internet = b, .lte = c, .sms = e, .stale = st, .last = lr,
			.last_lte_back = back & 1, .last_sms_back = back & 2,
			.fibre_for_s = lengths[d], .last_ago_s = lengths[r], .up_s = lengths[u],
		};
		/* a restart's age is 0 to 86400 s; past that a router start isn't said */
		if (f.last_ago_s < 0 || f.last_ago_s > 86400 || f.up_s > 86400)
			continue;
		struct say s = { .n = 0 };
		say_status(&s, &f);
		check(&s, &f);
	}
}

static int longest;

static int empty, only_stale, unjudged, mixed;

static bool has(const struct say *s, const char *clip)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (!strcmp(s->clip[i], clip))
			return true;
	return false;
}

static void measure(const struct say *s, const struct facts *f)
{
	bool fibre = has(s, "fibre_up") || has(s, "fibre_down") || has(s, "fibre_is_up") ||
		     has(s, "fibre_is_down");
	bool net = has(s, "no_data") || has(s, "lte_carries") || has(s, "lte_no_data");
	bool lte = has(s, "lte_ready") || has(s, "lte_broken");
	bool sms = has(s, "sms_broken");

	if (!s->n)
		empty++;
	if (s->n == 1 && has(s, "stale"))
		only_stale++;
	if ((fibre && f->fibre == F_UNKNOWN) || (net && (f->internet == F_UNKNOWN || f->fibre == F_UNKNOWN)) ||
	    (lte && f->lte == F_UNKNOWN) || (sms && f->sms == F_UNKNOWN))
		unjudged++;
	if (has(s, "no_status") && (fibre || net || lte || sms || has(s, "stale")))
		mixed++;
	if (s->n > longest)
		longest = s->n;
}

T(longest_status_fits)
{
	longest = empty = only_stale = unjudged = mixed = 0;
	every_status(measure);
	CHECK(!empty);
	CHECK(!only_stale);
	CHECK(!unjudged);
	CHECK(!mixed);
	/* stale 1, fibre 9, no_data 1, lte 1, sms 1, restart 10, router 9 */
	CHECK(longest == 32);
	CHECK(longest <= SAY_MAX - 16);
}

/* --- clips.txt --- */

static struct { char name[32]; bool used; } clip[128];
static int nclips, unknown;

/* tests run from trunk/ or from the top of the repo */
static void load_clips(void)
{
	char line[512], *bar;
	FILE *f = fopen("housecall/voice/clips.txt", "r");
	int i;

	if (!f)
		f = fopen("trunk/housecall/voice/clips.txt", "r");
	CHECK(f != NULL);
	if (!f)
		return;
	nclips = 0;
	while (nclips < 128 && fgets(line, sizeof(line), f)) {
		bar = strchr(line, '|');
		CHECK(bar && bar > line && bar[1] != '\n' && bar[1] != '\0' && !strchr(bar + 1, '|'));
		CHECK(strchr(line, '\n') != NULL);
		if (!bar)
			continue;
		*bar = '\0';
		CHECK(strlen(line) < sizeof(clip[0].name));
		for (i = 0; i < nclips; i++)
			CHECK(strcmp(clip[i].name, line) != 0);
		snprintf(clip[nclips].name, sizeof(clip[0].name), "%.31s", line);
		clip[nclips++].used = false;
	}
	fclose(f);
}

static void look_up(const struct say *s, const struct facts *f)
{
	int i, k;

	(void)f;

	for (i = 0; i < s->n; i++) {
		for (k = 0; k < nclips && strcmp(clip[k].name, s->clip[i]); k++)
			;
		if (k < nclips)
			clip[k].used = true;
		else if (!unknown++)
			fprintf(stderr, "no clip \"%s\" in clips.txt\n", s->clip[i]);
	}
}

T(every_clip_exists)
{
	/* said by the menu, not by say.c */
	static const char *menu[] = {
		"greet", "not_set_up", "locked", "pin_wrong", "pin_wrong_last", "menu_restart",
		"menu_plain", "not_allowed", "warn", "confirm_wrong", "will_restart", "too_soon",
		"waiting", "bye",
	};
	struct say s;
	size_t i;
	int k, n;

	load_clips();
	CHECK(nclips > 0);
	unknown = 0;
	every_status(look_up);
	for (n = 0; n <= 100; n++) {
		s.n = 0;
		say_length(&s, n * 60);
		say_length(&s, n * 3600);
		look_up(&s, NULL);
		s.n = 0;
		say_length(&s, n * 86400);
		look_up(&s, NULL);
	}
	CHECK(unknown == 0);
	for (i = 0; i < sizeof(menu) / sizeof(*menu); i++) {
		for (k = 0; k < nclips && strcmp(clip[k].name, menu[i]); k++)
			;
		CHECK(k < nclips);
		if (k < nclips)
			clip[k].used = true;
	}
	/* and nothing is left to record that nobody says; "day" is the exception:
	 * days are only said from 48 hours on */
	for (k = 0; k < nclips; k++)
		if (!clip[k].used && strcmp(clip[k].name, "day")) {
			fprintf(stderr, "clip \"%s\" is never said\n", clip[k].name);
			CHECK(0);
		}
}

int main(void)
{
	RUN(fibre_down_2h10);
	RUN(one_of_each);
	RUN(length_limits);
	RUN(numbers);
	RUN(all_well);
	RUN(before_start);
	RUN(length_unknown);
	RUN(internet_sentences);
	RUN(lte_not_judged_when_fibre_down);
	RUN(sms_only_when_broken);
	RUN(stale_status);
	RUN(nothing_known);
	RUN(one_fact_is_not_nothing);
	RUN(nothing_to_say_about_the_house);
	RUN(restart_partly);
	RUN(restart_outcomes);
	RUN(router_start);
	RUN(all_sentences_in_order);
	RUN(status_is_appended);
	RUN(full_list_takes_no_more);
	RUN(longest_status_fits);
	RUN(every_clip_exists);
	return t_exit();
}
