#include <stdlib.h>
#include "t.h"
#include "keylog.h"

/* ---- a fake chip log ---- */

static struct keylog k;
static uint32_t seq;
static int64_t now;
static char got[64];
static int ngot;
static size_t split;		/* > 0: feed in pieces of this many bytes */

static void feed(const uint8_t *p, size_t n)
{
	while (n) {
		size_t c = split && split < n ? split : n;
		ngot += keylog_feed(&k, p, c, now, got + ngot, (int)sizeof got - 1 - ngot);
		p += c;
		n -= c;
	}
	got[ngot] = 0;
}

static size_t put16(uint8_t *b, unsigned v) { b[0] = v & 255; b[1] = v >> 8; return 2; }

/* one record of kind 0x9c (or 0x9d) with this payload */
static size_t record(uint8_t *b, int kind, uint32_t sq, const void *pay, size_t n)
{
	size_t o = 0;
	memset(b, 0x7e, 4); o = 4;
	o += put16(b + o, (unsigned)(12 + n));
	b[o++] = 1; b[o++] = (uint8_t)kind;
	b[o++] = 0x5a; b[o++] = 0x5a;
	b[o++] = 0x4a; b[o++] = 0x07;
	o += put16(b + o, sq & 0xffff);
	o += put16(b + o, sq >> 16);
	memcpy(b + o, pay, n);
	return o + n;
}

static size_t text_record(uint8_t *b, uint32_t sq, const char *text)
{
	uint8_t p[512];
	size_t t = strlen(text) + 1, o = 0;
	o += put16(p + o, (unsigned)(6 + 4 + t));
	o += put16(p + o, 0x198);
	o += put16(p + o, 0);
	o += put16(p + o, 0x9104);
	o += put16(p + o, (unsigned)(4 + t));
	memcpy(p + o, text, t);
	return record(b, 0x9c, sq, p, o + t);
}

static void say(const char *text)
{
	uint8_t b[600];
	feed(b, text_record(b, seq++, text));
}

static void line(int digit, int status)
{
	char t[128];
	snprintf(t, sizeof t, "[IMS]ve: [DTMF] Decode digit=%d, coderType=8 status:%d playDtmf:1\n", digit, status);
	say(t);
}

static void stop(void) { say("[IMS]ve: [DTMF]: Stop DTMF playing, status=256"); say("[IMS]ve: [DTMF]Stop Play: isStarted=1"); }

/* the last line of a key with its Stop line in the same record, as the chip seems to write them */
static void last_line_and_stop(int digit)
{
	uint8_t p[256] = { 0 }, b[300];
	size_t o = put16(p, 160);
	o += put16(p + o, 0x198); o += put16(p + o, 0);
	o += put16(p + o, 0x9104); o += put16(p + o, 72);
	snprintf((char *)p + o, 68, "[IMS]ve: [DTMF] Decode digit=%d, coderType=8 status:256 playDtmf:1", digit); o += 68;
	o += put16(p + o, 0x9104); o += put16(p + o, 52);
	strcpy((char *)p + o, "[IMS]ve: [DTMF]: Stop DTMF playing, status=256"); o += 48;
	feed(b, record(b, 0x9c, seq++, p, o));
}

/* binary records, about n bytes */
static void noise(size_t n)
{
	static uint8_t pool[4096];
	uint8_t b[700];
	if (!pool[0]) for (size_t i = 0; i < sizeof pool; i++) pool[i] = (uint8_t)(rand() | 1);	/* no 7e */
	while (n > 600) {
		n -= 600;
		feed(b, record(b, 0x9c, seq++, pool + rand() % 3000, 584));
	}
}

/* the log goes on for this long, as in a call: about 3 MB a second */
static void flow(int ms) { now += ms; noise((size_t)ms * 3000); }

static void fresh(void) { keylog_init(&k); seq = 1000; now = 50000; ngot = 0; got[0] = 0; split = 0; }
static void live(void) { fresh(); noise(KEYLOG_OLD_BYTES + 2000); now += 500; }

/* a key as the chip logs it: first packet, then every 20 ms */
static void press(int digit, int ms)
{
	line(digit, 0);
	for (int t = 20; t <= ms; t += 20) { flow(20); line(digit, 256); }
}

/* the same in a log that hardly flows, as before a call */
static void slow_press(int digit)
{
	line(digit, 0);
	for (int i = 0; i < 5; i++) { now += 20; line(digit, 256); }
}

/* ---- tests ---- */

