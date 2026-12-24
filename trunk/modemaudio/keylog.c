/* Finds pressed keys in the radio chip's log; see keylog.h.
 *
 * The log is a row of records (all numbers little-endian):
 *   0  7e 7e 7e 7e     start mark
 *   4  length (2)      of everything after the start mark
 *   6  01, kind        9c = program log (the key lines are here), 9d = signal data
 *   8  5a 5a, ?? ??
 *  12  counter (4)     +1 per record of this kind; a gap in kind 9c = records lost
 *  16  contents
 * Every byte is searched for key lines, in a record or not, so the format only
 * matters for counting losses. */
#define _GNU_SOURCE
#include <string.h>
#include "keylog.h"

#define HDR 16
static const uint8_t START[4] = { 0x7e, 0x7e, 0x7e, 0x7e };
static const char MARK[] = "[DTMF]";			/* both lines have it */
static const char DECODE[] = "[DTMF] Decode digit=";
static const char STOP[] = "[DTMF]: Stop DTMF playing";	/* the key was released */
static const char STATUS[] = " status:";
#define LEN(s) (sizeof(s) - 1)
#define IS(p, end, s) ((size_t)((end) - (p)) >= LEN(s) && !memcmp(p, s, LEN(s)))
static const char names[] = "0123456789*#";

struct out { char *p; int n, max; };

void keylog_init(struct keylog *k)
{
	memset(k, 0, sizeof *k);
	k->held = -1;
}

/* a decimal number of 1 to 4 digits at p, or -1; also -1 if the bytes end right
 * after it, because "1" could then be a cut-off "10" */
static int number(const uint8_t *p, const uint8_t *end)
{
	int v = 0, n = 0;
	for (; p < end && *p >= '0' && *p <= '9'; p++)
		if (++n > 4) return -1;
		else v = v * 10 + *p - '0';
	return n && p < end ? v : -1;
}

/* log since the last key line, lost records included */
static uint64_t log_since(const struct keylog *k)
{
	return k->bytes - k->b_line + (k->lost - k->lost_line) * KEYLOG_REC_AVG;
}

/* The same digit again: why is it a new press? KEYLOG_NONE: it isn't. See keylog.h. */
static int again(struct keylog *k, int status, int64_t now)
{
	int64_t pause = now - k->t_line;

	if (k->stopped == 2 && k->t_line - k->t_press >= KEYLOG_HOLD_MS && pause < KEYLOG_RESUME_MS) {
		k->resumed++;
		return KEYLOG_NONE;
	}
	/* after Stop, a lost record may have held the first line of a new press */
	if ((status == 0 && k->held_past_first) || (k->stopped && k->lost_since)) {
		if (log_since(k) >= KEYLOG_PRESS_BYTES || pause >= KEYLOG_GAP_LOST_MS)
			return k->stopped == 2 ? KEYLOG_LATE_STOP : k->stopped ? KEYLOG_RELEASED : KEYLOG_NO_STOP;
		k->restarts++;
		return KEYLOG_NONE;
	}
	return pause >= (k->lost - k->lost_line >= KEYLOG_LOST_MANY ? KEYLOG_GAP_LOST_MS : KEYLOG_GAP_MS) ?
	       KEYLOG_PAUSE : KEYLOG_NONE;
}

/* one key line: is it a new key, or more of the one held? */
static void key_line(struct keylog *k, int digit, int status, int64_t now, struct out *o)
{
	if (digit < 0 || digit > 11) return;
	if (!k->live) { k->old_lines++; return; }
	k->lines++;
	int why = digit != k->held ? KEYLOG_OTHER_KEY : again(k, status, now);
	if (why) {
		if (k->keys < KEYLOG_WHY)
			k->why[k->keys] = (struct keylog_why){ why, k->keys ? (int)(now - k->t_line) : 0,
							       (int)(k->t_line - k->t_press) };
		k->held = digit;
		k->held_past_first = 0;
		k->t_press = now;
		k->keys++;
		if (o->n < o->max) o->p[o->n++] = names[digit];
	}
	if (status != 0) k->held_past_first = 1;
	k->lost_since = k->stopped = 0;
	k->t_line = now;
	k->b_line = k->bytes;
	k->lost_line = k->lost;
}

static void stop_line(struct keylog *k)
{
	if (!k->stopped) k->stopped = log_since(k) >= KEYLOG_STOP_LATE_BYTES ? 2 : 1;
	k->held_past_first = 1;
	k->lost_since = 0;
}

