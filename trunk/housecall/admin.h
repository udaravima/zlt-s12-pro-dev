/* `housecall admin …` for the web page and `housecall door …` for Asterisk,
 * and what they share with the service: the paths, and starting a program. */
#ifndef ADMIN_H
#define ADMIN_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "facts.h"

#define HC_PATH 256

/* The HOUSECALL_* variables replace the paths for tests. */
struct hc_paths {
	const char *people, *conf, *run, *history, *uptime, *uci, *init;
	/* the service only */
	const char *voice, *modem_restart, *notify;
	struct facts_paths facts;
	/* in the run folder */
	char ready[HC_PATH], clock_set[HC_PATH], tries[HC_PATH], admin_lock[HC_PATH], last_restart[HC_PATH];
};
/* 0, or -1 if the run folder's name is too long. *p can't be copied: a part of
 * it points into itself. */
int hc_paths_fill(struct hc_paths *p);

/* Makes the run folder, 0755, if it is missing; its parent must exist. 0, or -1. */
int hc_run_make(const struct hc_paths *p);
/* Running time in whole seconds; 0 if it can't be read. */
int64_t hc_uptime(const struct hc_paths *p);
/* The ID of this start of the router. 0, or -1. */
int hc_boot_id(const struct hc_paths *p, char *out, size_t cap);
/* Runs argv[0] without a shell, in a session of its own, with nothing of ours
 * left open and its output thrown away. Its process number, or -1. 127 is its
 * exit code if it could not be run. */
pid_t hc_start(char *const argv[]);
/* The ready file: "<process number> <running time in s> <free places>". It is
 * there only while the menu is open, and the service renews it: one that is
 * older than HC_READY_S belongs to a service that is stuck. */
#define HC_READY_S 10
/* 0, or -1. */
int hc_ready_put(const struct hc_paths *p, int places);
/* How many more calls the service can take, or -1: the menu is closed, or the
 * service is gone or stuck. */
int hc_ready_places(const struct hc_paths *p);

/* Both get main()'s arguments: argv[1] is "admin" or "door". The exit code. */
int admin_main(int argc, char **argv);
int door_main(int argc, char **argv);
#endif