T(one_key_many_lines)   { live(); press(1, 160); CHECK_STR(got, "1"); CHECK(k.lines == 9); CHECK(k.keys == 1); }
T(all_keys)             { live(); for (int d = 0; d < 12; d++) { press(d, 100); flow(300); } CHECK_STR(got, "0123456789*#"); }
T(other_events_ignored) { live(); press(12, 60); press(15, 60); press(16, 60); press(99, 60); CHECK_STR(got, "");
                          press(7, 60); CHECK_STR(got, "7"); }
T(hold_3_s)             { live(); press(5, 3000); CHECK_STR(got, "5"); }
T(fast_double_press)    { live(); press(0, 80); flow(60); press(0, 80); CHECK_STR(got, "00"); }
T(single_line_key)      { live(); line(4, 256); now += 700; line(5, 256); CHECK_STR(got, "45"); }

/* the start line of the second press is missing */
T(double_press_start_lost)
{
	live(); press(0, 80); now += 250; seq += 30; line(0, 256); CHECK_STR(got, "00");	/* many records lost: 250 ms is a new key */
	live(); press(0, 80); now += 250; seq += 3; line(0, 256); CHECK_STR(got, "0");	/* a few are always lost: they say nothing */
	live(); press(0, 80); now += 250; line(0, 256); CHECK_STR(got, "0");		/* none lost: the network paused */
	live(); press(0, 80); now += 700; line(0, 256); CHECK_STR(got, "00");		/* but not that long */
	live(); press(0, 80); now += 120; seq += 3; line(0, 256); CHECK_STR(got, "0");	/* lost lines inside one key */
}

/* the same, but the chip's Stop line was seen: a lost record can only be the
 * start of a new press, even after the shortest pause that phones make (65 ms) */
T(double_press_start_lost_after_stop)
{
	for (int pause = 40; pause <= 250; pause += 10) {
		live(); press(1, 80); stop(); flow(200);
		press(0, 80); flow(20); last_line_and_stop(0);
		flow(pause); seq += 1; flow(20); line(0, 256); flow(20); line(0, 256);
		CHECK_STR(got, "100");
	}
	/* nothing lost: a line after Stop still belongs to the same press */
	live(); press(0, 80); stop(); now += 20; line(0, 256); CHECK_STR(got, "0");
	/* a loss before the Stop line says nothing about what follows it */
	live(); press(0, 80); seq += 2; stop(); now += 20; line(0, 256); CHECK_STR(got, "0");
	/* a very short press: one line, Stop, and again */
	live(); line(0, 0); stop(); flow(60); line(0, 0); CHECK_STR(got, "00");
}

/* The chip's own beep gives up during a long hold and starts again with each
 * packet that still comes: the call of 2026-12-23, 23:11, where one press gave
 * 17 keys. How the lines looked is a guess; the pace (16 in a second) is not.
 * gap: ms from one packet to the next; 35 ms is 105 kB, the most recorded inside a
 * press (without missing packets). */
static void restarts(int digit, int n, int lost, int gap)
{
	for (int i = 0; i < n; i++) {
		seq += (uint32_t)lost;
		line(digit, 0);
		say("[IMS]ve: [DTMF]Start Play: dtmf_key:1,duration:1000,isStarted:0");
		if (i % 3) { flow(20); line(digit, 256); }
		stop();
		flow(gap);
	}
}

T(long_hold_restarts)
{
	for (int i = 0; i < 12; i++) {
		int lost = i % 3, gap = 20 + i / 3 * 5;
		live(); press(1, 2500); restarts(1, 16, lost, gap);
		flow(150); press(0, 160); stop(); flow(150); press(0, 160); stop();
		CHECK_STR(got, "100"); CHECK(k.keys == 3); CHECK(k.restarts >= 16);
	}
	live(); press(1, 160); stop(); CHECK(k.restarts == 0);
}

/* The reader can stall and then catch up in one go. So the pause between two
 * presses is measured in log, not in time. */
T(stalled_reader)
{
	live(); press(0, 80); stop(); noise(170 * 3000); press(0, 80); CHECK_STR(got, "00");	/* the pause was read in no time */
	live(); press(0, 80); stop(); now += 150; noise(60000); line(0, 0); CHECK_STR(got, "0");	/* 20 ms of log, read late */
	live(); press(0, 80); stop(); seq += 300; noise(3000); line(0, 0); CHECK_STR(got, "00");	/* most of the pause was lost */
	live(); press(0, 80); stop(); now += KEYLOG_GAP_LOST_MS; line(0, 0); CHECK_STR(got, "00");	/* a log that hardly flows */
}

/* two quick presses: the finger was lifted, so the pause may be as short as phones
 * make it (65 ms; the log then runs at 2.1 kB per ms, measured on 2026-12-24) */