/* key lines that start in [p, limit); their text may run on to end */
static void search(struct keylog *k, const uint8_t *p, const uint8_t *limit, const uint8_t *end,
		   int64_t now, struct out *o)
{
	for (; p < limit && (p = memmem(p, (size_t)(end - p), MARK, LEN(MARK))) && p < limit; p += LEN(MARK)) {
		if (k->trace) k->trace(k, p, end - p > KEYLOG_LINE_MAX ? KEYLOG_LINE_MAX : (size_t)(end - p), now);
		if (IS(p, end, STOP)) { stop_line(k); continue; }
		if (!IS(p, end, DECODE)) continue;
		const uint8_t *d = p + LEN(DECODE), *stop = end - p > KEYLOG_LINE_MAX ? p + KEYLOG_LINE_MAX : end;
		const uint8_t *z = memchr(d, 0, (size_t)(stop - d)), *s;
		if (z) stop = z + 1;
		s = memmem(d, (size_t)(stop - d), STATUS, LEN(STATUS));
		/* no status: count it as "not the first", the careful guess */
		key_line(k, number(d, stop), s ? number(s + LEN(STATUS), stop) : -1, now, o);
	}
}

static void count(struct keylog *k, const uint8_t *r)
{
	uint32_t seq = r[12] | r[13] << 8 | r[14] << 16 | (uint32_t)r[15] << 24, gap = seq - k->seq - 1;

	if (k->live) k->records++;
	if (r[7] != 0x9c) return;
	if (k->have_seq && gap) {
		if (k->live && gap < 0x80000000u) k->lost += gap;	/* else it started over */
		k->lost_since = 1;
	}
	k->have_seq = 1;
	k->seq = seq;
}

static void passed(struct keylog *k, size_t n)
{
	k->bytes += n;
	if (k->bytes >= KEYLOG_OLD_BYTES) k->live = 1;
}

/* Looks at the bytes in w that are complete; returns how many it is done with. */
static size_t look(struct keylog *k, int64_t now, struct out *o)
{
	size_t off = 0;

	for (;;) {
		const uint8_t *r = k->w + off, *end = k->w + k->have;
		size_t left = k->have - off;

		if (left < sizeof START) return off;
		if (!memcmp(r, START, sizeof START)) {
			if (left < HDR) return off;
			size_t len = 4 + (size_t)(r[4] | r[5] << 8);
			if (r[6] == 1 && r[8] == 0x5a && r[9] == 0x5a && len >= HDR && len <= KEYLOG_REC_MAX) {
				if (left < len) return off;
				count(k, r);
				search(k, r + HDR, r + len, r + len, now, o);
				passed(k, len);
				off += len;
				continue;
			}
		}
		/* not a record: search up to the next start mark, or keep the
		 * last bytes, where a line may be cut in two */
		const uint8_t *next = memmem(r + 1, left - 1, START, sizeof START);
		size_t n = next ? (size_t)(next - r) : left > KEYLOG_LINE_MAX ? left - KEYLOG_LINE_MAX : 0;
		if (!n) return off;
		search(k, r, r + n, next ? next : end, now, o);
		if (k->live) k->junk += n;
		passed(k, n);
		off += n;
	}
}

int keylog_feed(struct keylog *k, const uint8_t *p, size_t n, int64_t now, char *out, int max)
{
	struct out o = { out, 0, max };

	if (!k->started && n) { k->started = 1; k->t0 = now; }
	/* a slow log: the block that crosses the time limit can still be an old one
	 * that was held back, so go live with the reads after it */
	if (!k->live && now - k->t0 >= KEYLOG_OLD_MS) {
		if (!k->t_over) k->t_over = now;
		else if (now - k->t_over >= 100) k->live = 1;
	}
	while (n) {
		size_t c = sizeof k->w - k->have;
		if (c > n) c = n;
		memcpy(k->w + k->have, p, c);
		k->have += c;
		p += c;
		n -= c;
		size_t done = look(k, now, &o);	/* leaves less than one record */
		memmove(k->w, k->w + done, k->have - done);
		k->have -= done;
	}
	return o.n;
}

int keymerge_ok(struct keymerge *m, char key, int src, int64_t now)
{
	if (m->key == key && m->src != src && now - m->t < 1000) return 0;
	m->key = key;
	m->src = src;
	m->t = now;
	return 1;
}
