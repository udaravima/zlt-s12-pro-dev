/* What the house's state files say, for the voice menu. What a file doesn't
 * clearly say stays unknown. */
#ifndef FACTS_H
#define FACTS_H
#include <stdbool.h>
#include <stdint.h>

enum fact { F_UNKNOWN, F_GOOD, F_BAD };
enum last_restart { LR_NONE, LR_OK, LR_FAILED, LR_NOT_DONE };
#define FOR_UNKNOWN      -1	/* no start time was saved */
#define FOR_BEFORE_START -2	/* the state began before the router last started */

/* All times are in seconds of running time. */
struct facts {
	enum fact fibre, internet, lte, sms;
	int64_t fibre_for_s;		/* seconds, or FOR_* */
	bool stale;			/* house-notify's last tick is over 300 s old, missing, or of another start */
	enum last_restart last;		/* of the last 86400 s, else LR_NONE */
	bool last_lte_back, last_sms_back;	/* only with LR_OK */
	bool last_gone;			/* only with LR_FAILED: the modem didn't come back at all */
	int64_t last_ago_s, up_s;	/* up_s: since the router started, -1 = unknown */
};
/* state_dir: house-notify's state folder; mr_result: modem-restart's
 * last-result; own_result: housecall's last-restart; uptime and boot_id: the
 * two /proc files. */
struct facts_paths { const char *state_dir, *mr_result, *own_result, *uptime, *boot_id; };

/* A missing or odd file gives F_UNKNOWN, and so does a fact that house-notify's
 * last tick didn't check. */
void facts_read(const struct facts_paths *p, struct facts *f);
/* When housecall last did a restart, from its own file: its end ("done",
 * "failed", "no-details"), or its beginning if housecall was gone before the
 * end ("started"). 0 = not since the router started. */
int64_t facts_last_done(const struct facts_paths *p);
#endif