T(quick_double_press)
{
	for (int ms = 65; ms < 240; ms += 5) {
		live(); press(1, 160); stop(); flow(150);
		press(0, 160); stop(); now += ms; noise((size_t)ms * 2100);
		press(0, 160); stop(); CHECK_STR(got, "100");
	}
	CHECK(KEYLOG_PRESS_BYTES > 106000 && KEYLOG_PRESS_BYTES < 65 * 2100);	/* the widest gap inside a press; the shortest pause */
}

/* No packets for a while: the chip gives up after about 240 ms, writes Stop, and
 * starts again with the next packet. */
static void hole(int digit, int ms)
{
	flow(240); stop(); flow(ms - 240); line(digit, 0);
}

T(hole_in_a_long_press)
{
	for (int ms = 260; ms < 1000; ms += 60) {
		live(); press(1, 700); hole(1, ms); flow(20); press(1, 300); hole(1, ms);
		for (int i = 0; i < 20; i++) { flow(20); line(1, 256); }
		stop(); flow(150); press(0, 160); stop(); flow(150); press(0, 160); stop();
		CHECK_STR(got, "100"); CHECK(k.resumed >= 2);
	}
	/* shorter: the chip doesn't stop, and a few lost records don't matter */
	live(); press(1, 700); seq += 3; flow(230); for (int i = 0; i < 20; i++) { line(1, 256); flow(20); } CHECK_STR(got, "1");
	/* over a second: too long to be one press */
	live(); press(1, 700); hole(1, 1100); CHECK_STR(got, "11");
}

/* the end of a tap was lost, so its Stop came late too: still two presses */
T(two_taps_without_an_end)
{
	for (int ms = 260; ms < 1000; ms += 60) {
		live(); press(1, 160); stop(); flow(200);
		press(0, 160); hole(0, ms); flow(20); line(0, 256); CHECK_STR(got, "100"); CHECK(k.resumed == 0);
	}
}

/* why the first presses counted: for the report, without the keys */
T(reasons)
{
	live(); press(1, 700); stop(); flow(300); press(0, 160); stop(); flow(100); press(0, 160); stop();
	CHECK(k.why[0].kind == KEYLOG_OTHER_KEY); CHECK(k.why[1].kind == KEYLOG_OTHER_KEY);
	CHECK(k.why[2].kind == KEYLOG_RELEASED); CHECK(k.why[2].pause == 100); CHECK(k.why[2].held == 160);
	live(); press(5, 160); hole(5, 400); hole(5, 700);
	CHECK(k.why[1].kind == KEYLOG_LATE_STOP); CHECK(k.why[1].pause == 400);
	live(); press(5, 160); flow(100); line(5, 0); CHECK(k.why[1].kind == KEYLOG_NO_STOP);
	live(); press(5, 160); flow(700); line(5, 256); CHECK(k.why[1].kind == KEYLOG_PAUSE);
}

T(gap_limits)
{
	live(); press(0, 80); seq += KEYLOG_LOST_MANY; now += KEYLOG_GAP_LOST_MS - 1; line(0, 256); CHECK_STR(got, "0");
	live(); press(0, 80); seq += KEYLOG_LOST_MANY; now += KEYLOG_GAP_LOST_MS; line(0, 256); CHECK_STR(got, "00");
	live(); press(0, 80); now += KEYLOG_GAP_MS - 1; line(0, 256); CHECK_STR(got, "0");
	live(); press(0, 80); now += KEYLOG_GAP_MS; line(0, 256); CHECK_STR(got, "00");
	CHECK(KEYLOG_GAP_LOST_MS == 200 && KEYLOG_GAP_MS == 600);	/* chosen from the 10:11 call, see the design */
}

T(hold_with_losses)     { live(); press(5, 400); seq += 9; now += 150; for (int i = 0; i < 10; i++) { now += 20; line(5, 256); } CHECK_STR(got, "5"); }

T(cut_digit)
{
	uint8_t b[600];
	live();
	size_t n = text_record(b, seq++, "[IMS]ve: [DTMF] Decode digit=10, coderType=8 status:0 playDtmf:1"), at = 0;
	while (memcmp(b + at, "digit=1", 7)) at++;
	put16(b + 4, (unsigned)(at + 7 - 4)); (void)n;
	feed(b, at + 7);			/* a record that ends after "digit=1" */
	noise(5000); CHECK_STR(got, "");	/* better no key than '1' for '*' */
}

T(status_0_twice)       { live(); line(3, 0); now += 20; line(3, 0); now += 20; line(3, 256); CHECK_STR(got, "3"); }

