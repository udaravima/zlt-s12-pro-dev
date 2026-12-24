/* The menu: a string of keys goes in; what was said and done comes out as one
 * line of text. Clips by name, ~ hush, [123456] a PIN to check, CONFIRM, END,
 * and the event in <>. */
#include <stdlib.h>
#include "menu.h"
#include "t.h"

/* say_status() of this: STATUS */
static const struct facts well = {
	.fibre = F_GOOD, .internet = F_GOOD, .lte = F_GOOD, .sms = F_GOOD,
	.fibre_for_s = 7200, .up_s = 500000,
};
#define STATUS "fibre_up for n2 hours lte_ready"
#define HEARD  STATUS " menu_restart <HEARD>"
#define SIX    "~ ~ ~ ~ ~ ~ "		/* six digits pressed */

static struct menu m;
static struct menu_out o;
static enum ask_result can;
static char heard[2048];

static void note(const char *word)
{
	size_t len = strlen(heard);

	snprintf(heard + len, sizeof(heard) - len, "%s%s", len ? " " : "", word);
}

static void take_out(void)
{
	static const char *const events[] = {
		"", "<UNKNOWN_PHONE>", "<LOCKED>", "<WRONG_PIN>", "<HEARD>", "<ASKED>", "<CONFIRMED>",
	};
	char pin[16];
	int i;

	if (o.hush)
		note("~");
	if (o.pin[0]) {
		CHECK(memchr(o.pin, '\0', sizeof(o.pin)));
		snprintf(pin, sizeof(pin), "[%.10s]", o.pin);
		note(pin);
	}
	if (o.confirm)
		note("CONFIRM");
	for (i = 0; i < o.say.n; i++)
		note(o.say.clip[i]);
	if (o.end)
		note("END");
	if (o.ev != EV_NONE)
		note(events[o.ev]);
}

/* What has been said and done since the last call of this. */
static const char *got(void)
{
	static char out[sizeof(heard)];

	strcpy(out, heard);
	heard[0] = '\0';
	return out;
}

static void start(bool known, bool locked, bool may_restart)
{
	heard[0] = '\0';
	can = ASK_OK;
	memset(&m, 0x5a, sizeof(m));
	memset(&o, 0x5a, sizeof(o));
	menu_start(&m, known, locked, may_restart, &o);
	take_out();
}

static void keys(const char *k)
{
	for (; *k; k++) {
		menu_key(&m, *k, &well, can, &o);
		take_out();
	}
}

static void pin(enum pin_result r)
{
	menu_pin(&m, r, &well, &o);
	take_out();
}

static void silence(void)
{
	menu_silence(&m, &well, &o);
	take_out();
}

static void time_up(void)
{
	menu_time_up(&m, &o);
	take_out();
}

static void to_menu(bool may_restart)
{
	start(true, false, may_restart);
	keys("123456#");
	pin(PIN_OK);
	got();
}

static void to_confirm(void)
{
	to_menu(true);
	keys("1");
	got();
}

static bool wiped(void)
{
	static const char zero[sizeof(m.entry)];

	return !memcmp(m.entry, zero, sizeof(zero)) && m.nentry == 0;
}

T(limits_of_the_spec)
{
	CHECK(MENU_KEY_MS == 10000);
	CHECK(MENU_TOTAL_MS == 180000);
}

T(status_only)
{
	start(true, false, false);
	CHECK_STR(got(), "greet");
	keys("123456#");
	CHECK_STR(got(), SIX "[123456]");
	CHECK(wiped());
	pin(PIN_OK);
	CHECK_STR(got(), STATUS " menu_plain <HEARD>");
	CHECK(m.st == MS_MENU);
	keys("*");
	CHECK_STR(got(), STATUS " menu_plain");
}

T(full_restart)
{
	start(true, false, true);
	got();
	keys("123456#");
	got();
	pin(PIN_OK);
	CHECK_STR(got(), HEARD);
	keys("1");
	CHECK_STR(got(), "warn <ASKED>");
	CHECK(m.st == MS_CONFIRM);
	keys("654321#");
	CHECK_STR(got(), SIX "[654321]");
	pin(PIN_OK);
	CHECK_STR(got(), "CONFIRM will_restart bye END <CONFIRMED>");
	CHECK(m.st == MS_BYE);
	CHECK(wiped());
}

