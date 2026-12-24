/* Who may use the menu: the people file, PINs, wrong tries and locks.
 * Whatever is unclear, damaged or unsafe lets nobody in.
 * Files must be regular, owned by the running user, closed to all others and
 * have one name only. */
#ifndef PEOPLE_H
#define PEOPLE_H
#include <stdbool.h>
#include <stdint.h>
#include "caller.h"

#define HC_MAX_PEOPLE 8
#define HC_MAX_PHONES 4
#define HC_CALL_TRIES 3
#define HC_LOCK_AFTER 5
#define HC_LOCK_S     3600

/* id: 1 to 8 letters or digits. phone: digits; 7 or more is a mobile number,
 * 2 to 6 an extension. hash: empty while the person has no PIN. */
struct person { char id[9], name[25], phone[HC_MAX_PHONES][25], hash[64]; int nphones; bool may_restart; };
struct people { struct person p[HC_MAX_PEOPLE]; int n; };

/* 0; 1 missing; -1 unsafe or damaged. *out is empty unless 0. */
int  people_load(const char *path, struct people *out);
/* Temporary file, fsync, rename, fsync of the folder; 0600. 0, or -1, also for
 * a list that people_check() refuses. After -1 the old file is still there,
 * except when only the folder's fsync failed: then the new one is in place but
 * a power cut may bring back the old one. */
int  people_save(const char *path, const struct people *in);
/* NULL, or what is wrong, for a person to read. */
const char *people_check(const struct people *all);
/* A SIM number may start with one '+'. NULL if nobody has this phone. */
const struct person *people_by_caller(const struct people *all, const struct caller *c);
const struct person *people_by_id(const struct people *all, const char *id);

/* NULL, or what is wrong; never quotes the PIN. */
const char *pin_check(const char *pin);
/* "$5$" with 16 random characters of salt. 0, or -1 with out empty. */
int  pin_hash(const char *pin, char out[64]);
/* Takes as long for a person without a PIN (or who == NULL) as for one with. */
bool pin_matches(const struct person *who, const char *pin);

/* The tries file belongs to one start of the router: up_s is running time in
 * seconds, and the file must be in a folder that a reboot empties. The folder
 * must exist; a missing file means no wrong tries and is made.
 * If the file can't be read or written, or is damaged, tries_wrong and
 * tries_left return -1: treat that as locked. That includes no room left to
 * count the next try (tries_left reserves it, and wants a free place in the
 * table). up_s must be over 0, or both return -1 and change nothing.
 *
 * Call tries_left right before EVERY pin_matches, not only when the call
 * starts, and go on only if it gives 0. After a wrong PIN call tries_wrong: a
 * result of 5 or more, or -1, means locked. */

/* Wrong tries in a row, this one included; the 5th locks for HC_LOCK_S. Tries
 * during a lock count on (6, 7, ...) without making it longer, so 5 comes once
 * per lock. After the lock the count starts again. */
int     tries_wrong(const char *path, const char *id, int64_t up_s);
/* Seconds still locked, 0 = open. Never more than HC_LOCK_S. */
int64_t tries_left(const char *path, const char *id, int64_t up_s);
/* Forget the wrong tries and the lock. 0, or -1. */
int     tries_clear(const char *path, const char *id);
#endif
