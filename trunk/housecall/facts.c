/* Reading the state files; see facts.h. The files and who writes them:
 * <key>.cur "<state> <clock time>", <key>.up "<state> <running time> <boot id>"
 * and tick.up "<running time> <boot id> <key>..." (house-notify), last-result
 * (modem-restart) and last-restart (housecall), both "key=value" lines. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "facts.h"

#define LINE_BYTES	128		/* a state file or a /proc file */
#define RESULT_BYTES	2048		/* the two restart files */
#define TICK_MAX_S	300
#define SAID_FOR_S	86400

/* This start of the router. known is false if either can't be read. */
struct now { bool known; int64_t up; char boot[64]; };
/* no_details: it ended, and nobody knows more. what is LR_NONE then. */
struct restart { enum last_restart what; int64_t ago; bool lte, sms, gone, no_details; };
/* The last tick; keys is NULL, and boot unset, if the line isn't as it should be. */
struct tick { int64_t up; const char *boot, *keys; };

/* The whole file as a string: a regular file, shorter than cap, no NUL byte
 * and a last line that has its end. Anything else gives "". */
static void read_file(const char *path, char *buf, size_t cap)
{
	struct stat st;
	size_t len = 0;
	ssize_t n = -1;
	/* O_NONBLOCK: a pipe in place of the file must not hang the call */
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

	if (fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode)) {
		while (len < cap) {
			n = read(fd, buf + len, cap - len);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				break;
			len += (size_t)n;
		}
	}
	if (fd >= 0)
		close(fd);
	if (n < 0 || !len || len == cap || memchr(buf, '\0', len) || buf[len - 1] != '\n')
		len = 0;
	buf[len] = '\0';
}

/* The text as one line of exactly n words with one space between them. Cuts
 * the text up. */
static bool split(char *text, char *word[], int n)
{
	char *end = strchr(text, '\n');
	int i;

	if (!end || end[1])
		return false;
	*end = '\0';
	for (i = 0; i < n; i++) {
		word[i] = text;
		text = strchr(text, ' ');
		if (!*word[i] || *word[i] == ' ' || !text != (i == n - 1))
			return false;
		if (text)
			*text++ = '\0';
	}
	return true;
}

/* Digits only, to the end of the string. */
static bool number(const char *s, int64_t *out)
{
	char *end;
	long long v;

	if (*s < '0' || *s > '9')
		return false;
	errno = 0;
	v = strtoll(s, &end, 10);
	if (errno || *end)
		return false;
	*out = v;
	return true;
}

static struct now read_now(const struct facts_paths *p)
{
	struct now now = { .known = false };
	char text[LINE_BYTES + 1], *word[1], *dot;

	/* "12345.67 23456.78": whole seconds of the first */
	read_file(p->uptime, text, LINE_BYTES);
	dot = strpbrk(text, ". ");
	if (!dot)
		return now;
	*dot = '\0';
	if (!number(text, &now.up))
		return now;
	read_file(p->boot_id, text, LINE_BYTES);
	if (!split(text, word, 1) || strlen(word[0]) >= sizeof(now.boot))
		return now;
	strcpy(now.boot, word[0]);
	now.known = true;
	return now;
}

static void state_file(const struct facts_paths *p, const char *name, char *text)
{
	char path[512];
	int n = snprintf(path, sizeof(path), "%s/%s", p->state_dir, name);

	text[0] = '\0';
	if (n > 0 && (size_t)n < sizeof(path))
		read_file(path, text, LINE_BYTES);
}

/* "<running time> <boot id> <key>...", one space between. Cuts the text up. */
static struct tick read_tick(char *text)
{
	struct tick t = { .keys = NULL };
	char *end = strchr(text, '\n'), *boot, *keys;

	if (!end || end[1] || end == text || end[-1] == ' ')
		return t;
	*end = '\0';
	if (strstr(text, "  ") || !(boot = strchr(text, ' ')))
		return t;
	*boot++ = '\0';
	keys = strchr(boot, ' ');
	if (!keys || !number(text, &t.up))
		return t;
	*keys++ = '\0';
	t.boot = boot;
	t.keys = keys;
	return t;
}

/* Whether the last tick judged this key. If not, its .cur may be long out of date. */
static bool judged(const struct tick *t, const char *key)
{
	size_t k = strlen(key);
	const char *p = t->keys;

	while (p) {
		if (!strncmp(p, key, k) && (p[k] == ' ' || !p[k]))
			return true;
		p = strchr(p, ' ');
		if (p)
			p++;
	}
	return false;
}

/* <key>.cur, if the last tick judged the key; good and bad are the two words
 * house-notify uses for it. */
static enum fact current(const struct facts_paths *p, const struct tick *t, const char *key,
			 const char *good, const char *bad)
{
	char text[LINE_BYTES + 1], name[32], *word[2];
	int64_t clock_time;

	if (!judged(t, key))
		return F_UNKNOWN;
	snprintf(name, sizeof(name), "%s.cur", key);
	state_file(p, name, text);
	if (!split(text, word, 2) || !number(word[1], &clock_time))
		return F_UNKNOWN;
	if (!strcmp(word[0], good))
		return F_GOOD;
	return !strcmp(word[0], bad) ? F_BAD : F_UNKNOWN;
}

