#include "mask.h"
#include <string.h>

void mask_digits(const char *in, char *out, size_t n)
{
	size_t o = 0;

	if (!n) return;
	while (*in && o + 1 < n) {
		size_t run = 0;
		while (in[run] >= '0' && in[run] <= '9') run++;
		if (!run) {
			out[o++] = *in++;
			continue;
		}
		for (size_t i = 0; i < run && o + 1 < n; i++)
			out[o++] = (run >= 7 && i < run - 3) ? '*' : in[i];
		in += run;
	}
	out[o] = 0;
}

void mask_keys(char *s)
{
	static const char *const before[] = { "DTMF ", "AT+VTS=", "dtmf=", "\"digit\":\"", "\"digit\": \"" };

	for (size_t i = 0; i < sizeof before / sizeof *before; i++) {
		for (char *p = s; (p = strstr(p, before[i])); ) {
			p += strlen(before[i]);
			size_t n = strcspn(p, " \"&;,");
			if (!n) continue;
			*p++ = '?';
			memmove(p, p + n - 1, strlen(p + n - 1) + 1);
		}
	}
}