T(old_keys_ignored)
{
	/* what a reader sees on opening: old records, a jump, more old records,
	 * another jump, then the present */
	fresh();
	slow_press(9); noise(250000); seq += 1820194;
	slow_press(8); noise(140000); seq += 3852;
	noise(KEYLOG_OLD_BYTES - 400000);
	CHECK_STR(got, ""); CHECK(k.old_lines == 12);
	now += 400;
	noise(20000);
	press(1, 100); CHECK_STR(got, "1");
	CHECK(k.lost == 0);		/* old jumps are no losses */
}

T(slow_log_goes_live)
{
	fresh(); slow_press(9);
	now += 2100; slow_press(8); CHECK_STR(got, "");
	/* the block that crosses the time limit can still be an old one */
	now = 50000 + KEYLOG_OLD_MS + 100; line(7, 0); line(7, 256); CHECK_STR(got, "");
	now += 100; press(1, 100); CHECK_STR(got, "1");
}

T(lost_records_counted)
{
	live(); noise(600000); CHECK(k.lost == 0); CHECK(k.junk == 0); CHECK(k.records > 900);
	seq += 5; noise(5000); CHECK(k.lost == 5);
	seq = 10; noise(5000); CHECK(k.lost == 5);	/* chip restarted its counter */
	/* kind 9d has its own counter */
	uint8_t pay[100] = { 0 }, b[200];
	feed(b, record(b, 0x9d, 77, pay, sizeof pay)); feed(b, record(b, 0x9d, 99, pay, sizeof pay));
	noise(5000); CHECK(k.lost == 5);
}

T(cut_anywhere)
{
	for (size_t s = 1; s < 200; s++) {
		live(); split = s;
		press(1, 60); noise(3000); now += 300; press(0, 60); now += 300; press(0, 60);
		CHECK_STR(got, "100"); CHECK(k.lost == 0); CHECK(k.junk == 0);
	}
}

T(broken_records)
{
	uint8_t b[600];
	live();
	size_t n = text_record(b, seq++, "[IMS]ve: something else");
	feed(b, n / 2);				/* cut off, the next record follows at once */
	for (int i = 0; i < 40; i++) noise(5000);
	CHECK(k.junk > 0);
	press(6, 100); CHECK_STR(got, "6");
	memset(b, 0x7e, sizeof b); feed(b, 37);	/* start marks without an end */
	noise(5000); now += 300;
	press(7, 100); CHECK_STR(got, "67");
	b[0] = b[1] = b[2] = b[3] = 0x7e; b[4] = b[5] = 0xff; b[6] = 1; b[7] = 0x9c; b[8] = b[9] = 0x5a;
	feed(b, 16);				/* a length nobody believes */
	noise(5000); now += 300;
	press(8, 100); CHECK_STR(got, "678");
}

/* if a firmware change breaks the record format, keys must still be found */
T(no_records_at_all)
{
	static uint8_t z[4096];
	char t[128];
	for (size_t s = 0; s < 300; s += 7) {
		fresh();
		for (int i = 0; i < 200; i++) feed(z, sizeof z);
		now += 500; split = s;
		for (int i = 0; i < 9; i++) {
			int n = snprintf(t, sizeof t, "xx[DTMF] Decode digit=11, coderType=8 status:%d playDtmf:1", i ? 256 : 0);
			feed((uint8_t *)t, (size_t)n + 1); feed(z, 333); now += 20;
		}
		CHECK_STR(got, "#"); CHECK(k.lines == 9);
	}
}

T(odd_lines)
{
	live();
	say("[IMS]ve: [DTMF] Decode digit=, coderType=8 status:0"); say("[IMS]ve: [DTMF] Decode digit=x");
	say("[IMS]ve: [DTMF] Decode digit=123456789012345678901234567890");
	say("[IMS]ve: [DTMF]Start Play: dtmf_key:1,duration:1000,isStarted:0");
	say("[IMS]ve: [DTMF]Stop Play: isStarted=1");
	CHECK_STR(got, "");
	say("[IMS]ve: [DTMF] Decode digit=2"); CHECK_STR(got, "2");	/* no status: still a key */
}

T(random_bytes)
{
	uint8_t b[997];
	fresh(); srand(7);
	for (int i = 0; i < 4000; i++) {
		for (size_t j = 0; j < sizeof b; j++) b[j] = (rand() & 7) ? (uint8_t)rand() : 0x7e;
		feed(b, (size_t)rand() % sizeof b);
	}
	CHECK_STR(got, "");
}