T(no_tick)
{
	to_menu(false);
	keys("1");
	CHECK_STR(got(), "not_allowed menu_plain");
	CHECK(m.st == MS_MENU);
}

T(menu_keys)
{
	to_menu(true);
	keys("023456789#ABCD");
	CHECK_STR(got(), "");
	can = ASK_TOO_SOON;
	keys("1");
	CHECK_STR(got(), "too_soon menu_restart");
	can = ASK_WAITING;
	keys("1");
	CHECK_STR(got(), "waiting menu_restart");
	CHECK(m.st == MS_MENU);
}

T(wrong_then_right)
{
	start(true, false, true);
	got();
	keys("111111#");
	got();
	pin(PIN_WRONG);
	CHECK_STR(got(), "pin_wrong <WRONG_PIN>");
	CHECK(m.st == MS_PIN);
	keys("123456#");
	CHECK_STR(got(), SIX "[123456]");
	pin(PIN_OK);
	CHECK_STR(got(), HEARD);
}

T(three_wrong_ends)
{
	start(true, false, true);
	got();
	keys("111111#");
	pin(PIN_WRONG);
	keys("222222#");
	got();
	pin(PIN_WRONG);
	CHECK_STR(got(), "pin_wrong <WRONG_PIN>");
	keys("333333#");
	got();
	pin(PIN_WRONG);
	CHECK_STR(got(), "pin_wrong_last bye END <WRONG_PIN>");
	CHECK(m.st == MS_BYE);
}

T(wrong_at_confirm_restarts_nothing)
{
	to_confirm();
	keys("111111#");
	got();
	pin(PIN_WRONG);
	CHECK_STR(got(), "confirm_wrong menu_restart <WRONG_PIN>");
	CHECK(m.st == MS_MENU);
}

/* one count for the whole call */
T(third_wrong_at_confirm_ends)
{
	start(true, false, true);
	keys("111111#");
	pin(PIN_WRONG);
	keys("123456#");
	pin(PIN_OK);
	keys("1111111#");
	pin(PIN_WRONG);
	keys("1222222#");
	got();
	pin(PIN_WRONG);
	CHECK_STR(got(), "confirm_wrong bye END <WRONG_PIN>");
	CHECK(m.st == MS_BYE);
}

T(locked_at_start)
{
	start(true, true, true);
	CHECK_STR(got(), "locked bye END <LOCKED>");
	CHECK(m.st == MS_BYE);
	start(false, false, false);
	CHECK_STR(got(), "not_set_up bye END <UNKNOWN_PHONE>");
	CHECK(m.st == MS_BYE);
	start(false, true, false);
	CHECK_STR(got(), "not_set_up bye END <UNKNOWN_PHONE>");
}

T(locks_during_call)
{
	start(true, false, true);
	keys("111111#");
	got();
	pin(PIN_NOW_LOCKED);
	CHECK_STR(got(), "locked bye END <LOCKED>");
	CHECK(m.st == MS_BYE);
	to_confirm();
	keys("111111#");
	got();
	pin(PIN_NOW_LOCKED);
	CHECK_STR(got(), "locked bye END <LOCKED>");
	CHECK(m.st == MS_BYE);
}

T(removed_during_call)
{
	start(true, false, true);
	keys("111111#");
	got();
	pin(PIN_GONE);
	CHECK_STR(got(), "not_set_up bye END <UNKNOWN_PHONE>");
	CHECK(m.st == MS_BYE);
	to_confirm();
	keys("111111#");
	got();
	pin(PIN_GONE);
	CHECK_STR(got(), "not_set_up bye END <UNKNOWN_PHONE>");
	CHECK(m.st == MS_BYE);
}

T(keys_during_speech)
{
	start(true, false, true);
	CHECK_STR(got(), "greet");
	keys("1");
	CHECK_STR(got(), "~");
	keys("23456#");
	CHECK_STR(got(), "~ ~ ~ ~ ~ [123456]");
}

