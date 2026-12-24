/* Facts to clips; see say.h. Every name used here is in voice/clips.txt. */
#include "say.h"

#define SAID_FOR_S	86400

/* n1 to n20, and n20 to n90 in tens */
static const char *const ones[] = {
	"n1", "n2", "n3", "n4", "n5", "n6", "n7", "n8", "n9", "n10",
	"n11", "n12", "n13", "n14", "n15", "n16", "n17", "n18", "n19", "n20",
};
static const char *const tens[] = { "n20", "n30", "n40", "n50", "n60", "n70", "n80", "n90" };

void say_add(struct say *s, const char *clip)
{
	if (s->n < SAY_MAX)
		s->clip[s->n++] = clip;
}

/* n is 1 to 99 */
static void count(struct say *s, int n, const char *one, const char *many)
{
	if (n <= 20) {
		say_add(s, ones[n - 1]);
	} else {
		say_add(s, tens[n / 10 - 2]);
		if (n % 10)
			say_add(s, ones[n % 10 - 1]);
	}
	say_add(s, n == 1 ? one : many);
}

void say_length(struct say *s, int64_t seconds)
{
	if (seconds < 0)
		return;
	if (seconds < 60) {
		say_add(s, "less_than_a_minute");
	} else if (seconds < 3600) {
		count(s, (int)(seconds / 60), "minute", "minutes");
	} else if (seconds < 48 * 3600) {
		int minutes = (int)(seconds / 60 % 60);

		count(s, (int)(seconds / 3600), "hour", "hours");
		if (minutes) {
			say_add(s, "and");
			count(s, minutes, "minute", "minutes");
		}
	} else if (seconds / 86400 <= 99) {
		count(s, (int)(seconds / 86400), "day", "days");
	} else {
		say_add(s, "over_99_days");
	}
}

static void fibre(struct say *s, const struct facts *f)
{
	bool up = f->fibre == F_GOOD;

	/* The router holds the fibre session itself, so "up since before it
	 * started" can't be true: the start time is just an old one. */
	if (f->fibre_for_s >= 0) {
		say_add(s, up ? "fibre_up" : "fibre_down");
		say_add(s, "for");
		say_length(s, f->fibre_for_s);
	} else if (f->fibre_for_s == FOR_BEFORE_START && !up) {
		say_add(s, "fibre_down");
		say_add(s, "before_start");
	} else {
		say_add(s, up ? "fibre_is_up" : "fibre_is_down");
	}
}

static const char *outcome(const struct facts *f)
{
	if (f->last == LR_FAILED)
		return "failed";
	if (f->last == LR_NOT_DONE)
		return "not_done";
	if (f->last_lte_back)
		return f->last_sms_back ? "worked" : "worked_no_sms";
	return f->last_sms_back ? "worked_no_lte" : "worked_neither";
}

void say_status(struct say *s, const struct facts *f)
{
	if (f->fibre == F_UNKNOWN && f->internet == F_UNKNOWN && f->lte == F_UNKNOWN &&
	    f->sms == F_UNKNOWN) {
		say_add(s, "no_status");
		return;
	}
	/* internet and 4G are only spoken of along with the fibre */
	if (f->fibre == F_UNKNOWN && f->sms != F_BAD)
		say_add(s, "no_status");
	else if (f->stale)
		say_add(s, "stale");

	if (f->fibre != F_UNKNOWN)
		fibre(s, f);
	if (f->fibre == F_GOOD) {
		if (f->internet == F_BAD)
			say_add(s, "no_data");
		if (f->lte != F_UNKNOWN)
			say_add(s, f->lte == F_GOOD ? "lte_ready" : "lte_broken");
	} else if (f->fibre == F_BAD && f->internet != F_UNKNOWN) {
		/* never lte.cur here: it isn't updated with the fibre down */
		say_add(s, f->internet == F_GOOD ? "lte_carries" : "lte_no_data");
	}
	if (f->sms == F_BAD)
		say_add(s, "sms_broken");

	if (f->last != LR_NONE) {
		say_add(s, "restart");
		say_length(s, f->last_ago_s);
		say_add(s, "ago");
		say_add(s, outcome(f));
	}
	if (f->up_s >= 0 && f->up_s <= SAID_FOR_S) {
		say_add(s, "router_started");
		say_length(s, f->up_s);
		say_add(s, "ago");
	}
}
