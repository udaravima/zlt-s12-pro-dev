/* The restart of the modem that somebody asked for by phone: waits for the end
 * of the call, runs modem-restart, and tells how it ended.
 *
 * Its own note, last-restart ("up=", "boot=", "res="), is for the voice and for
 * the 15 minutes after a stop or a crash. res is
 *   started            it runs, or this program was gone before its end
 *   done               it ended, and last-result says how
 *   failed             killed, hung, or exit 1, and last-result doesn't say how
 *   no-details         exit 0, and last-result doesn't say more
 *   refused, gave-up   nothing was restarted */
#ifndef ASKED_H
#define ASKED_H
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include "admin.h"
#include "restart.h"

/* Reads when the last one was. p must stay valid. */
void asked_open(const struct hc_paths *p);
/* Whether one may be asked for now. */
enum ask_result asked_can(void);
/* Only after asked_can() said ASK_OK in the same turn of the loop. */
void asked_for(const char *person, const char *phone);
/* One waits or runs: call asked_step() about once a second. */
bool asked_busy(void);
/* call_up: the call that asked for it hasn't ended yet. */
void asked_step(bool call_up);
/* A child process has ended. false if it wasn't modem-restart. */
bool asked_ended(pid_t pid, int status);
/* The service stops: one that waits is given up, one that runs goes on alone. */
void asked_stop(void);
#endif