/* the real call of 2026-12-23, with the losses of that recording */
T(real_call)
{
	FILE *f = fopen("tests/fixtures/volte_keys_call.txt", "r");
	char l[160];
	long ms, d, s;
	int n = 0;
	int64_t last = 0;
	CHECK(f != NULL);
	if (!f) return;
	live();
	int64_t base = now;
	while (fgets(l, sizeof l, f)) {
		if (l[0] == '#' || sscanf(l, "%ld %ld %ld", &ms, &d, &s) != 3) continue;
		noise((size_t)(ms - last > 500 ? 500 : ms - last) * 2000);	/* 2 MB/s in that recording */
		last = ms;
		now = base + ms; seq += 2; n++;
		if (d < 0) stop(); else line((int)d, (int)s);
	}
	fclose(f);
	CHECK(n > 70);
	CHECK_STR(got, "100123456789*0#");
}

/* one of the six recorded calls; holes > 0: that many ms of the long press are cut out */
static int recorded(int call, int from, int holes)
{
	FILE *f = fopen("tests/fixtures/volte_long_holds.txt", "r");
	char l[160];
	long ms, kb, lost, d, s, m0 = 0, k0 = 0, l0 = 0;
	int c = 0, n = 0, cut = 0;
	if (!f) return 0;
	live();
	int64_t base = now;
	uint32_t s0 = seq;
	while (fgets(l, sizeof l, f)) {
		if (!strncmp(l, "call", 4)) { c++; continue; }
		if (c != call || sscanf(l, "%ld %ld %ld %ld %ld", &ms, &kb, &lost, &d, &s) != 5) continue;
		if (!n++) { m0 = ms; k0 = kb; l0 = lost; }
		if (holes && ms - m0 >= from && ms - m0 < from + holes) {	/* these packets never came */
			if (!cut && ms - m0 >= from + 240) { cut = 1; noise((size_t)(kb - k0) * 1000); k0 = kb; now = base + ms - m0; stop(); }
			continue;
		}
		noise((size_t)(kb - k0) * 1000 + 700);
		k0 = kb;
		now = base + ms - m0;
		seq += (uint32_t)(lost - l0);
		l0 = lost;
		if (d < 0) stop(); else line((int)d, cut == 1 ? 0 : (int)s);
		if (cut) cut = 2;
	}
	fclose(f);
	(void)s0;
	return n;
}

T(recorded_long_presses)
{
	for (int c = 1; c <= 6; c++) {
		CHECK(recorded(c, 0, 0) > 100);
		CHECK_STR(got, "100"); CHECK(k.resumed == 0);
		CHECK(recorded(c, 900, 500) > 100);	/* the same with half a second of packets missing */
		CHECK_STR(got, "100"); CHECK(k.resumed == 1);
	}
}

T(merge_beep_and_log)
{
	struct keymerge m = { 0 };
	CHECK(keymerge_ok(&m, '1', KEY_BEEP, 5000));
	CHECK(!keymerge_ok(&m, '1', KEY_LOG, 5080));	/* the same press */
	CHECK(keymerge_ok(&m, '1', KEY_BEEP, 5300));	/* pressed again */
	CHECK(!keymerge_ok(&m, '1', KEY_LOG, 5380));
	CHECK(keymerge_ok(&m, '2', KEY_LOG, 5500));
	CHECK(!keymerge_ok(&m, '2', KEY_BEEP, 5560));
	CHECK(keymerge_ok(&m, '2', KEY_BEEP, 6600));	/* over a second later: a new key */
	CHECK(keymerge_ok(&m, '3', KEY_LOG, 6700));
	CHECK(keymerge_ok(&m, '3', KEY_LOG, 6900));	/* one source alone is never a copy */
}

int main(void)
{
	RUN(one_key_many_lines); RUN(all_keys); RUN(other_events_ignored); RUN(hold_3_s); RUN(fast_double_press);
	RUN(single_line_key); RUN(double_press_start_lost); RUN(double_press_start_lost_after_stop);
	RUN(long_hold_restarts); RUN(stalled_reader); RUN(quick_double_press); RUN(hole_in_a_long_press); RUN(two_taps_without_an_end); RUN(reasons); RUN(gap_limits); RUN(hold_with_losses); RUN(cut_digit); RUN(status_0_twice); RUN(old_keys_ignored);
	RUN(slow_log_goes_live); RUN(lost_records_counted); RUN(cut_anywhere); RUN(broken_records);
	RUN(no_records_at_all); RUN(odd_lines); RUN(random_bytes); RUN(real_call); RUN(recorded_long_presses); RUN(merge_beep_and_log);
	return t_exit();
}
