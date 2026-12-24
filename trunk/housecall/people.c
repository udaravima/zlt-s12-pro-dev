/* The people file, PINs and locks; see people.h. */
#define _GNU_SOURCE	/* mkostemp, fallocate */
#include <crypt.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include "fileio.h"
#include "people.h"

#define DIGITS		"0123456789"
#define LETTERS		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
#define B64		"./" DIGITS LETTERS
#define HASH_LEN	63		/* "$5$", 16 salt, "$", 43 */
#define PEOPLE_BYTES	2048		/* 8 of the longest lines are 1600 */
#define TRIES_MAX	64		/* ids with wrong tries since the router start */
#define TRIES_BYTES	4096		/* 64 of the longest lines are under 3000 */
#define COUNT_MAX	1000000

/* --- files --- */

static bool stat_safe(const struct stat *st)
{
	return S_ISREG(st->st_mode) && st->st_uid == geteuid() &&
	       !(st->st_mode & 077) && st->st_nlink == 1;
}

static bool file_safe(int fd)
{
	struct stat st;

	return !fstat(fd, &st) && stat_safe(&st);
}

/* The whole file as a string. -1 if it is too long, holds a NUL byte or its
 * last line has no end. */
static int read_text(int fd, char *buf, size_t cap)
{
	size_t len = 0;

	while (len < cap) {
		ssize_t n = read(fd, buf + len, cap - len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return -1;
		if (!n)
			break;
		len += (size_t)n;
	}
	if (len == cap || memchr(buf, '\0', len) || (len && buf[len - 1] != '\n'))
		return -1;
	buf[len] = '\0';
	return 0;
}

/* The next piece of *s up to sep, which is cut off; NULL when none is left.
 * Unlike strtok() it gives empty pieces too. */
static char *cut(char **s, char sep)
{
	char *piece = *s, *end;

	if (!piece)
		return NULL;
	end = strchr(piece, sep);
	if (end)
		*end++ = '\0';
	*s = end;
	return piece;
}

/* --- people --- */

/* at least min characters, all out of set, with the end inside cap bytes */
static bool made_of(const char *s, size_t cap, size_t min, const char *set)
{
	size_t n = strnlen(s, cap);

	return n < cap && n >= min && strspn(s, set) == n;
}

static bool id_valid(const char *id)
{
	return made_of(id, 9, 1, DIGITS LETTERS);
}

static bool hash_valid(const char *h)
{
	return strnlen(h, 64) == HASH_LEN && !strncmp(h, "$5$", 3) &&
	       strspn(h + 3, B64) == 16 && h[19] == '$' && strspn(h + 20, B64) == 43;
}

static bool is_mobile(const char *phone)
{
	return strlen(phone) >= 7;
}

/* Two mobile numbers are one phone if their last 9 digits agree (the rule of
 * direct_allowed()); extensions must be equal. */
static bool same_phone(const char *a, const char *b)
{
	size_t la = strlen(a), lb = strlen(b);

	if (is_mobile(a) != is_mobile(b))
		return false;
	if (is_mobile(a)) {
		a += la > 9 ? la - 9 : 0;
		b += lb > 9 ? lb - 9 : 0;
	}
	return !strcmp(a, b);
}

static const char *person_check(const struct person *p)
{
	if (!id_valid(p->id))
		return "a person has a damaged ID";
	if (!made_of(p->name, sizeof p->name, 1, DIGITS LETTERS " -") ||
	    strspn(p->name, " ") == strlen(p->name))
		return "a name must be 1 to 24 letters, digits, spaces or hyphens";
	if (p->nphones < 0 || p->nphones > HC_MAX_PHONES)
		return "a person can have at most 4 phones";
	for (int i = 0; i < p->nphones; i++) {
		if (!made_of(p->phone[i], sizeof p->phone[i], 2, DIGITS))
			return "a phone number must be 2 to 24 digits";
		if (!strcmp(p->phone[i], "100"))
			return "extension 100 can't be used: its keys reach programs only as sound";
	}
	if (p->hash[0] && !hash_valid(p->hash))
		return "a stored PIN is damaged";
	return NULL;
}

const char *people_check(const struct people *all)
{
	if (all->n < 0 || all->n > HC_MAX_PEOPLE)
		return "there can be at most 8 people";
	for (int i = 0; i < all->n; i++) {
		const struct person *p = &all->p[i];
		const char *why = person_check(p);
		if (why)
			return why;
		/* against everybody before, and the phones before of this one */
		for (int j = 0; j <= i; j++) {
			const struct person *q = &all->p[j];
			if (j < i && !strcmp(p->id, q->id))
				return "two people have the same ID";
			if (j < i && !strcmp(p->name, q->name))
				return "two people have the same name";
			for (int a = 0; a < p->nphones; a++)
				for (int b = 0; b < (j < i ? q->nphones : a); b++)
					if (same_phone(p->phone[a], q->phone[b]))
						return "a phone is listed twice; it can belong to one person only";
		}
	}
	return NULL;
}

const struct person *people_by_caller(const struct people *all, const struct caller *c)
{
	const char *num = c->num;

	if (c->kind != CALLER_SIM && c->kind != CALLER_INSIDE)
		return NULL;
	if (strnlen(c->num, sizeof c->num) == sizeof c->num)
		return NULL;
	if (c->kind == CALLER_SIM && *num == '+')
		num++;
	if (!made_of(num, sizeof c->num, 2, DIGITS))
		return NULL;
	for (int i = 0; i < all->n && i < HC_MAX_PEOPLE; i++)
		for (int j = 0; j < all->p[i].nphones && j < HC_MAX_PHONES; j++) {
			const char *phone = all->p[i].phone[j];
			/* mobile numbers come over the SIM, extensions from inside */
			if (is_mobile(phone) == (c->kind == CALLER_SIM) && same_phone(phone, num))
				return &all->p[i];
		}
	return NULL;
}

const struct person *people_by_id(const struct people *all, const char *id)
{
	for (int i = 0; i < all->n && i < HC_MAX_PEOPLE; i++)
		if (!strcmp(all->p[i].id, id))
			return &all->p[i];
	return NULL;
}

static int copy(char *dst, size_t cap, const char *src)
{
	size_t n = strlen(src);

	if (n >= cap)
		return -1;
	memcpy(dst, src, n + 1);
	return 0;
}

/* "id \t name \t phone,phone \t 0|1 \t hash" */
static int parse_person(char *line, struct person *p)
{
	const char *id = cut(&line, '\t'), *name = cut(&line, '\t');
	char *phones = cut(&line, '\t');
	const char *may = cut(&line, '\t'), *hash = cut(&line, '\t'), *phone;

	if (!hash || line)
		return -1;
	if (strcmp(may, "0") && strcmp(may, "1"))
		return -1;
	p->may_restart = *may == '1';
	if (copy(p->id, sizeof p->id, id) || copy(p->name, sizeof p->name, name) ||
	    copy(p->hash, sizeof p->hash, hash))
		return -1;
	if (!*phones)
		return 0;
	while ((phone = cut(&phones, ',')) != NULL) {
		if (p->nphones == HC_MAX_PHONES ||
		    copy(p->phone[p->nphones++], sizeof p->phone[0], phone))
			return -1;
	}
	return 0;
}

int people_load(const char *path, struct people *out)
{
	static const struct people nobody;
	struct people all = nobody;
	char buf[PEOPLE_BYTES], *rest = buf, *line;

	*out = nobody;
	struct stat st;
	int fd = hc_open_current(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, &st);
	if (fd < 0)
		return errno == ENOENT ? 1 : -1;
	bool ok = stat_safe(&st) && !read_text(fd, buf, sizeof buf);
	close(fd);
	if (!ok)
		return -1;
	/* the last piece is what follows the last line end: nothing */
	while ((line = cut(&rest, '\n')) != NULL && rest)
		if (all.n == HC_MAX_PEOPLE || parse_person(line, &all.p[all.n++]))
			return -1;
	if (people_check(&all))
		return -1;
	*out = all;
	return 0;
}

/* The folder that path is in, open so that a rename in it can be synced. */
static int folder_open(const char *path)
{
	char dir[PATH_MAX] = ".";
	const char *slash = strrchr(path, '/');

	if (slash) {
		size_t n = slash == path ? 1 : (size_t)(slash - path);	/* "/x" is in "/" */
		if (n >= sizeof dir)
			return -1;
		memcpy(dir, path, n);
		dir[n] = '\0';
	}
	return open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

int people_save(const char *path, const struct people *in)
{
	char buf[PEOPLE_BYTES], tmp[PATH_MAX];
	size_t len = 0;

	if (people_check(in))
		return -1;
	/* a list that passed the check always fits */
	for (int i = 0; i < in->n; i++) {
		const struct person *p = &in->p[i];
		len += (size_t)snprintf(buf + len, sizeof buf - len, "%s\t%s\t", p->id, p->name);
		for (int j = 0; j < p->nphones; j++)
			len += (size_t)snprintf(buf + len, sizeof buf - len, "%s%s", j ? "," : "", p->phone[j]);
		len += (size_t)snprintf(buf + len, sizeof buf - len, "\t%d\t%s\n", p->may_restart, p->hash);
	}
	if ((size_t)snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= sizeof tmp)
		return -1;
	int dir = folder_open(path);	/* before anything changes */
	if (dir < 0)
		return -1;
	int fd = mkostemp(tmp, O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		close(dir);
		return -1;
	}
	bool ok = !fchmod(fd, 0600) && file_safe(fd) && !hc_write_all(fd, buf, len) && !fsync(fd);
	if (close(fd))
		ok = false;
	if (!ok || rename(tmp, path)) {
		unlink(tmp);
		ok = false;
	} else if (fsync(dir)) {	/* or a power cut can bring the old file back */
		ok = false;
	}
	close(dir);
	return ok ? 0 : -1;
}

/* --- PINs --- */

const char *pin_check(const char *pin)
{
	size_t n = strlen(pin);
	bool same = true, up = true, down = true;

	if (n < 6 || n > 8 || strspn(pin, DIGITS) != n)
		return "a PIN is 6 to 8 digits";
	for (size_t i = 1; i < n; i++) {
		same = same && pin[i] == pin[i - 1];
		up = up && pin[i] == pin[i - 1] + 1;
		down = down && pin[i] == pin[i - 1] - 1;
	}
	if (same)
		return "a PIN can't be one digit repeated";
	if (up || down)
		return "a PIN can't be a row of digits counting up or down";
	return NULL;
}

int pin_hash(const char *pin, char out[64])
{
	unsigned char rnd[16];
	char setting[3 + 16 + 1] = "$5$";

	out[0] = '\0';
	if (getrandom(rnd, sizeof rnd, 0) != (ssize_t)sizeof rnd)
		return -1;
	for (size_t i = 0; i < sizeof rnd; i++)
		setting[3 + i] = (B64)[rnd[i] & 63];
	setting[3 + 16] = '\0';
	const char *h = crypt(pin, setting);
	if (!h || !hash_valid(h) || strncmp(h, setting, strlen(setting)))
		return -1;
	memcpy(out, h, HASH_LEN + 1);
	return 0;
}

bool pin_matches(const struct person *who, const char *pin)
{
	bool stored = who && hash_valid(who->hash);
	const char *h = crypt(pin ? pin : "", stored ? who->hash : "$5$................");

	if (!stored || !pin || !h || strnlen(h, HASH_LEN + 1) != HASH_LEN)
		return false;
	unsigned char diff = 0;
	for (int i = 0; i < HASH_LEN; i++)
		diff |= (unsigned char)(h[i] ^ who->hash[i]);
	return !diff;
}

/* --- wrong tries --- */

struct tries {
	int fd, n;
	struct { char id[9]; int count; int64_t until; } t[TRIES_MAX];
};

/* digits only; a number too big for int64 comes back as the biggest one */
static int number(const char *s, int64_t *out)
{
	if (!*s || strspn(s, DIGITS) != strlen(s))
		return -1;
	*out = strtoll(s, NULL, 10);
	return 0;
}

static int tries_find(const struct tries *t, const char *id)
{
	for (int i = 0; i < t->n; i++)
		if (!strcmp(t->t[i].id, id))
			return i;
	return -1;
}

/* "id count locked_until_up_s". 5 tries or more always come with a lock; a
 * lock beside a lower count is taken as a lock, so that it runs out. */
static int parse_tries(char *text, struct tries *t)
{
	char *line;

	t->n = 0;
	while ((line = cut(&text, '\n')) != NULL && text) {
		const char *id = cut(&line, ' '), *count = cut(&line, ' '), *until = cut(&line, ' ');
		int64_t c, u;

		if (!until || line || !id_valid(id) || tries_find(t, id) >= 0 || t->n == TRIES_MAX)
			return -1;
		if (number(count, &c) || number(until, &u) || c < 1 || c > COUNT_MAX ||
		    (c >= HC_LOCK_AFTER && !u))
			return -1;
		strcpy(t->t[t->n].id, id);
		t->t[t->n].count = (int)c;
		t->t[t->n++].until = u;
	}
	return 0;
}

static int lock(int fd)
{
	int r;

	do
		r = flock(fd, LOCK_EX);
	while (r && errno == EINTR);
	return r;
}

/* Open, lock and read. The lock holds until close(t->fd). */
static int tries_open(const char *path, const char *id, struct tries *t)
{
	char buf[TRIES_BYTES];

	if (!id_valid(id))
		return -1;
	t->fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
	if (t->fd < 0)
		return -1;
	/* and again with the lock: it may have been removed while we waited,
	 * and a try counted in a file without a name is lost */
	if (!file_safe(t->fd) || lock(t->fd) || !file_safe(t->fd) ||
	    read_text(t->fd, buf, sizeof buf) || parse_tries(buf, t)) {
		close(t->fd);
		return -1;
	}
	return 0;
}

/* Written in place: a new file would leave the next one waiting on the old
 * file's lock. */
static int tries_write(const struct tries *t)
{
	char buf[TRIES_BYTES];
	size_t len = 0;

	for (int i = 0; i < t->n; i++)
		len += (size_t)snprintf(buf + len, sizeof buf - len, "%s %d %" PRId64 "\n",
					t->t[i].id, t->t[i].count, t->t[i].until);
	if (lseek(t->fd, 0, SEEK_SET) || hc_write_all(t->fd, buf, len) || ftruncate(t->fd, (off_t)len))
		return -1;
	return 0;
}

static void tries_drop(struct tries *t, int i)
{
	t->t[i] = t->t[--t->n];
}

/* Forget locks that have run out, and cut those that reach further than a lock
 * can. True if anything changed. */
static bool tries_age(struct tries *t, int64_t up_s)
{
	bool changed = false;

	for (int i = t->n - 1; i >= 0; i--) {
		if (!t->t[i].until)
			continue;
		if (t->t[i].until <= up_s) {
			tries_drop(t, i);
			changed = true;
		} else if (t->t[i].until - up_s > HC_LOCK_S) {
			t->t[i].until = up_s + HC_LOCK_S;
			changed = true;
		}
	}
	return changed;
}

int tries_wrong(const char *path, const char *id, int64_t up_s)
{
	struct tries t;
	int count = -1;

	if (up_s <= 0 || tries_open(path, id, &t))
		return -1;
	tries_age(&t, up_s);
	int i = tries_find(&t, id);
	if (i < 0 && t.n < TRIES_MAX) {
		i = t.n++;
		strcpy(t.t[i].id, id);
		t.t[i].count = 0;
		t.t[i].until = 0;
	}
	if (i >= 0) {
		if (t.t[i].count < COUNT_MAX)
			t.t[i].count++;
		if (t.t[i].count == HC_LOCK_AFTER)
			t.t[i].until = up_s + HC_LOCK_S;
		if (!tries_write(&t))
			count = t.t[i].count;
	}
	close(t.fd);
	return count;
}

int64_t tries_left(const char *path, const char *id, int64_t up_s)
{
	struct tries t;
	int64_t left = 0;

	if (up_s <= 0 || tries_open(path, id, &t))
		return -1;
	bool changed = tries_age(&t, up_s);
	int i = tries_find(&t, id);
	if (i >= 0 && t.t[i].until)
		left = t.t[i].until - up_s;
	else if (i < 0 && t.n == TRIES_MAX)
		left = -1;	/* no place left to count a wrong try */
	/* a cut lock must be written down, or it would be cut anew for ever.
	 * And the next wrong try needs room: without it, it would not be counted
	 * and the one after it would be let in again. */
	if ((changed && tries_write(&t)) ||
	    fallocate(t.fd, FALLOC_FL_KEEP_SIZE, 0, TRIES_BYTES))
		left = -1;
	close(t.fd);
	return left;
}

int tries_clear(const char *path, const char *id)
{
	struct tries t;
	int r = 0;

	if (tries_open(path, id, &t))
		return -1;
	int i = tries_find(&t, id);
	if (i >= 0) {
		tries_drop(&t, i);
		r = tries_write(&t);
	}
	close(t.fd);
	return r;
}
