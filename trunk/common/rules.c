#include "rules.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define LINE_MAX_CHARS 255

bool ext_valid(const char *s)
{
	size_t n = s ? strlen(s) : 0;
	if (n < 1 || n > 32) return false;
	for (size_t i = 0; i < n; i++) {
		char ch = s[i];
		if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') ||
		      (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '-'))
			return false;
	}
	return true;
}

static bool fibre_valid(const char *s)
{
	size_t n = strlen(s);
	if (n < 1 || n > 32) return false;
	for (size_t i = 0; i < n; i++)
		if (!isalnum((unsigned char)s[i]) && s[i] != '_' && s[i] != '.' && s[i] != '-')
			return false;
	return true;
}

static bool emergency_valid(const char *s)
{
	size_t n = strlen(s);
	if (n < 2 || n > 6) return false;
	for (size_t i = 0; i < n; i++)
		if (s[i] < '0' || s[i] > '9') return false;
	return true;
}

static bool direct_num_valid(const char *s)
{
	size_t n = s ? strlen(s) : 0, digits = 0;
	if (n < 7 || n > 20) return false;
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '+' && i == 0) continue;
		if (s[i] < '0' || s[i] > '9') return false;
		digits++;
	}
	return digits >= 7;
}

/* Extract digits only; if >= 9 digits, compare the last 9 (normalizes +94/0/9-digit). */
static size_t norm_digits(const char *s, char *out, size_t cap)
{
	size_t n = 0;
	if (!s) return 0;
	for (; *s && n + 1 < cap; s++)
		if (*s >= '0' && *s <= '9') out[n++] = *s;
	out[n] = '\0';
	return n;
}

bool direct_allowed(const char *caller, const struct mt_conf *c)
{
	char cd[24], ad[24];
	size_t cn;
	if (!caller || !c || c->ndirect_allow <= 0) return false;
	cn = norm_digits(caller, cd, sizeof cd);
	if (cn < 7) return false;
	const char *cc = cn >= 9 ? cd + (cn - 9) : cd;
	for (int i = 0; i < c->ndirect_allow; i++) {
		size_t an = norm_digits(c->direct_allow[i], ad, sizeof ad);
		if (an < 7) continue;
		const char *ac = an >= 9 ? ad + (an - 9) : ad;
		if (!strcmp(cc, ac)) return true;
	}
	return false;
}

static void defaults(struct mt_conf *c)
{
	memset(c, 0, sizeof *c);
	c->enabled = true;
	strcpy(c->fibre, "slt_internet_wan");
	strcpy(c->emergency[0], "119");
	strcpy(c->emergency[1], "110");
	strcpy(c->emergency[2], "1990");
	strcpy(c->emergency[3], "112");
	c->nemergency = 4;
}

/* Next word of a UCI line: 'single', "double" or bare. A '#' outside quotes starts a comment.
 * Returns the position after the word, or NULL if there is none. */
static char *next_word(char *p, char **word)
{
	while (*p == ' ' || *p == '\t') p++;
	if (!*p || *p == '#') return NULL;
	if (*p == '\'' || *p == '"') {
		char q = *p++;
		*word = p;
		while (*p && *p != q) p++;
		if (*p) *p++ = '\0';
		return p;
	}
	*word = p;
	while (*p && *p != ' ' && *p != '\t' && *p != '#') p++;
	if (*p == '#') { *p = '\0'; return p; }
	if (*p) *p++ = '\0';
	return p;
}

