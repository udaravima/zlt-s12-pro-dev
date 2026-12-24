/* Settings reader (/etc/config/mobiletrunk, UCI text format) and dial rules. */
#ifndef RULES_H
#define RULES_H
#include <stdbool.h>
#include "edge.h"

#define MT_MAX_EMERGENCY 8
#define MT_MAX_DIRECT_ALLOW 16

struct mt_conf {
	bool enabled;
	bool house_menu;       /* the phone menu; off unless the file says 1 */
	char second[33];       /* SIP extension of the second phone, "" if none or rejected */
	bool second_rejected;  /* the configured value failed ext_valid() */
	char fibre[33];        /* netifd name of the fibre WAN */
	char emergency[MT_MAX_EMERGENCY][8];
	int nemergency;
	char direct_allow[MT_MAX_DIRECT_ALLOW][24];
	int ndirect_allow;
};

/* 0 = file read, 1 = file missing (defaults used), -1 = unreadable (defaults left in *c).
 * Emergency list: invalid entries and repeats are skipped; the first
 * MT_MAX_EMERGENCY distinct entries are kept (trunk-setup refuses more). */
int conf_load(const char *path, struct mt_conf *c);

/* ^[A-Za-z0-9_-]{1,32}$. Guards the value later placed in Dial(PJSIP/${SECOND},20). */
bool ext_valid(const char *s);

/* True if caller matches an entry in c->direct_allow (normalizing +94/0/9-digit). */
bool direct_allowed(const char *caller, const struct mt_conf *c);

enum dial_class { DIAL_NORMAL, DIAL_EMERGENCY, DIAL_RULE };
enum dial_class dial_classify(const char *digits, const struct mt_conf *c);

enum refusal { REF_NONE, REF_BUSY, REF_OUTAGE, REF_RULE, REF_PAUSED };
/* Order: rule, paused (emergency exempt), busy (emergency too), outage (emergency exempt). */
enum refusal dial_decide(const char *digits, const struct mt_conf *c, bool line_busy, enum wan_state wan);
const char *refusal_name(enum refusal r);
#endif
