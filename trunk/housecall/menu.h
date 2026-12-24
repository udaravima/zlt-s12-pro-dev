/* The voice menu of one call: what is said, asked and done. No clock, no
 * files. After every call of these the caller carries out *o, and wipes
 * o->pin once it has checked it. */
#ifndef MENU_H
#define MENU_H
#include <stdbool.h>
#include "facts.h"
#include "restart.h"	/* enum ask_result */
#include "say.h"

#define MENU_KEY_MS   10000	/* counted from the end of the speech */
#define MENU_TOTAL_MS 180000

enum menu_state { MS_PIN, MS_MENU, MS_CONFIRM, MS_BYE };
enum pin_result { PIN_OK, PIN_WRONG, PIN_NOW_LOCKED, PIN_GONE };	/* GONE: no longer in the people file */
enum menu_event { EV_NONE, EV_UNKNOWN_PHONE, EV_LOCKED, EV_WRONG_PIN, EV_HEARD, EV_ASKED, EV_CONFIRMED };

struct menu {
	enum menu_state st;
	bool may_restart, repeated;
	bool checking;		/* a PIN is out, menu_pin() not yet called */
	char entry[10];
	int nentry, tries;
};

struct menu_out {
	struct say say;		/* n > 0: say this instead of what is being said */
	bool hush;		/* stop talking */
	bool end;		/* hang up once the speech is over */
	char pin[10];		/* not empty: check it and call menu_pin() */
	bool confirm;		/* the restart was confirmed: hand it to restart.c */
	enum menu_event ev;
};

/* known: somebody has this phone, and a PIN */
void menu_start(struct menu *m, bool known, bool locked, bool may_restart, struct menu_out *o);
/* can: what restart_can() answers now */
void menu_key(struct menu *m, char key, const struct facts *f, enum ask_result can, struct menu_out *o);
/* Does nothing unless a PIN was asked for and the call hasn't ended. */
void menu_pin(struct menu *m, enum pin_result r, const struct facts *f, struct menu_out *o);
void menu_silence(struct menu *m, const struct facts *f, struct menu_out *o);	/* 10 s without a key; wipes a half-typed PIN */
void menu_time_up(struct menu *m, struct menu_out *o);				/* 180 s in the menu */
#endif
