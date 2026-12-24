/* The sound: clips joined to frames, and whole frames through a socket that
 * takes only a part of them. send() is replaced: `room` says how much fits. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "asock.h"
#include "hclog.h"
#include "player.h"
#include "t.h"

#define SOCK 77			/* never opened */

static char dir[] = "/tmp/test_player.XXXXXX";
static uint8_t got[65536];	/* what the socket took */
static size_t ngot, room;
static int send_errno;

ssize_t send(int fd, const void *buf, size_t n, int flags)
{
	CHECK(fd == SOCK && (flags & MSG_NOSIGNAL));
	if (n > room)
		n = room;
	if (!n || ngot + n > sizeof got) {
		errno = send_errno;
		return -1;
	}
	memcpy(got + ngot, buf, n);
	ngot += n;
	room -= n;
	return (ssize_t)n;
}

static void clip(const char *name, int value, size_t bytes)
{
	char path[128];
	FILE *f;

	snprintf(path, sizeof path, "%s/%s.sln", dir, name);
	f = fopen(path, "w");
	CHECK(f != NULL);
	for (size_t i = 0; f && i < bytes; i++)
		fputc(i & 1 ? value >> 8 : value & 0xff, f);
	if (f)
		fclose(f);
}

static struct player fresh(void)
{
	struct player p;

	ngot = 0;
	room = sizeof got;
	send_errno = EAGAIN;
	player_open(&p);
	return p;
}

static void say2(struct player *p, const char *a, const char *b)
{
	struct say s = { .n = 0 };

	say_add(&s, a);
	if (b)
		say_add(&s, b);
	player_say(p, &s);
}

static void frames(struct player *p, int n)
{
	while (n--)
		player_frame(p, dir, SOCK);
}

/* sample i of the sound that was taken; -1 if the stream isn't made of whole
 * audio frames up to there */
static int sample(size_t i)
{
	size_t at = i / 160 * 323;
	const uint8_t *f = got + at;

	if (at + 323 > ngot || f[0] != AS_AUDIO || (f[1] << 8 | f[2]) != PLAYER_BYTES)
		return -1;
	return f[3 + i % 160 * 2] | f[4 + i % 160 * 2] << 8;
}

/* how many samples of this value come from i on */
static int run(size_t i, int value)
{
	int n = 0;

	while (sample(i++) == value)
		n++;
	return n;
}

T(silence_when_nothing_is_said)
{
	struct player p = fresh();

	CHECK(!player_busy(&p));
	frames(&p, 3);
	CHECK(ngot == 3 * 323 && run(0, 0) == 3 * 160);
	player_close(&p);
}

/* no gap between two clips, silence after the last */
T(clips_follow_each_other)
{
	struct player p = fresh();

	clip("a", 0x0101, 500);
	clip("b", 0x7203, 700);
	say2(&p, "a", "b");
	CHECK(player_busy(&p));
	frames(&p, 3);
	CHECK(player_busy(&p));
	frames(&p, 2);
	CHECK(!player_busy(&p));
	CHECK(run(0, 0x0101) == 250);
	CHECK(run(250, 0x7203) == 350);
	CHECK(run(600, 0) == 200);
	player_close(&p);
}

/* one byte too many would turn every later sample into noise */
T(odd_clip_keeps_the_samples_whole)
{
	struct player p = fresh();

	clip("a", 0x0101, 501);
	clip("b", 0x7203, 640);
	say2(&p, "a", "b");
	frames(&p, 5);
	CHECK(run(0, 0x0101) == 250);
	CHECK(run(250, 0x7203) == 320);
	CHECK(run(570, 0) == 230);
	player_close(&p);
}

T(new_speech_and_stop)
{
	struct player p = fresh();

	clip("a", 0x0101, 6400);
	clip("b", 0x7203, 6400);
	say2(&p, "a", "a");
	frames(&p, 2);
	say2(&p, "b", NULL);
	frames(&p, 2);
	CHECK(run(0, 0x0101) == 320 && run(320, 0x7203) == 320);
	player_stop(&p);
	CHECK(!player_busy(&p));
	frames(&p, 2);
	CHECK(run(640, 0) == 320);
	player_close(&p);
}

