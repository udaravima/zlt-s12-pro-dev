/* WAN state with the LTE recovery hold. Pure logic: no I/O, no clock reads. */
#ifndef WAN_H
#define WAN_H
#include <stdbool.h>
#include <stdint.h>
#include "edge.h"

struct wan {
	bool fibre_up, lte_up;
	bool watch;           /* a call started while LTE was up */
	bool hold;            /* report LTE although the link is down (recovery) */
	int64_t hold_until_ms; /* 0 = until LTE returns */
};

void wan_set_links(struct wan *w, bool fibre_up, bool lte_up, int64_t now_ms);
/* Expire a hold whose deadline has passed (now_ms >= hold_until_ms > 0). Every mutator does this first. */
void wan_tick(struct wan *w, int64_t now_ms);
void wan_call_started(struct wan *w, int64_t now_ms);
void wan_after_call_check(struct wan *w, bool ifup_sent, int64_t now_ms);
enum wan_state wan_state(const struct wan *w, int64_t now_ms);
/* Hold deadline in ms, or -1 when there is none (no hold, or hold until LTE returns). */
int64_t wan_deadline(const struct wan *w);
/* A poll timeout (ms, -1 = none) cut short by the hold deadline: the time
 * left until it, or 0 once it has passed (a deadline that went by during
 * blocking work must still expire the hold at once). */
int wan_timeout(const struct wan *w, int64_t now_ms, int timeout_ms);
#endif
