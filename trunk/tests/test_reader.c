/* Reading frames a limited number of bytes at a time, from a real socket pair. */
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include "asock.h"
#include "reader.h"
#include "t.h"

#define PLENTY 100000

static int near = -1, far = -1;
static struct as_rx rx;

static void fresh(void)
{
	int s[2], big = 1 << 20;

	if (near >= 0)
		close(near);
	if (far >= 0)
		close(far);
	CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, s));
	near = s[0];
	far = s[1];
	setsockopt(far, SOL_SOCKET, SO_SNDBUF, &big, sizeof big);
	fcntl(near, F_SETFL, O_NONBLOCK);
	fcntl(far, F_SETFL, O_NONBLOCK);
	memset(&rx, 0, sizeof rx);
}

static void put(const void *data, size_t n)
{
	CHECK(write(far, data, n) == (ssize_t)n);
}

/* n times 0xff: the kind, the length 65535 and what follows, as one likes */
static void rubbish(size_t n)
{
	char *all = malloc(n);

	CHECK(all != NULL);
	if (!all)
		return;
	memset(all, 0xff, n);
	put(all, n);
	free(all);
}

static int left(void)
{
	int n = -1;

	CHECK(!ioctl(near, FIONREAD, &n));
	return n;
}

static bool is_key(char key)
{
	return rx.hdr[0] == AS_DTMF && rx.len == 1 && rx.buf[0] == key;
}

T(frames_that_fit)
{
	uint8_t sound[3 + 320] = { AS_AUDIO, 1, 64 }, big[3 + 4096] = { AS_AUDIO, 16, 0 };
	int room = PLENTY;

	fresh();
	sound[322] = 7;
	big[4098] = 8;
	put(sound, sizeof sound);
	put("\3\0\1" "5" "\0\0\0", 7);
	put(big, sizeof big);
	CHECK(read_frame(near, &rx, &room) == 1);
	CHECK(rx.hdr[0] == AS_AUDIO && rx.len == 320 && rx.buf[319] == 7);
	CHECK(room == PLENTY - 323);
	CHECK(read_frame(near, &rx, &room) == 1 && is_key('5'));
	CHECK(read_frame(near, &rx, &room) == 1 && rx.hdr[0] == AS_HANGUP && rx.len == 0);
	CHECK(room == PLENTY - 323 - 7);
	CHECK(read_frame(near, &rx, &room) == 1 && rx.len == 4096 && rx.buf[4095] == 8);
	CHECK(room == PLENTY - 323 - 7 - 4099);
	CHECK(read_frame(near, &rx, &room) == 0);
	close(far);
	far = -1;
	CHECK(read_frame(near, &rx, &room) == -1);
}

T(byte_by_byte)
{
	const char *key = "\3\0\1" "9";
	int room = PLENTY;

	fresh();
	for (int i = 0; i < 4; i++) {
		CHECK(read_frame(near, &rx, &room) == 0);
		put(key + i, 1);
	}
	CHECK(read_frame(near, &rx, &room) == 1 && is_key('9'));
	CHECK(room == PLENTY - 4);
}

/* What is too long takes its share of the room and no more, and the frame
 * after it is found. */
T(too_long)
{
	const size_t frame = 3 + 0xffff;
	int room, turns = 0, r;

	fresh();
	rubbish(2 * frame);
	put("\3\0\1" "4", 4);
	room = 10000;
	CHECK(read_frame(near, &rx, &room) == 0);
	CHECK(room == 0 && left() == (int)(2 * frame + 4 - 10000));
	CHECK(read_frame(near, &rx, &room) == 0);
	CHECK(left() == (int)(2 * frame + 4 - 10000));	/* nothing without room */
	do {
		room = 10000;
		r = read_frame(near, &rx, &room);
	} while (!r && ++turns < 100);
	CHECK(r == 1 && is_key('4') && turns == 12);
	CHECK(left() == 0);
}

/* 4096 bytes fit, 4097 don't. */
T(just_too_long)
{
	static uint8_t frame[3 + 4097] = { AS_DTMF, 16, 1 };
	int room = PLENTY;

	fresh();
	put(frame, sizeof frame);
	put("\3\0\1" "6", 4);
	CHECK(read_frame(near, &rx, &room) == 1 && is_key('6'));
	CHECK(room == PLENTY - 4100 - 4);
}

T(closed_in_what_is_too_long)
{
	int room = PLENTY;

	fresh();
	rubbish(1000);
	close(far);
	far = -1;
	CHECK(read_frame(near, &rx, &room) == -1);
	CHECK(room == PLENTY - 1000);
}

int main(void)
{
	RUN(frames_that_fit);
	RUN(byte_by_byte);
	RUN(too_long);
	RUN(just_too_long);
	RUN(closed_in_what_is_too_long);
	return t_exit();
}