static void apply(struct mt_conf *c, const char *kw, const char *key, const char *val, bool *list_seen)
{
	if (!strcmp(kw, "option")) {
		if (!strcmp(key, "enabled")) {
			c->enabled = !strcmp(val, "1") || !strcmp(val, "on") ||
				     !strcmp(val, "true") || !strcmp(val, "yes");
		} else if (!strcmp(key, "house_menu")) {
			c->house_menu = !strcmp(val, "1");
		} else if (!strcmp(key, "second")) {
			c->second[0] = '\0';
			c->second_rejected = false;
			if (!val[0]) return;
			if (ext_valid(val)) strcpy(c->second, val);
			else c->second_rejected = true;
		} else if (!strcmp(key, "fibre")) {
			if (fibre_valid(val)) strcpy(c->fibre, val);
		}
	} else if (!strcmp(kw, "list") && !strcmp(key, "emergency")) {
		if (!emergency_valid(val)) return;   /* invalid entries never replace the defaults */
		if (!*list_seen) { *list_seen = true; c->nemergency = 0; }   /* first valid entry replaces them */
		for (int i = 0; i < c->nemergency; i++)
			if (!strcmp(c->emergency[i], val)) return;   /* a repeat takes no slot */
		if (c->nemergency >= MT_MAX_EMERGENCY) return;
		strcpy(c->emergency[c->nemergency++], val);
	} else if (!strcmp(kw, "list") && !strcmp(key, "direct_allow")) {
		if (!direct_num_valid(val) || c->ndirect_allow >= MT_MAX_DIRECT_ALLOW) return;
		for (int i = 0; i < c->ndirect_allow; i++)
			if (!strcmp(c->direct_allow[i], val)) return;
		strcpy(c->direct_allow[c->ndirect_allow++], val);
	}
}

int conf_load(const char *path, struct mt_conf *c)
{
	defaults(c);
	FILE *f = fopen(path, "r");
	if (!f) return errno == ENOENT ? 1 : -1;

	char line[LINE_MAX_CHARS + 1];
	size_t n = 0;
	bool overlong = false, in_main = false, list_seen = false, read_err = false;
	for (;;) {
		int ch = getc(f);
		if (ch == EOF) {
			if (ferror(f)) read_err = true;
			if (n == 0 && !overlong) break;   /* no pending partial line */
		}
		if (ch != EOF && ch != '\n') {
			if (n < LINE_MAX_CHARS) line[n++] = (char)ch;
			else overlong = true;
			continue;
		}
		line[n] = '\0';
		if (!overlong) {
			char *w[3] = { "", "", "" }, *p = line;
			int nw = 0;
			while (nw < 3 && (p = next_word(p, &w[nw])) != NULL) nw++;
			if (nw >= 1 && !strcmp(w[0], "config"))
				in_main = nw == 3 && !strcmp(w[1], "trunk") && !strcmp(w[2], "main");
			else if (nw == 3 && in_main)
				apply(c, w[0], w[1], w[2], &list_seen);
		}
		n = 0;
		overlong = false;
		if (ch == EOF) break;
	}
	fclose(f);
	if (read_err) { defaults(c); return -1; }
	return 0;
}

enum dial_class dial_classify(const char *digits, const struct mt_conf *c)
{
	if (!digits || !digits[0]) return DIAL_RULE;
	for (int i = 0; i < c->nemergency; i++)
		if (!strcmp(digits, c->emergency[i])) return DIAL_EMERGENCY;
	if (strlen(digits) != 10 || digits[0] != '0' || digits[1] < '1' || digits[1] > '9')
		return DIAL_RULE;
	for (int i = 2; i < 10; i++)
		if (digits[i] < '0' || digits[i] > '9') return DIAL_RULE;
	return DIAL_NORMAL;
}

enum refusal dial_decide(const char *digits, const struct mt_conf *c, bool line_busy, enum wan_state wan)
{
	enum dial_class k = dial_classify(digits, c);
	if (k == DIAL_RULE) return REF_RULE;
	if (!c->enabled && k != DIAL_EMERGENCY) return REF_PAUSED;
	if (line_busy) return REF_BUSY;
	if (wan == WAN_LTE && k != DIAL_EMERGENCY) return REF_OUTAGE;
	return REF_NONE;
}

const char *refusal_name(enum refusal r)
{
	switch (r) {
	case REF_BUSY:   return "busy";
	case REF_OUTAGE: return "outage";
	case REF_RULE:   return "rule";
	case REF_PAUSED: return "paused";
	default:         return "";
	}
}
