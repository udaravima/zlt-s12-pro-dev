#include "at.h"
#include <string.h>

#define AT_MAXLINE 256
#define AT_MAXF 16

static int to_int(const char *s, int *v)
{
	long n = 0;
	int i = 0;
	if (!*s) return 0;
	for (; s[i]; i++) {
		if (s[i] < '0' || s[i] > '9' || i >= 9) return 0;
		n = n * 10 + (s[i] - '0');
	}
	*v = (int)n;
	return 1;
}

/* Copy s into dst (size 24) only if it is ^\+?[0-9]{1,20}$, else "". */
static void set_num(char *dst, const char *s)
{
	const char *p = s;
	size_t digits = 0;
	dst[0] = 0;
	if (*p == '+') p++;
	for (; *p; p++, digits++)
		if (*p < '0' || *p > '9') return;
	if (digits < 1 || digits > 20) return;
	memcpy(dst, s, strlen(s) + 1);   /* strlen(s) <= 21 */
}

static void set_cause(char *dst, const char *s)
{
	size_t n = strlen(s);
	dst[0] = 0;
	if (n < 1 || n > 7) return;
	for (size_t i = 0; i < n; i++)
		if (s[i] < '0' || s[i] > '9') return;
	memcpy(dst, s, n + 1);
}

/* Split in place on commas, keeping empty fields. Returns field count. */
static int split(char *s, char **f, int max)
{
	int n = 0;
	f[n++] = s;
	for (; *s; s++)
		if (*s == ',' && n < max) { *s = 0; f[n++] = s + 1; }
	return n;
}

/* Remove one pair of surrounding double quotes, in place. */
static char *unquote(char *s)
{
	size_t n = strlen(s);
	if (n >= 2 && s[0] == '"' && s[n - 1] == '"') { s[n - 1] = 0; return s + 1; }
	return s;
}

static int starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

enum at_kind at_parse(const char *line, struct at_line *out)
{
	char buf[AT_MAXLINE], *f[AT_MAXF], *p;
	size_t n;
	int nf;

	memset(out, 0, sizeof *out);
	out->kind = AT_NONE;
	n = strlen(line);
	if (n >= sizeof buf) return AT_NONE;
	memcpy(buf, line, n + 1);
	while (n && (buf[n - 1] == '\r' || buf[n - 1] == '\n' || buf[n - 1] == ' ')) buf[--n] = 0;

	if (!strcmp(buf, "NO CARRIER")) return out->kind = AT_NOCARRIER;
	if (!strcmp(buf, "BUSY"))       return out->kind = AT_BUSY;
	if (!strcmp(buf, "NO ANSWER"))  return out->kind = AT_NOANSWER;

	if (starts(buf, "^DSCI:")) {
		p = buf + 6;
		while (*p == ' ') p++;
		nf = split(p, f, AT_MAXF);
		if (nf < 7 || !to_int(f[0], &out->id) || !to_int(f[1], &out->dir) || !to_int(f[2], &out->state))
			return AT_NONE;
		set_num(out->num, unquote(f[5]));
		if (nf > 8) set_cause(out->cause, f[8]);
		return out->kind = AT_DSCI;
	}
	if (starts(buf, "+CLIP:")) {
		p = buf + 6;
		while (*p == ' ') p++;
		split(p, f, AT_MAXF);
		/* the number must be quoted; an unquoted value is not accepted */
		if (f[0][0] == '"') set_num(out->num, unquote(f[0]));
		return out->kind = AT_CLIP;
	}
	if (starts(buf, "^CONN:")) {
		p = buf + 6;
		while (*p == ' ') p++;
		split(p, f, AT_MAXF);
		if (!to_int(f[0], &out->id)) return AT_NONE;
		return out->kind = AT_CONN;
	}
	if (starts(buf, "+CSSI:")) {
		p = buf + 6;
		while (*p == ' ') p++;
		split(p, f, AT_MAXF);
		if (!to_int(f[0], &out->cssi)) return AT_NONE;
		return out->kind = AT_CSSI;
	}
	if (starts(buf, "+CLCC:")) {
		p = buf + 6;
		while (*p == ' ') p++;
		nf = split(p, f, AT_MAXF);
		if (nf < 6 || !to_int(f[0], &out->id) || !to_int(f[1], &out->dir) || !to_int(f[2], &out->state))
			return AT_NONE;
		if (f[5][0] == '"') set_num(out->num, unquote(f[5]));
		return out->kind = AT_CLCC;
	}
	return AT_NONE;
}
