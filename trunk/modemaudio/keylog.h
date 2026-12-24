/* Key presses on 4G calls, read from the radio chip's own log (/dev/slog_lte).
 *
 * On 4G a pressed key is no beep in the sound: it comes as small packets, and
 * the chip only notes them in its log, several lines per key:
 *   [IMS]ve: [DTMF] Decode digit=1, coderType=8 status:0 playDtmf:1
 *   [IMS]ve: [DTMF] Decode digit=1, coderType=8 status:256 playDtmf:1
 *   [IMS]ve: [DTMF]: Stop DTMF playing, status=256
 * digit 0-9, 10 = '*', 11 = '#'; status 0 = first packet of a key.
 *
 * Pure logic, no input or output: feed it the bytes and the time, get keys.
 * Design: docs/superpowers/specs/2026-12-23-volte-key-reader-design.md */
#ifndef KEYLOG_H
#define KEYLOG_H
#include <stddef.h>
#include <stdint.h>

/* Old data comes first after opening the log, maybe with keys of the last
 * call. Ignored: this many bytes, or this long when the log is slow. */
#define KEYLOG_OLD_BYTES	(768 * 1024)
#define KEYLOG_OLD_MS		4000

/* When is the same digit a new press? Numbers from seven recorded calls, 2026-12-23/24.
 *
 * The chip writes a Stop line in the same moment as the last key line when the finger
 * is lifted. When packets stop coming, it gives up after about 240 ms and writes Stop
 * too; the next packet then looks like a new press.
 *   Stop at once                    released: the next line is a new press
 *   Stop late, after a long press   packets were missing: still the same press
 *   Stop late, after a tap          the end of the tap was lost: a new press
 * A tap lasts 160 to 180 ms. */
#define KEYLOG_STOP_LATE_BYTES	200000	/* log between the last key line and Stop (0, or 499 kB) */
#define KEYLOG_HOLD_MS		400	/* a press this long is no tap */
#define KEYLOG_RESUME_MS	1000	/* a longer silence ends a long press, too */

/* A new press needs this much log since the last line: more than there is from one
 * packet to the next (60 kB, sometimes 105 kB), less than the shortest pause that phones
 * make (65 ms, 137 kB; the shortest recorded one had 176 kB). In log, not in time,
 * because the reader can stall and catch up in one go. */
#define KEYLOG_PRESS_BYTES	120000
#define KEYLOG_REC_AVG		650	/* a lost record counts as this many bytes */

/* Without a Stop or "first packet" line, only a pause makes a new press. The short one
 * is for when so many records were lost that those lines may have been among them. */
#define KEYLOG_GAP_MS		600
#define KEYLOG_GAP_LOST_MS	200
#define KEYLOG_LOST_MANY	20

/* why a press was counted, for the report: never which key */
enum { KEYLOG_NONE, KEYLOG_OTHER_KEY, KEYLOG_RELEASED, KEYLOG_LATE_STOP, KEYLOG_NO_STOP, KEYLOG_PAUSE };
struct keylog_why { int kind, pause, held; };	/* ms since the last line; how long the press before was */
#define KEYLOG_WHY		3		/* the first ones only: later keys may be a PIN */

#define KEYLOG_REC_MAX		8192	/* longest record believed */
#define KEYLOG_LINE_MAX		128	/* longest part of a key line looked at */

struct keylog {
	uint8_t w[4 * KEYLOG_REC_MAX];	/* bytes not yet looked at */
	size_t have;
	int started, live;		/* first byte seen; past the old data */
	int64_t t0, t_over;		/* time of the first byte, and past KEYLOG_OLD_MS */
	int have_seq, lost_since;	/* lost_since: records lost since the last key line */
	uint32_t seq;
	int held, held_past_first;	/* digit of the current key or -1; saw status != 0 */
	int stopped;			/* the chip's Stop line came after its last line: 1 at once, 2 late */
	int64_t t_press, t_line;	/* time of its first and last line, ms */
	uint64_t b_line, lost_line;	/* bytes and lost at its last line */
	/* counters */
	uint64_t bytes, records, lost, junk;	/* junk: bytes outside any record */
	unsigned long lines, old_lines, keys;
	unsigned long restarts;		/* looked like a new press, but came too soon */
	unsigned long resumed;		/* looked like one, but was a long press with missing packets */
	struct keylog_why why[KEYLOG_WHY];
	/* if set: called with every key line of the chip, before it is counted */
	void (*trace)(const struct keylog *k, const uint8_t *text, size_t n, int64_t now_ms);
};

void keylog_init(struct keylog *k);
/* Feeds n bytes read at now_ms; writes newly pressed keys (0-9 * #) to out,
 * at most max, and returns how many. */
int keylog_feed(struct keylog *k, const uint8_t *p, size_t n, int64_t now_ms, char *out, int max);

/* One call can report a key twice, as a beep and in the log. Returns 1 if the
 * key should be passed on, 0 if it is the other source's copy. */
enum { KEY_BEEP, KEY_LOG };
struct keymerge { char key; int src; int64_t t; };
int keymerge_ok(struct keymerge *m, char key, int src, int64_t now_ms);

#endif