T(too_many_digits)
{
	start(true, false, true);
	got();
	keys("12345678901234567890#");
	CHECK_STR(got(), SIX SIX SIX "~ ~ [123456789]");
	CHECK(m.tries == 0);
	pin(PIN_WRONG);
	CHECK_STR(got(), "pin_wrong <WRONG_PIN>");
	CHECK(m.tries == 1);
	CHECK(wiped());
}

T(star_clears_entry)
{
	start(true, false, true);
	got();
	keys("999*");
	CHECK_STR(got(), "~ ~ ~");
	CHECK(wiped());
	keys("123456#");
	CHECK_STR(got(), SIX "[123456]");
	to_confirm();
	keys("99*");
	CHECK_STR(got(), "~ ~");
	CHECK(m.st == MS_CONFIRM);
	CHECK(wiped());
	keys("*");
	CHECK_STR(got(), "menu_restart");
	CHECK(m.st == MS_MENU);
	/* in MS_PIN there is nothing to go back to */
	start(true, false, true);
	got();
	keys("*");
	CHECK_STR(got(), "");
	CHECK(m.st == MS_PIN);
}

T(hash_alone)
{
	start(true, false, true);
	got();
	keys("#");
	CHECK_STR(got(), "");
	to_confirm();
	keys("#");
	can = ASK_WAITING;
	keys("#");
	CHECK_STR(got(), "");
	CHECK(m.st == MS_CONFIRM);
}

T(asked_by_another_meanwhile)
{
	to_confirm();
	can = ASK_TOO_SOON;
	keys("123456#");
	CHECK_STR(got(), SIX "too_soon menu_restart");
	CHECK(m.st == MS_MENU);
	CHECK(wiped());
	to_confirm();
	can = ASK_WAITING;
	keys("123456#");
	CHECK_STR(got(), SIX "waiting menu_restart");
	CHECK(m.st == MS_MENU);
	CHECK(wiped());
	pin(PIN_OK);	/* none was asked for */
	CHECK_STR(got(), "");
}

/* a check is only about this phase: not about MS_PIN */
T(first_pin_ignores_can)
{
	start(true, false, true);
	got();
	can = ASK_WAITING;
	keys("123456#");
	CHECK_STR(got(), SIX "[123456]");
}

T(keys_during_check_start_the_next_entry)
{
	start(true, false, true);
	keys("111111#");
	got();
	keys("12");
	CHECK_STR(got(), "~ ~");
	pin(PIN_WRONG);
	CHECK_STR(got(), "pin_wrong <WRONG_PIN>");
	keys("3456#");
	CHECK_STR(got(), "~ ~ ~ ~ [123456]");
	/* no second check while one is under way */
	keys("99#");
	CHECK_STR(got(), "~ ~");
	pin(PIN_WRONG);
	got();
	keys("#");
	CHECK_STR(got(), "[99]");

	to_confirm();
	keys("111111#");
	got();
	keys("22#");
	CHECK_STR(got(), "~ ~");
	keys("*");
	CHECK_STR(got(), "");
	CHECK(wiped());
	keys("*");		/* still no way out past a check under way */
	CHECK_STR(got(), "");
	CHECK(m.st == MS_CONFIRM);
	pin(PIN_OK);
	CHECK_STR(got(), "CONFIRM will_restart bye END <CONFIRMED>");
}

T(keys_during_check_are_dropped_with_the_state)
{
	start(true, false, true);
	keys("123456#");
	got();
	keys("1*1");
	CHECK_STR(got(), "~ ~");
	pin(PIN_OK);
	CHECK_STR(got(), HEARD);
	CHECK(m.st == MS_MENU);		/* the 1 was not taken as a menu key */
	CHECK(wiped());

	to_confirm();
	keys("111111#55");
	got();
	pin(PIN_WRONG);
	CHECK(m.st == MS_MENU);
	CHECK(wiped());
}

T(stray_pin_result_does_nothing)
{
	start(true, false, true);
	got();
	pin(PIN_OK);
	CHECK_STR(got(), "");
	CHECK(m.st == MS_PIN);
	to_confirm();
	keys("123");
	got();
	pin(PIN_OK);
	CHECK_STR(got(), "");
	CHECK(m.st == MS_CONFIRM);
	/* a result that comes after the end */
	keys("456#");
	time_up();
	got();
	pin(PIN_OK);
	CHECK_STR(got(), "");
}

