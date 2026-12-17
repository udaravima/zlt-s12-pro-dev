#include "edge.h"
#include "rules.h"
#include <stdio.h>
#include <string.h>

static int in_set(char c, const char *set) { return c && strchr(set, c) != NULL; }

/* True if s is 1..max chars, each in the allowed classes. */
static int chars_ok(const char *s, size_t max, int digits, int lower, int upper, const char *extra)
{
	size_t n = strlen(s);
	if (n < 1 || n > max) return 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		int ok = (digits && c >= '0' && c <= '9') || (lower && c >= 'a' && c <= 'z') ||
			 (upper && c >= 'A' && c <= 'Z') || in_set(c, extra);
		if (!ok) return 0;
	}
	return 1;
}

static int is_dash(const char *s) { return s[0] == '-' && s[1] == '\0'; }
static int num_ok(const char *s)   { return is_dash(s) || chars_ok(s, 20, 1, 0, 0, "+"); }
static int ext_ok(const char *s)   { return is_dash(s) || ext_valid(s); }
static int cause_ok(const char *s) { return is_dash(s) || chars_ok(s, 3, 1, 0, 0, ""); }
static int errt_ok(const char *s)  { return chars_ok(s, 16, 0, 1, 0, ""); }
static int ver_ok(const char *s)   { return chars_ok(s, 4, 1, 0, 0, ""); }
static int dtmf_ok(const char *s)  { return s[0] && !s[1] && in_set(s[0], "0123456789*#"); }
static int state_ok(const char *s) { return !strcmp(s, "idle") || !strcmp(s, "busy"); }
static int wan_ok(const char *s)   { return !strcmp(s, "fibre") || !strcmp(s, "lte") || !strcmp(s, "none"); }
static int hang_ok(const char *s)  { return !strcmp(s, "failed"); }
static int why_ok(const char *s)
{
	return !strcmp(s, "busy") || !strcmp(s, "outage") || !strcmp(s, "rule") || !strcmp(s, "paused");
}

/* ANSWER takes an extension; the DIAL target is an extension too. */
static const struct {
	const char *name; enum edge_kind kind; int argc; int minargc;
	int (*ok[3])(const char *);
} tbl[] = {
	{ "HELLO",      E_HELLO,      1, 1, { ver_ok } },
	{ "STATE",      E_STATE,      1, 1, { state_ok } },
	{ "WAN",        E_WAN,        1, 1, { wan_ok } },
	{ "RING",       E_RING,       1, 1, { num_ok } },
	{ "ALERTING",   E_ALERTING,   0, 0, { 0 } },
	{ "ACTIVE",     E_ACTIVE,     0, 0, { 0 } },
	{ "END",        E_END,        1, 1, { cause_ok } },
	{ "WAITING",    E_WAITING,    1, 1, { num_ok } },
	{ "ERR",        E_ERR,        1, 1, { errt_ok } },
	{ "ANSWER",     E_ANSWER,     1, 1, { ext_ok } },
	{ "DIAL",       E_DIAL,       2, 2, { num_ok, ext_ok } },
	{ "HANGUP",     E_HANGUP,     1, 0, { hang_ok } },
	{ "REJECTWAIT", E_REJECTWAIT, 0, 0, { 0 } },
	{ "DTMF",       E_DTMF,       1, 1, { dtmf_ok } },
	{ "REFUSED",    E_REFUSED,    3, 3, { num_ok, ext_ok, why_ok } },
	{ "INDTMF",     E_INDTMF,     1, 1, { dtmf_ok } },
};
#define NTBL (sizeof tbl / sizeof tbl[0])

enum edge_kind edge_parse(const char *line, struct edge_msg *m)
{
	char tmp[256], *tok[5];
	int nt = 0;
	memset(m, 0, sizeof *m);
	m->kind = E_UNKNOWN;
	if (!line || strlen(line) >= sizeof tmp) return E_UNKNOWN;
	strcpy(tmp, line);
	/* Split on single spaces; empty tokens (double or edge spaces) are invalid. */
	for (char *p = tmp;;) {
		if (nt >= 5) return E_UNKNOWN;
		tok[nt++] = p;
		char *sp = strchr(p, ' ');
		if (!sp) break;
		*sp = '\0';
		p = sp + 1;
	}
	for (int i = 0; i < nt; i++)
		if (!tok[i][0]) return E_UNKNOWN;
	for (size_t i = 0; i < NTBL; i++) {
		if (strcmp(tok[0], tbl[i].name)) continue;
		int argc = nt - 1;
		if (argc < tbl[i].minargc || argc > tbl[i].argc) return E_UNKNOWN;
		char *dst[3] = { m->a, m->b, m->c };
		size_t cap[3] = { sizeof m->a, sizeof m->b, sizeof m->c };
		for (int j = 0; j < argc; j++) {
			if (!tbl[i].ok[j](tok[j + 1]) || strlen(tok[j + 1]) >= cap[j]) {
				memset(m, 0, sizeof *m);
				return E_UNKNOWN;
			}
			strcpy(dst[j], tok[j + 1]);
		}
		m->kind = tbl[i].kind;
		return m->kind;
	}
	return E_UNKNOWN;
}

int edge_format(const struct edge_msg *m, char *buf, size_t n)
{
	for (size_t i = 0; i < NTBL; i++) {
		if (tbl[i].kind != m->kind) continue;
		const char *arg[3] = { m->a, m->b, m->c };
		int argc = tbl[i].argc;
		if (argc > 0 && !arg[0][0] && tbl[i].minargc == 0) argc = 0;  /* HANGUP with no reason */
		for (int j = 0; j < argc; j++)
			if (!tbl[i].ok[j](arg[j])) return -1;
		int len = snprintf(buf, n, "%s", tbl[i].name);
		for (int j = 0; j < argc && len >= 0 && (size_t)len < n; j++)
			len += snprintf(buf + len, n - len, " %s", arg[j]);
		if (len < 0 || (size_t)len + 2 > n) return -1;
		buf[len++] = '\n';
		buf[len] = '\0';
		return len;
	}
	return -1;
}

const char *wan_name(enum wan_state w)
{
	switch (w) {
	case WAN_FIBRE: return "fibre";
	case WAN_LTE:   return "lte";
	default:        return "none";
	}
}