/* How long the state has lasted, from <key>.up. */
static int64_t lasted(char *text, const char *state, const struct now *now)
{
	char *word[3];
	int64_t up;

	if (!now->known || !split(text, word, 3) || strcmp(word[0], state) || !number(word[1], &up))
		return FOR_UNKNOWN;
	if (strcmp(word[2], now->boot))
		return FOR_BEFORE_START;
	return up <= now->up ? now->up - up : FOR_UNKNOWN;
}

static bool tick_fresh(const struct tick *t, const struct now *now)
{
	return now->known && t->keys && !strcmp(t->boot, now->boot) && t->up <= now->up &&
	       now->up - t->up <= TICK_MAX_S;
}

/* The value of the first line "key=value". false if there is none. */
static bool value(const char *text, const char *key, char *out, size_t cap)
{
	size_t k = strlen(key);
	const char *end;

	for (; (end = strchr(text, '\n')); text = end + 1) {
		if (strncmp(text, key, k) || text[k] != '=')
			continue;
		text += k + 1;
		if ((size_t)(end - text) >= cap)
			return false;
		memcpy(out, text, (size_t)(end - text));
		out[end - text] = '\0';
		return true;
	}
	return false;
}

/* "ok (ping N ms)" or "off on purpose"; not "not back" or "not checked" */
static bool is_back(const char *v)
{
	return !strncmp(v, "ok", 2) || !strncmp(v, "off on purpose", 14);
}

/* The result in a restart file and when it was written. false unless it is of
 * this start and not from the future. */
static bool result_in(const char *text, const struct now *now, char *res, size_t cap, int64_t *up)
{
	char up_text[32], boot[64];

	return now->known && value(text, "up", up_text, sizeof(up_text)) && number(up_text, up) &&
	       value(text, "boot", boot, sizeof(boot)) && !strcmp(boot, now->boot) &&
	       value(text, "res", res, cap) && *up <= now->up;
}

/* One restart file, of modem-restart or (own) of housecall. LR_NONE unless it
 * is of this start, of the last 24 h and says a result we know. */
static struct restart restart_in(const char *text, bool own, const struct now *now)
{
	struct restart r = { .what = LR_NONE };
	char res[32], lte[64], sms[64];
	int64_t up;

	if (!result_in(text, now, res, sizeof(res), &up) || now->up - up > SAID_FOR_S)
		return r;
	r.ago = now->up - up;
	if (own) {
		/* "started" and "done" only keep the 15-minute limit: last-result says more */
		if (!strcmp(res, "refused") || !strcmp(res, "gave-up"))
			r.what = LR_NOT_DONE;
		else if (!strcmp(res, "failed"))
			r.what = LR_FAILED;
		r.no_details = !strcmp(res, "no-details");
	} else if (!strncmp(res, "failed:", 7)) {
		r.what = LR_FAILED;
		r.gone = !strcmp(res + 7, "back");
	} else if (!strcmp(res, "ok") && value(text, "lte", lte, sizeof(lte)) &&
		   value(text, "sms", sms, sizeof(sms))) {
		r.what = LR_OK;
		r.lte = is_back(lte);
		r.sms = is_back(sms);
	}
	return r;
}

void facts_read(const struct facts_paths *p, struct facts *f)
{
	char fibre_up[LINE_BYTES + 1], tick_text[LINE_BYTES + 1];
	char mr_text[RESULT_BYTES + 1], own_text[RESULT_BYTES + 1];
	struct restart mr, own, *last;
	struct tick tick;
	struct now now;

	*f = (struct facts){ .fibre_for_s = FOR_UNKNOWN, .stale = true, .up_s = -1 };
	/* the list first: it says which .cur files to believe */
	state_file(p, "tick.up", tick_text);
	tick = read_tick(tick_text);
	f->fibre = current(p, &tick, "fibre", "up", "down");
	f->internet = current(p, &tick, "internet", "up", "down");
	f->lte = current(p, &tick, "lte", "ok", "broken");
	f->sms = current(p, &tick, "sms", "ok", "broken");
	state_file(p, "fibre.up", fibre_up);
	read_file(p->mr_result, mr_text, RESULT_BYTES);
	read_file(p->own_result, own_text, RESULT_BYTES);

	/* The running time is read last: a file written meanwhile must not
	 * seem to be from the future. */
	now = read_now(p);
	if (!now.known)
		return;
	f->up_s = now.up;
	f->stale = !tick_fresh(&tick, &now);
	if (f->fibre != F_UNKNOWN)
		f->fibre_for_s = lasted(fibre_up, f->fibre == F_GOOD ? "up" : "down", &now);

	mr = restart_in(mr_text, false, &now);
	own = restart_in(own_text, true, &now);
	/* an older one would be taken for the one that was asked for */
	if (own.no_details && own.ago < mr.ago)
		return;
	/* the newer one; in the same second modem-restart's says more */
	last = mr.what != LR_NONE && (own.what == LR_NONE || mr.ago <= own.ago) ? &mr : &own;
	if (last->what == LR_NONE)
		return;
	f->last = last->what;
	f->last_ago_s = last->ago;
	f->last_lte_back = last->lte;
	f->last_sms_back = last->sms;
	f->last_gone = last->gone;
}

int64_t facts_last_done(const struct facts_paths *p)
{
	char text[RESULT_BYTES + 1], res[32];
	struct now now;
	int64_t up;

	read_file(p->own_result, text, RESULT_BYTES);
	now = read_now(p);
	return result_in(text, &now, res, sizeof(res), &up) &&
	       (!strcmp(res, "done") || !strcmp(res, "started") || !strcmp(res, "failed") ||
		!strcmp(res, "no-details")) ? up : 0;
}
