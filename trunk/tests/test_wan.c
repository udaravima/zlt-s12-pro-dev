#include "t.h"
#include "wan.h"

T(fibre_wins)          { struct wan w = {0}; wan_set_links(&w, true, false, 0); CHECK(wan_state(&w, 0) == WAN_FIBRE); }
T(lte_and_none)        { struct wan w = {0}; wan_set_links(&w, false, true, 0); CHECK(wan_state(&w, 0) == WAN_LTE);
                         wan_set_links(&w, false, false, 1); CHECK(wan_state(&w, 1) == WAN_NONE); }
T(hold_after_call)     { struct wan w = {0}; wan_set_links(&w, false, true, 0); wan_call_started(&w, 0);
                         wan_set_links(&w, false, false, 1000); CHECK(wan_state(&w, 1000) == WAN_LTE);
                         CHECK(wan_deadline(&w) == -1);
                         wan_after_call_check(&w, true, 40000); CHECK(wan_deadline(&w) == 160000);
                         CHECK(wan_state(&w, 159999) == WAN_LTE); CHECK(wan_state(&w, 160000) == WAN_NONE); }
T(no_hold_no_deadline) { struct wan w = {0}; CHECK(wan_deadline(&w) == -1);
                         wan_set_links(&w, false, true, 0); CHECK(wan_deadline(&w) == -1); }
T(hold_ends_on_lte)    { struct wan w = {0}; wan_set_links(&w, false, true, 0); wan_call_started(&w, 0);
                         wan_set_links(&w, false, false, 1000); wan_after_call_check(&w, true, 40000);
                         wan_set_links(&w, false, true, 50000); CHECK(wan_state(&w, 50000) == WAN_LTE);
                         CHECK(!w.hold); CHECK(wan_deadline(&w) == -1);
                         wan_set_links(&w, false, false, 60000); CHECK(wan_state(&w, 60000) == WAN_NONE); }
T(no_hold_if_lte_was_down) { struct wan w = {0}; wan_call_started(&w, 0); wan_set_links(&w, false, false, 5);
                         CHECK(wan_state(&w, 5) == WAN_NONE); }
T(no_ifup_clears_hold) { struct wan w = {0}; wan_set_links(&w, false, true, 0); wan_call_started(&w, 0);
                         wan_set_links(&w, false, false, 1000); CHECK(wan_state(&w, 1000) == WAN_LTE);
                         wan_after_call_check(&w, false, 2000); CHECK(wan_state(&w, 2000) == WAN_NONE);
                         CHECK(!w.watch); CHECK(wan_deadline(&w) == -1); }
T(fibre_back_in_hold)  { struct wan w = {0}; wan_set_links(&w, false, true, 0); wan_call_started(&w, 0);
                         wan_set_links(&w, false, false, 1000); wan_after_call_check(&w, true, 2000);
                         wan_set_links(&w, true, false, 3000); CHECK(wan_state(&w, 3000) == WAN_FIBRE);
                         wan_set_links(&w, false, false, 4000); CHECK(wan_state(&w, 4000) == WAN_LTE);
                         CHECK(wan_state(&w, 122000) == WAN_NONE); }
T(hold_survives_next_call) { struct wan w = {0}; wan_set_links(&w, false, true, 0); wan_call_started(&w, 0);
                         wan_set_links(&w, false, false, 1000); wan_after_call_check(&w, true, 2000);
                         CHECK(wan_deadline(&w) == 122000);
                         wan_call_started(&w, 3000); CHECK(!w.watch);
                         wan_set_links(&w, false, false, 50000); CHECK(wan_state(&w, 50000) == WAN_LTE);
                         wan_after_call_check(&w, true, 100000); CHECK(wan_deadline(&w) == 220000);
                         CHECK(wan_state(&w, 219999) == WAN_LTE); CHECK(wan_state(&w, 220000) == WAN_NONE); }

/* hold armed by call 1's check at 40000 -> deadline D = 160000 */
static void armed(struct wan *w)
{
	wan_set_links(w, false, true, 0); wan_call_started(w, 0);
	wan_set_links(w, false, false, 1000); wan_after_call_check(w, true, 40000);
}
T(call_during_hold_rearms) { struct wan w = {0}; armed(&w); int64_t D = wan_deadline(&w); CHECK(D == 160000);
                         wan_call_started(&w, D - 1000); CHECK(wan_deadline(&w) == -1);
                         wan_tick(&w, D + 50000); CHECK(wan_state(&w, D + 50000) == WAN_LTE);
                         CHECK(wan_deadline(&w) == -1);
                         wan_after_call_check(&w, true, D + 60000); CHECK(wan_deadline(&w) == D + 180000);
                         CHECK(wan_state(&w, D + 179999) == WAN_LTE); CHECK(wan_state(&w, D + 180000) == WAN_NONE); }
T(tick_expires_hold)   { struct wan w = {0}; armed(&w); int64_t D = wan_deadline(&w);
                         wan_tick(&w, D - 1); CHECK(wan_deadline(&w) == D);
                         wan_tick(&w, D); CHECK(wan_deadline(&w) == -1); CHECK(wan_state(&w, D) == WAN_NONE); CHECK(!w.hold); }
T(expired_hold_not_resurrected) { struct wan w = {0}; armed(&w); int64_t D = wan_deadline(&w);
                         wan_after_call_check(&w, true, D + 10000); CHECK(wan_state(&w, D + 10000) == WAN_NONE);
                         CHECK(wan_deadline(&w) == -1); }
T(call_after_expiry_no_hold) { struct wan w = {0}; armed(&w); int64_t D = wan_deadline(&w);
                         wan_call_started(&w, D + 5000); CHECK(!w.watch); CHECK(!w.hold);
                         wan_set_links(&w, false, false, D + 6000); CHECK(wan_state(&w, D + 6000) == WAN_NONE); }

/* M1: a hold deadline that passed while mobiled was blocked must wake the
 * loop at once (timeout 0), never be skipped (poll would then sleep forever). */
T(timeout_counts_passed_deadline) { struct wan w = {0}; armed(&w); int64_t D = wan_deadline(&w);
                         CHECK(wan_timeout(&w, D - 500, -1) == 500);
                         CHECK(wan_timeout(&w, D - 500, 200) == 200);
                         CHECK(wan_timeout(&w, D - 500, 900) == 500);
                         CHECK(wan_timeout(&w, D, -1) == 0);
                         CHECK(wan_timeout(&w, D + 7000, -1) == 0);    /* passed during a run_wait */
                         CHECK(wan_timeout(&w, D + 7000, 3000) == 0);
                         struct wan n = {0}; CHECK(wan_timeout(&n, 5, -1) == -1); CHECK(wan_timeout(&n, 5, 40) == 40); }

int main(void)
{
	RUN(fibre_wins); RUN(lte_and_none); RUN(hold_after_call); RUN(no_hold_no_deadline);
	RUN(hold_ends_on_lte); RUN(no_hold_if_lte_was_down); RUN(no_ifup_clears_hold);
	RUN(fibre_back_in_hold); RUN(hold_survives_next_call);
	RUN(call_during_hold_rearms); RUN(tick_expires_hold); RUN(expired_hold_not_resurrected);
	RUN(call_after_expiry_no_hold); RUN(timeout_counts_passed_deadline);
	return t_exit();
}