T(bad_clips_are_skipped_and_told_once)
{
	struct player p = fresh();
	char path[128], text[1024] = "";
	int saved = dup(2), log = open("/dev/shm", O_TMPFILE | O_RDWR, 0600);
	ssize_t n;

	CHECK(log >= 0);
	clip("a", 0x0101, 320);
	clip("empty", 1, 0);
	snprintf(path, sizeof path, "%s/folder.sln", dir);
	mkdir(path, 0700);
	snprintf(path, sizeof path, "%s/pipe.sln", dir);
	mkfifo(path, 0600);
	fflush(stderr);
	dup2(log, 2);
	for (int i = 0; i < 2; i++) {
		static const char *const bad[] = { "missing", "empty", "folder", "pipe" };
		struct say s = { .n = 0 };

		for (int j = 0; j < 4; j++)
			say_add(&s, bad[j]);
		say_add(&s, "a");
		player_say(&p, &s);
		frames(&p, 2);
		CHECK(!player_busy(&p));
	}
	fflush(stderr);
	dup2(saved, 2);
	n = pread(log, text, sizeof text - 1, 0);
	text[n > 0 ? n : 0] = '\0';
	CHECK(run(0, 0x0101) == 160 && run(320, 0x0101) == 160);
	CHECK_STR(text, "housecall: voice clip missing can't be used; it is left out\n"
			"housecall: voice clip empty can't be used; it is left out\n"
			"housecall: voice clip folder can't be used; it is left out\n"
			"housecall: voice clip pipe can't be used; it is left out\n");
	close(saved);
	close(log);
	player_close(&p);
}

/* The rest of a frame goes out before the next one, however small the pieces;
 * frames that find it still waiting are lost, and the speech goes on. */
T(a_cut_frame_is_finished_first)
{
	struct player p = fresh();

	clip("a", 0x0101, 320);
	clip("b", 0x7203, 300);
	say2(&p, "a", "b");
	room = 100;
	frames(&p, 1);
	CHECK(ngot == 100);
	room = 1;
	frames(&p, 1);			/* b finds the place taken */
	CHECK(ngot == 101 && !player_busy(&p));
	room = 323 - 101 + 2;		/* the rest, and two bytes of the next head */
	frames(&p, 1);
	CHECK(ngot == 325);
	room = sizeof got;
	frames(&p, 2);
	CHECK(ngot == 4 * 323);
	CHECK(run(0, 0x0101) == 160 && run(160, 0) == 3 * 160);
	player_close(&p);
}

T(hangup_after_the_cut_frame)
{
	struct player p = fresh();

	room = 200;
	frames(&p, 1);
	room = 0;
	player_hangup(&p, SOCK);
	CHECK(ngot == 200);
	room = 123 + 1;
	player_hangup(&p, SOCK);
	room = 1;
	player_hangup(&p, SOCK);
	room = sizeof got;
	player_hangup(&p, SOCK);
	player_hangup(&p, SOCK);	/* only one */
	CHECK(ngot == 323 + 3);
	CHECK(run(0, 0) == 160 && !got[323] && !got[324] && !got[325]);
	player_close(&p);
}

/* the caller is gone: whoever reads the socket finds out */
T(a_broken_socket_is_no_concern)
{
	struct player p = fresh();

	clip("a", 0x0101, 640);
	say2(&p, "a", NULL);
	room = 0;
	send_errno = EPIPE;
	frames(&p, 4);
	CHECK(!player_busy(&p) && !ngot);
	player_close(&p);
}

int main(void)
{
	static const char *const names[] = { "a", "b", "empty", "folder", "pipe" };
	char path[128];

	setenv("HOUSECALL_STDERR", "1", 1);
	hc_log_open();
	if (!mkdtemp(dir))
		return 1;
	RUN(silence_when_nothing_is_said);
	RUN(clips_follow_each_other);
	RUN(odd_clip_keeps_the_samples_whole);
	RUN(new_speech_and_stop);
	RUN(bad_clips_are_skipped_and_told_once);
	RUN(a_cut_frame_is_finished_first);
	RUN(hangup_after_the_cut_frame);
	RUN(a_broken_socket_is_no_concern);
	for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
		snprintf(path, sizeof path, "%s/%s.sln", dir, names[i]);
		remove(path);
	}
	rmdir(dir);
	return t_exit();
}