T(silence_repeats_once)
{
	start(true, false, true);
	got();
	silence();
	CHECK_STR(got(), "greet");
	silence();
	CHECK_STR(got(), "bye END");
	CHECK(m.st == MS_BYE);
	silence();
	CHECK_STR(got(), "");

	start(true, false, true);
	keys("111111#");
	pin(PIN_WRONG);
	got();
	silence();
	CHECK_STR(got(), "pin_wrong");

	to_menu(true);
	silence();
	CHECK_STR(got(), STATUS " menu_restart");
	silence();
	CHECK_STR(got(), "bye END");

	to_menu(false);
	silence();
	CHECK_STR(got(), STATUS " menu_plain");

	to_confirm();
	keys("12");
	got();
	silence();
	CHECK_STR(got(), "warn");
	silence();
	CHECK_STR(got(), "bye END");
	CHECK(wiped());
}

/* "Enter your PIN" is heard again, so people start again */
T(silence_wipes_the_entry)
{
	start(true, false, true);
	keys("12");
	silence();
	got();
	keys("123456#");
	CHECK_STR(got(), SIX "[123456]");

	start(true, false, true);
	keys("112233");
	silence();
	got();
	keys("#");
	CHECK_STR(got(), "");
	CHECK(!m.checking && m.tries == 0);

	to_confirm();
	keys("12");
	silence();
	got();
	CHECK(wiped());
	keys("123456#");
	CHECK_STR(got(), SIX "[123456]");

	/* with a check under way, what is typed ahead stays */
	start(true, false, true);
	keys("111111#22");
	silence();
	pin(PIN_WRONG);
	got();
	keys("#");
	CHECK_STR(got(), "[22]");
}

/* leaving MS_CONFIRM by * gives no new tries */
T(tries_survive_leaving_confirm)
{
	start(true, false, true);
	keys("111111#");
	pin(PIN_WRONG);
	keys("123456#");
	pin(PIN_OK);
	keys("1*1");
	keys("111111#");
	got();
	pin(PIN_WRONG);
	CHECK_STR(got(), "confirm_wrong menu_restart <WRONG_PIN>");
	keys("1111111#");
	got();
	pin(PIN_WRONG);
	CHECK_STR(got(), "confirm_wrong bye END <WRONG_PIN>");
	CHECK(m.st == MS_BYE);
}

T(key_resets_silence)
{
	static const char any[] = "5*#9D";
	int i;

	for (i = 0; any[i]; i++) {
		char one[2] = { any[i], '\0' };

		to_menu(true);
		silence();
		keys(one);
		got();
		silence();
		CHECK(m.st == MS_MENU);
	}
	/* a dropped digit too */
	start(true, false, true);
	keys("123456789");
	silence();
	keys("0");
	got();
	silence();
	CHECK_STR(got(), "greet");
}

T(time_up_everywhere)
{
	start(true, false, true);
	keys("123");
	got();
	time_up();
	CHECK_STR(got(), "bye END");
	CHECK(m.st == MS_BYE);
	CHECK(wiped());

	to_menu(true);
	time_up();
	CHECK_STR(got(), "bye END");

	to_confirm();
	keys("123456#");
	got();
	time_up();
	CHECK_STR(got(), "bye END");
	CHECK(m.st == MS_BYE);

	/* nothing moves after the end */
	time_up();
	silence();
	keys("1*#0");
	pin(PIN_OK);
	CHECK_STR(got(), "");
	CHECK(m.st == MS_BYE);
}

/* Repeatable: the same numbers on every PC. */
#define SEED 0x20261224u
static uint32_t rnd_state;

static int rnd(int n)
{
	rnd_state ^= rnd_state << 13;
	rnd_state ^= rnd_state >> 17;
	rnd_state ^= rnd_state << 5;
	return (int)(rnd_state % (uint32_t)n);
}

/* One random call in which no PIN is ever right at the confirmation; a stray
 * result, with no check under way, may say anything. With first_ok the call
 * starts past a right first PIN. False if confirm ever came, or if a fourth
 * wrong PIN was taken. */
