/* The one restart that waits for the lines to be free. No clock, no files.
 * All times are running times in whole seconds, over 0. */
#ifndef RESTART_H
#define RESTART_H
#include <stdbool.h>
#include <stdint.h>

enum ask_result { ASK_OK, ASK_TOO_SOON, ASK_WAITING };
enum rs_action { RS_NOTHING, RS_RUN, RS_GIVE_UP };

/* All zero: nothing waits and none was done. */
struct restart {
	bool waiting;		/* asked, and not over yet */
	bool running;		/* RS_RUN given out, restart_done() not yet called */
	char name[25];		/* who asked */
	int64_t asked_s, next_s;
	int64_t first_s;	/* the first try, 0 = not tried yet */
	int64_t last_done_s;	/* 0 = none */
};

enum ask_result restart_can(const struct restart *r, int64_t up_s);
/* Changes nothing while one waits or runs. Ask restart_can() first: the 15
 * minutes are not looked at here. */
void restart_ask(struct restart *r, const char *name, int64_t up_s);
/* menu_call_open: the call that asked is still up. RS_RUN sets running, so it
 * comes once per try: run the restart and report it to restart_done().
 * RS_GIVE_UP comes once, and the waiting is over. */
enum rs_action restart_tick(struct restart *r, int64_t up_s, bool menu_call_open);
void restart_done(struct restart *r, int rc, int64_t up_s);	/* modem-restart's exit code */
#endif
