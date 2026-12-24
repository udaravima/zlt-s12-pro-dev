/* The caller's ID; see caller.h. */
#include <stdio.h>
#include <string.h>
#include "caller.h"

int caller_to_uuid(const struct caller *c, char out[37])
{
	size_t n = strnlen(c->num, sizeof c->num);
	char hex[32];

	if (c->kind != CALLER_SIM && c->kind != CALLER_INSIDE)
		return -1;
	if (n < 2 || n > 24 || strspn(c->num, "0123456789") != n)
		return -1;
	memset(hex, 'f', sizeof hex);
	hex[0] = (char)c->kind;
	memcpy(hex + sizeof hex - n, c->num, n);
	snprintf(out, 37, "%.8s-%.4s-%.4s-%.4s-%.12s", hex, hex + 8, hex + 12, hex + 16, hex + 20);
	return 0;
}

static int nibble(const uint8_t raw[16], int i)
{
	return i & 1 ? raw[i / 2] & 0x0f : raw[i / 2] >> 4;
}

int caller_from_uuid(const uint8_t raw[16], struct caller *c)
{
	int kind = nibble(raw, 0), i = 1;

	memset(c, 0, sizeof *c);
	if (kind != 0x0a && kind != 0x0b)
		return -1;
	while (i < 32 && nibble(raw, i) == 0x0f)
		i++;
	int n = 32 - i;
	if (n < 2 || n > 24)
		return -1;
	for (int j = 0; j < n; j++) {
		int v = nibble(raw, i + j);
		if (v > 9) {
			memset(c, 0, sizeof *c);
			return -1;
		}
		c->num[j] = (char)('0' + v);
	}
	c->kind = kind == 0x0a ? CALLER_SIM : CALLER_INSIDE;
	return 0;
}
