/* The voice menu; see menu.h. Every clip named here is in voice/clips.txt. */
#include <string.h>
#include "menu.h"
#include "people.h"	/* HC_CALL_TRIES */

static void wipe(struct menu *m)
{
	explicit_bzero(m->entry, sizeof(m->entry));
	m->nentry = 0;
}

/* What was typed belongs to the state it was typed in. */
static void go(struct menu *m, enum menu_state st)
{
	if (st != m->st)
		wipe(m);
	if (st == MS_BYE)
		m->checking = false;
	m->st = st;
}

static void bye(struct menu *m, struct menu_out *o)
{
	say_add(&o->say, "bye");
	o->end = true;
	go(m, MS_BYE);
}

static void menu_line(const struct menu *m, struct menu_out *o)
{
	say_add(&o->say, m->may_restart ? "menu_restart" : "menu_plain");
}

static void status(const struct menu *m, const struct facts *f, struct menu_out *o)
{
	say_status(&o->say, f);
	menu_line(m, o);
}

static void refuse(const struct menu *m, enum ask_result can, struct menu_out *o)
{
	say_add(&o->say, can == ASK_TOO_SOON ? "too_soon" : "waiting");
	menu_line(m, o);
}

void menu_start(struct menu *m, bool known, bool locked, bool may_restart, struct menu_out *o)
{
	memset(o, 0, sizeof(*o));
	memset(m, 0, sizeof(*m));
	m->st = MS_PIN;
	m->may_restart = may_restart;
	if (!known || locked) {
		say_add(&o->say, known ? "locked" : "not_set_up");
		o->ev = known ? EV_LOCKED : EV_UNKNOWN_PHONE;
		bye(m, o);
		return;
	}
	say_add(&o->say, "greet");
}

/* a key in MS_PIN or MS_CONFIRM */
static void entry_key(struct menu *m, char key, enum ask_result can, struct menu_out *o)
{
	if (key >= '0' && key <= '9') {
		o->hush = true;
		/* a 9th digit is kept: too long, so the check fails */
		if (m->nentry < (int)sizeof(m->entry) - 1)
			m->entry[m->nentry++] = key;
	} else if (key == '*') {
		if (!m->nentry && !m->checking && m->st == MS_CONFIRM) {
			menu_line(m, o);
			go(m, MS_MENU);
		}
		wipe(m);
	} else if (key == '#' && m->nentry && !m->checking) {
		if (m->st == MS_CONFIRM && can != ASK_OK) {
			refuse(m, can, o);
			go(m, MS_MENU);
			return;
		}
		memcpy(o->pin, m->entry, sizeof(o->pin));
		wipe(m);
		m->checking = true;
	}
}

void menu_key(struct menu *m, char key, const struct facts *f, enum ask_result can, struct menu_out *o)
{
	memset(o, 0, sizeof(*o));
	m->repeated = false;
	if (m->st == MS_PIN || m->st == MS_CONFIRM) {
		entry_key(m, key, can, o);
	} else if (m->st == MS_MENU && key == '*') {
		status(m, f, o);
	} else if (m->st == MS_MENU && key == '1') {
		if (!m->may_restart) {
			say_add(&o->say, "not_allowed");
			say_add(&o->say, "menu_plain");
		} else if (can != ASK_OK) {
			refuse(m, can, o);
		} else {
			say_add(&o->say, "warn");
			o->ev = EV_ASKED;
			go(m, MS_CONFIRM);
		}
	}
}

static void wrong_pin(struct menu *m, struct menu_out *o)
{
	bool last = ++m->tries >= HC_CALL_TRIES;

	o->ev = EV_WRONG_PIN;
	if (m->st == MS_PIN) {
		say_add(&o->say, last ? "pin_wrong_last" : "pin_wrong");
	} else {
		say_add(&o->say, "confirm_wrong");
		if (!last) {
			menu_line(m, o);
			go(m, MS_MENU);
		}
	}
	if (last)
		bye(m, o);
}

void menu_pin(struct menu *m, enum pin_result r, const struct facts *f, struct menu_out *o)
{
	memset(o, 0, sizeof(*o));
	if (!m->checking)
		return;
	m->checking = false;
	switch (r) {
	case PIN_OK:
		if (m->st == MS_PIN) {
			status(m, f, o);
			o->ev = EV_HEARD;
			go(m, MS_MENU);
		} else {
			o->confirm = true;
			o->ev = EV_CONFIRMED;
			say_add(&o->say, "will_restart");
			bye(m, o);
		}
		break;
	case PIN_WRONG:
		wrong_pin(m, o);
		break;
	case PIN_NOW_LOCKED:
		say_add(&o->say, "locked");
		o->ev = EV_LOCKED;
		bye(m, o);
		break;
	case PIN_GONE:
		say_add(&o->say, "not_set_up");
		o->ev = EV_UNKNOWN_PHONE;
		bye(m, o);
		break;
	}
}

void menu_silence(struct menu *m, const struct facts *f, struct menu_out *o)
{
	memset(o, 0, sizeof(*o));
	if (m->st == MS_BYE)
		return;
	if (m->repeated) {
		bye(m, o);
		return;
	}
	m->repeated = true;
	/* the prompt asks for the PIN, so people start it again */
	if (!m->checking)
		wipe(m);
	if (m->st == MS_MENU)
		status(m, f, o);
	else if (m->st == MS_CONFIRM)
		say_add(&o->say, "warn");
	else	/* a wrong try in MS_PIN was answered with pin_wrong */
		say_add(&o->say, m->tries ? "pin_wrong" : "greet");
}

void menu_time_up(struct menu *m, struct menu_out *o)
{
	memset(o, 0, sizeof(*o));
	if (m->st != MS_BYE)
		bye(m, o);
}
