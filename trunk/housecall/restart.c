/* The waiting restart; see restart.h. */
#include <stdio.h>
#include "restart.h"

#define BETWEEN_S	900	/* one per 15 minutes */
#define AGAIN_S		15
#define GIVE_UP_S	300	/* from the first try */

/* modem-restart's exit codes; all others end the waiting too */
#define RC_DONE		0
#define RC_FAILED	1	/* done, but the modem didn't come back right */
#define RC_CALL_UP	3

enum ask_result restart_can(const struct restart *r, int64_t up_s)
{
	if (r->waiting || r->running)
		return ASK_WAITING;
	if (r->last_done_s && up_s - r->last_done_s < BETWEEN_S)
		return ASK_TOO_SOON;
	return ASK_OK;
}

void restart_ask(struct restart *r, const char *name, int64_t up_s)
{
	if (r->waiting || r->running)
		return;
	r->waiting = true;
	snprintf(r->name, sizeof(r->name), "%s", name);
	r->asked_s = r->next_s = up_s;
	r->first_s = 0;
}

enum rs_action restart_tick(struct restart *r, int64_t up_s, bool menu_call_open)
{
	if (!r->waiting || r->running)
		return RS_NOTHING;
	if (r->first_s && up_s - r->first_s >= GIVE_UP_S) {
		r->waiting = false;
		return RS_GIVE_UP;
	}
	if (menu_call_open || up_s < r->next_s)
		return RS_NOTHING;
	if (!r->first_s)
		r->first_s = up_s;
	r->running = true;
	return RS_RUN;
}

void restart_done(struct restart *r, int rc, int64_t up_s)
{
	if (!r->running)
		return;
	r->running = false;
	if (rc == RC_CALL_UP) {
		r->next_s = up_s + AGAIN_S;
		return;
	}
	r->waiting = false;
	if (rc == RC_DONE || rc == RC_FAILED)
		r->last_done_s = up_s;
}
