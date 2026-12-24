/* The sound of one call: voice clips as AudioSocket frames of 20 ms, silence
 * when nothing is said, and the hang-up. Never waits for the socket. */
#ifndef PLAYER_H
#define PLAYER_H
#include <stdbool.h>
#include <stdint.h>
#include "say.h"

#define PLAYER_BYTES 320	/* 20 ms: 16-bit, 8 kHz, mono */

struct player {
	struct say say;		/* what is being said */
	int next;		/* the clip after the one in fd */
	int fd;			/* the clip being read, -1 = none */
	uint8_t out[3 + PLAYER_BYTES];	/* the frame on its way to the socket */
	int len, sent;
	bool bye;		/* out holds, or held, the hang-up */
};

void player_open(struct player *p);
void player_close(struct player *p);
/* Say this instead of what is being said. */
void player_say(struct player *p, const struct say *s);
void player_stop(struct player *p);
bool player_busy(const struct player *p);
/* The next 20 ms of <folder>/<clip>.sln. If the frame before isn't wholly out
 * yet, that one goes on and this one is lost. A clip that can't be used is
 * skipped, and logged once. */
void player_frame(struct player *p, const char *folder, int sock);
/* Sends the hang-up after what is still on its way. Call it until the peer
 * closes; no player_frame() after it. */
void player_hangup(struct player *p, int sock);
#endif
