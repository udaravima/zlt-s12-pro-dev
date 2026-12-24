#include "t.h"
#include "caller.h"
#include "asock.h"
#include <string.h>

static struct caller mk(enum caller_kind kind, const char *num)
{
	struct caller c = { .kind = kind };
	memcpy(c.num, num, strnlen(num, sizeof c.num));
	return c;
}

/* 0 = made an ID and got the same caller back through asock's parser. */
static int round_trip(enum caller_kind kind, const char *num)
{
	struct caller in = mk(kind, num), out;
	char s[37];
	uint8_t raw[16];
	if (caller_to_uuid(&in, s) || strlen(s) != 36 || as_uuid_parse(s, raw)) return -1;
	if (caller_from_uuid(raw, &out)) return -1;
	return out.kind == kind && !strcmp(out.num, num) ? 0 : -1;
}

/* caller_from_uuid() on the 32 hex digits of s. */
static int from_text(const char *s)
{
	struct caller c;
	uint8_t raw[16];
	if (as_uuid_parse(s, raw)) return -99;
	return caller_from_uuid(raw, &c);
}

T(uuid_round_trip)
{
	CHECK(round_trip(CALLER_SIM, "0700000001") == 0);
	CHECK(round_trip(CALLER_INSIDE, "204") == 0);
	CHECK(round_trip(CALLER_SIM, "123456789012345678901234") == 0);   /* 24 */
	CHECK(round_trip(CALLER_INSIDE, "20") == 0);                      /* 2 */

	struct caller c = mk(CALLER_SIM, "0700000001");
	char s[37];
	CHECK(caller_to_uuid(&c, s) == 0);
	CHECK_STR(s, "afffffff-ffff-ffff-ffff-ff0700000001");
	c = mk(CALLER_INSIDE, "204");
	CHECK(caller_to_uuid(&c, s) == 0);
	CHECK_STR(s, "bfffffff-ffff-ffff-ffff-fffffffff204");
}

T(uuid_refused)
{
	const char *bad[] = { "", "1", "1234567890123456789012345", "07000a0001", "+94700000001", "070 000" };
	char s[37];
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		struct caller c = mk(CALLER_SIM, bad[i]);
		CHECK(caller_to_uuid(&c, s) == -1);
	}
	struct caller c = mk((enum caller_kind)'c', "204");
	CHECK(caller_to_uuid(&c, s) == -1);

	CHECK(from_text("afffffffffffffffffffffffffffff20") == 0);
	CHECK(from_text("affffffffffffffffffffffffffffff1") == -1);   /* 1 digit */
	CHECK(from_text("affffffffffffffffffffffffffffff" "f") == -1);   /* none */
	CHECK(from_text("affffff1234567890123456789012345") == -1);   /* 25 digits */
	CHECK(from_text("a1234567890123456789012345678901") == -1);   /* 31 digits */
	CHECK(from_text("afffffffffffffffffffffffffff2a4f") == -1);   /* a letter */
	CHECK(from_text("affffffffffffffffffffffffffff2a4") == -1);
	CHECK(from_text("cffffffffffffffffffffffffffff204") == -1);   /* unknown kind */
	CHECK(from_text("0ffffffffffffffffffffffffffff204") == -1);
	CHECK(from_text("fffffffffffffffffffffffffffff204") == -1);
	CHECK(from_text("affffffffffffffffffffffffff20f04") == -1);   /* f between digits */
	CHECK(from_text("afffffffffffffffffffffffffff204f") == -1);   /* f after them */

	struct caller out = mk(CALLER_SIM, "0700000001");
	uint8_t zero[16] = { 0 };
	CHECK(caller_from_uuid(zero, &out) == -1);
	CHECK_STR(out.num, "");   /* a refused ID leaves no number behind */
}

int main(void)
{
	RUN(uuid_round_trip);
	RUN(uuid_refused);
	return t_exit();
}