static bool random_call(bool first_ok, int *confirms_seen)
{
	static const char any[] = "0123456789*#111###";
	bool checking = false;
	int i, wrong = 0;

	if (first_ok)
		to_menu(true);
	else
		start(true, rnd(20) == 0, rnd(4) != 0);
	/* to_menu() had a right PIN only, so no wrong one is uncounted */
	for (i = 0; i < 60; i++) {
		int what = rnd(20);

		if (what == 0) {
			menu_silence(&m, &well, &o);
		} else if (what == 1 && rnd(20) == 0) {
			menu_time_up(&m, &o);
		} else if (what <= 4) {
			static const enum pin_result bad[] = {
				PIN_WRONG, PIN_WRONG, PIN_WRONG, PIN_NOW_LOCKED, PIN_GONE };
			enum pin_result r = bad[rnd(rnd(8) ? 3 : 5)];

			/* the first PIN may be right; so may a stray one */
			if ((m.st != MS_CONFIRM || !checking) && rnd(2))
				r = PIN_OK;
			if (r == PIN_WRONG && checking && m.st != MS_BYE && ++wrong > 3)
				return false;
			menu_pin(&m, r, &well, &o);
			checking = false;
		} else {
			menu_key(&m, any[rnd((int)sizeof(any) - 1)], &well,
				 rnd(5) ? ASK_OK : ASK_WAITING, &o);
		}
		if (o.pin[0])
			checking = true;
		if (m.st == MS_CONFIRM)
			(*confirms_seen)++;
		if (o.confirm)
			return false;
	}
	return true;
}

T(hangup_before_confirm)
{
	int i, visits = 0;

	rnd_state = SEED;
	for (i = 0; i < 100000; i++) {
		if (!random_call(i & 1, &visits)) {
			fprintf(stderr, "confirm without a right PIN, or a 4th wrong one: seed %#x, sequence %d\n", SEED, i);
			CHECK(!"random call");
			return;
		}
	}
	CHECK(visits > 100000);		/* or nothing was tried where it matters */
}

/* The same call with other digits: the same speech and events. */
T(never_says_a_pin)
{
	static const char *const calls[][2] = {
		{ "123456#", "908172#" },
		{ "000000000000#", "111111111111#" },
		{ "12*345678#", "99*000000#" },
		{ "1#", "0#" },
	};
	static char first[sizeof(heard)];
	unsigned i;
	int side;

	for (i = 0; i < sizeof(calls) / sizeof(calls[0]); i++) {
		for (side = 0; side < 2; side++) {
			char *p, *q;

			start(true, false, true);
			keys(calls[i][side]);
			pin(PIN_WRONG);
			keys(calls[i][side]);
			pin(PIN_OK);
			keys("1");
			keys(calls[i][side]);
			pin(PIN_OK);
			/* the PIN to check is the one place they may differ */
			while ((p = strchr(heard, '[')) && (q = strchr(p, ']')))
				memmove(p, q + 1, strlen(q + 1) + 1);
			if (!side)
				strcpy(first, got());
		}
		CHECK_STR(got(), first);
		CHECK(strstr(first, "CONFIRM"));
	}
}

int main(void)
{
	RUN(limits_of_the_spec);
	RUN(status_only);
	RUN(full_restart);
	RUN(no_tick);
	RUN(menu_keys);
	RUN(wrong_then_right);
	RUN(three_wrong_ends);
	RUN(wrong_at_confirm_restarts_nothing);
	RUN(third_wrong_at_confirm_ends);
	RUN(locked_at_start);
	RUN(locks_during_call);
	RUN(removed_during_call);
	RUN(keys_during_speech);
	RUN(too_many_digits);
	RUN(star_clears_entry);
	RUN(hash_alone);
	RUN(asked_by_another_meanwhile);
	RUN(first_pin_ignores_can);
	RUN(keys_during_check_start_the_next_entry);
	RUN(keys_during_check_are_dropped_with_the_state);
	RUN(stray_pin_result_does_nothing);
	RUN(silence_repeats_once);
	RUN(silence_wipes_the_entry);
	RUN(tries_survive_leaving_confirm);
	RUN(key_resets_silence);
	RUN(time_up_everywhere);
	RUN(hangup_before_confirm);
	RUN(never_says_a_pin);
	return t_exit();
}
