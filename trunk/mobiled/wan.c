#include "wan.h"
#include <limits.h>

#define HOLD_AFTER_IFUP_MS 120000

void wan_tick(struct wan *w, int64_t now_ms)
{
	if (w->hold && w->hold_until_ms > 0 && now_ms >= w->hold_until_ms) {
		w->hold = false;
		w->hold_until_ms = 0;
	}
}

void wan_set_links(struct wan *w, bool fibre_up, bool lte_up, int64_t now_ms)
{
	wan_tick(w, now_ms);
	w->fibre_up = fibre_up;
	w->lte_up = lte_up;
	if (lte_up) {
		w->hold = false;
		w->hold_until_ms = 0;
	} else if (w->watch && !w->hold) {
		w->hold = true;          /* the call knocked LTE over: hold until it returns */
		w->hold_until_ms = 0;
	}
}

void wan_call_started(struct wan *w, int64_t now_ms)
{
	wan_tick(w, now_ms);
	w->watch = w->lte_up;
	if (w->hold)
		w->hold_until_ms = 0;   /* in force until LTE returns or this call's check */
}

void wan_after_call_check(struct wan *w, bool ifup_sent, int64_t now_ms)
{
	wan_tick(w, now_ms);
	if (ifup_sent && w->hold) {
		w->hold_until_ms = now_ms + HOLD_AFTER_IFUP_MS;
	} else {
		w->hold = false;
		w->hold_until_ms = 0;
	}
	w->watch = false;
}

enum wan_state wan_state(const struct wan *w, int64_t now_ms)
{
	if (w->fibre_up)
		return WAN_FIBRE;
	if (w->lte_up)
		return WAN_LTE;
	if (w->hold && (w->hold_until_ms == 0 || now_ms < w->hold_until_ms))
		return WAN_LTE;
	return WAN_NONE;
}

int64_t wan_deadline(const struct wan *w)
{
	return (w->hold && w->hold_until_ms > 0) ? w->hold_until_ms : -1;
}

int wan_timeout(const struct wan *w, int64_t now_ms, int timeout_ms)
{
	int64_t d = wan_deadline(w), left;
	if (d < 0) return timeout_ms;
	left = d <= now_ms ? 0 : d - now_ms;
	if (left > INT_MAX) left = INT_MAX;
	return timeout_ms < 0 || left < timeout_ms ? (int)left : timeout_ms;
}
