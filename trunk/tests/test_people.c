#define _GNU_SOURCE	/* fallocate */
#include "t.h"
#include "people.h"
#include "rules.h"
#include <crypt.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/* --- stand-ins for system calls; each does the real thing unless told not to --- */
static bool no_random, other_user, no_fsync, no_truncate, no_space, no_folder_fsync;
static ino_t folder_synced;
static int flock_interrupts;
static int crypt_calls;
static char crypt_setting[128];

ssize_t getrandom(void *buf, size_t len, unsigned flags)
{
	if (no_random) return -1;
	return syscall(SYS_getrandom, buf, len, flags);
}

uid_t geteuid(void)
{
	return (uid_t)syscall(SYS_geteuid) + (other_user ? 1 : 0);
}

int fsync(int fd)
{
	struct stat st;
	if (no_fsync) return -1;
	if (!fstat(fd, &st) && S_ISDIR(st.st_mode)) {
		if (no_folder_fsync) return -1;
		folder_synced = st.st_ino;
	}
	return (int)syscall(SYS_fsync, fd);
}

int flock(int fd, int op)
{
	if (flock_interrupts > 0) {
		flock_interrupts--;
		errno = EINTR;
		return -1;
	}
	return (int)syscall(SYS_flock, fd, op);
}

int ftruncate(int fd, off_t len)
{
	if (no_truncate) return -1;
	return (int)syscall(SYS_ftruncate, fd, len);
}

int fallocate(int fd, int mode, off_t off, off_t len)
{
	if (no_space) return -1;
	return (int)syscall(SYS_fallocate, fd, mode, off, len);
}

char *crypt(const char *pin, const char *setting)
{
	static struct crypt_data d;
	crypt_calls++;
	snprintf(crypt_setting, sizeof crypt_setting, "%s", setting);
	return crypt_r(pin, setting, &d);
}

/* --- helpers --- */
static char dir[] = "/tmp/test_people_XXXXXX";
static char file[64], other[64], tries[64];

/* Made by `openssl passwd -5 -salt 'Abcdefgh./012345' 902814`; the router's
 * musl gives the same string. */
#define PIN      "902814"
#define PIN_HASH "$5$Abcdefgh./012345$v4EINN..NlOwQ7XBnHSMlIwAEeGBZyFQSaKHRmfddP7"

static void put(const char *path, const char *text, size_t len, mode_t mode)
{
	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0 || write(fd, text, len) != (ssize_t)len || fchmod(fd, mode)) abort();
	close(fd);
}

static void put_text(const char *text) { put(file, text, strlen(text), 0600); }

static const char *slurp(const char *path)
{
	static char buf[8192];
	FILE *f = fopen(path, "r");
	size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
	if (f) fclose(f);
	buf[n] = '\0';
	return buf;
}

static struct person mk(const char *id, const char *name, const char *phone)
{
	struct person p;
	memset(&p, 0, sizeof p);
	snprintf(p.id, sizeof p.id, "%s", id);
	snprintf(p.name, sizeof p.name, "%s", name);
	if (phone) {
		snprintf(p.phone[0], sizeof p.phone[0], "%s", phone);
		p.nphones = 1;
	}
	return p;
}

static struct people one(const char *phone)
{
	struct people all;
	memset(&all, 0, sizeof all);
	all.p[0] = mk("p1", "Anna", phone);
	all.n = 1;
	return all;
}

static struct people two(const char *a, const char *b)
{
	struct people all = one(a);
	all.p[1] = mk("p2", "Ben", b);
	all.n = 2;
	return all;
}

static const struct person *find(const struct people *all, enum caller_kind kind, const char *num)
{
	struct caller c = { .kind = kind };
	snprintf(c.num, sizeof c.num, "%s", num);
	return people_by_caller(all, &c);
}

static int load(void)
{
	static struct people out;
	memset(&out, 0x55, sizeof out);
	int r = people_load(file, &out);
	if (r) CHECK(out.n == 0);   /* whatever goes wrong, nobody is in the list */
	return r;
}

/* --- people --- */
T(caller_forms)
{
	struct people all = two("0700000001", "204");
	const char *forms[] = { "+94700000001", "0094700000001", "94700000001", "0700000001" };
	struct mt_conf conf = { .ndirect_allow = 1 };
	strcpy(conf.direct_allow[0], "0700000001");
	for (size_t i = 0; i < 4; i++) {
		CHECK(direct_allowed(forms[i], &conf));   /* the rule we have to agree with */
		CHECK(find(&all, CALLER_SIM, forms[i]) == &all.p[0]);
		CHECK(find(&all, CALLER_INSIDE, forms[i]) == NULL);
	}
	CHECK(find(&all, CALLER_SIM, "0700000002") == NULL);
	CHECK(find(&all, CALLER_SIM, "0800000001") == NULL);   /* differs in the 9th digit from the end */
	CHECK(find(&all, CALLER_SIM, "1700000001") == &all.p[0]);   /* the 10th doesn't count */
	CHECK(find(&all, CALLER_INSIDE, "204") == &all.p[1]);
	CHECK(find(&all, CALLER_SIM, "204") == NULL);
	CHECK(find(&all, CALLER_INSIDE, "0204") == NULL);
	CHECK(find(&all, CALLER_INSIDE, "20") == NULL);
}

T(caller_length_edges)
{
	/* 7 digits make a mobile number, 6 an extension; under 9 the whole number counts */
	struct people all = two("1234567", "123456");
	CHECK(find(&all, CALLER_SIM, "1234567") == &all.p[0]);
	CHECK(find(&all, CALLER_INSIDE, "1234567") == NULL);
	CHECK(find(&all, CALLER_INSIDE, "123456") == &all.p[1]);
	CHECK(find(&all, CALLER_SIM, "123456") == NULL);
	CHECK(find(&all, CALLER_SIM, "9991234567") == NULL);
	CHECK(find(&all, CALLER_SIM, "01234567") == NULL);
}

T(caller_odd)
{
	struct people all = two("0700000001", "204");
	const char *odd[] = { "", "+", "++94700000001", "94700000001+", "0700 000001", "anonymous",
			      "x0700000001", "7" };
	for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) {
		CHECK(find(&all, CALLER_SIM, odd[i]) == NULL);
		CHECK(find(&all, CALLER_INSIDE, odd[i]) == NULL);
	}
	CHECK(find(&all, CALLER_INSIDE, "+204") == NULL);
	CHECK(find(&all, (enum caller_kind)0, "204") == NULL);
	CHECK(find(&all, (enum caller_kind)0, "0700000001") == NULL);
	struct caller full = { .kind = CALLER_SIM };
	memset(full.num, '1', sizeof full.num);   /* not terminated */
	CHECK(people_by_caller(&all, &full) == NULL);
}

T(by_id)
{
	struct people all = two("0700000001", "204");
	CHECK(people_by_id(&all, "p2") == &all.p[1]);
	CHECK(people_by_id(&all, "p3") == NULL);
	CHECK(people_by_id(&all, "") == NULL);
	CHECK(people_by_id(&all, "p") == NULL);
}

T(phone_taken)
{
	struct people all = two("0700000001", "0700000002");
	CHECK(people_check(&all) == NULL);
	all = two("0700000001", "94700000001");
	CHECK(people_check(&all) != NULL);
	all = two("204", "204");
	CHECK(people_check(&all) != NULL);
	all = two("0700000001", "204");
	strcpy(all.p[0].phone[1], "94700000001");   /* twice for one person */
	all.p[0].nphones = 2;
	CHECK(people_check(&all) != NULL);
}

T(phone_rules)
{
	const char *good[] = { "20", "101", "1000", "123456", "1234567", "123456789012345678901234" };
	const char *bad[] = { "", "1", "100", "+94700000001", "070 000 0001", "20a" };
	for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
		struct people all = one(good[i]);
		CHECK(people_check(&all) == NULL);
	}
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		struct people all = one(bad[i]);
		CHECK(people_check(&all) != NULL);
	}
	struct people all = one("100");
	const char *why = people_check(&all);
	CHECK(why && strstr(why, "100") && strstr(why, "sound"));
	all = one("204");
	memset(all.p[0].phone[0], '1', sizeof all.p[0].phone[0]);   /* 25 digits */
	CHECK(people_check(&all) != NULL);
	all = one("204");
	strcpy(all.p[0].phone[1], "205");
	strcpy(all.p[0].phone[2], "206");
	strcpy(all.p[0].phone[3], "207");
	all.p[0].nphones = 4;
	CHECK(people_check(&all) == NULL);
	all.p[0].nphones = 5;
	CHECK(people_check(&all) != NULL);
	all.p[0].nphones = -1;
	CHECK(people_check(&all) != NULL);
}

T(name_and_id_rules)
{
	const char *good[] = { "A", "Anna Marie-2", "abcdefghijklmnopqrstuvwx" /* 24 */ };
	const char *bad[] = { "", " ", "   ", "Anna,B", "Anna\tB", "Anna\nB", "Ann_a", "Ann\xc3\xa9" };
	struct people all = one("204");
	for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
		all.p[0] = mk("p1", good[i], "204");
		CHECK(people_check(&all) == NULL);
	}
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		all.p[0] = mk("p1", bad[i], "204");
		CHECK(people_check(&all) != NULL);
	}
	memset(all.p[0].name, 'a', sizeof all.p[0].name);   /* 25 */
	CHECK(people_check(&all) != NULL);

	const char *bad_id[] = { "", "p 1", "p\t1", "p,1" };
	for (size_t i = 0; i < sizeof bad_id / sizeof *bad_id; i++) {
		all.p[0] = mk(bad_id[i], "Anna", "204");
		CHECK(people_check(&all) != NULL);
	}
	all.p[0] = mk("p1a2b3c4", "Anna", "204");
	CHECK(people_check(&all) == NULL);
	memset(all.p[0].id, 'p', sizeof all.p[0].id);
	CHECK(people_check(&all) != NULL);

	all = two("204", "205");
	strcpy(all.p[1].name, "Anna");
	CHECK(people_check(&all) != NULL);
	all = two("204", "205");
	strcpy(all.p[1].id, "p1");
	CHECK(people_check(&all) != NULL);
	all.n = 9;
	CHECK(people_check(&all) != NULL);
	all.n = -1;
	CHECK(people_check(&all) != NULL);
}

/* --- the people file --- */
T(save_and_load)
{
	struct people all = two("0700000001", "204"), back;
	strcpy(all.p[0].phone[1], "205");
	all.p[0].nphones = 2;
	all.p[0].may_restart = true;
	strcpy(all.p[0].hash, PIN_HASH);
	all.p[1].nphones = 0;   /* nobody's phone, no PIN: kept, never gets in */
	all.p[1].phone[0][0] = '\0';
	mode_t old = umask(0277);
	CHECK(people_save(file, &all) == 0);
	umask(old);
	struct stat st;
	CHECK(stat(file, &st) == 0 && (st.st_mode & 07777) == 0600);
	CHECK_STR(slurp(file), "p1\tAnna\t0700000001,205\t1\t" PIN_HASH "\np2\tBen\t\t0\t\n");
	CHECK(people_load(file, &back) == 0);
	CHECK(back.n == 2 && back.p[0].nphones == 2 && back.p[1].nphones == 0);
	CHECK(back.p[0].may_restart && !back.p[1].may_restart);
	CHECK_STR(back.p[0].id, "p1");
	CHECK_STR(back.p[0].name, "Anna");
	CHECK_STR(back.p[0].phone[1], "205");
	CHECK_STR(back.p[0].hash, PIN_HASH);
	CHECK_STR(back.p[1].hash, "");

	all.n = 0;
	CHECK(people_save(file, &all) == 0);
	CHECK(people_load(file, &back) == 0 && back.n == 0);
}

T(eight_people)
{
	struct people all;
	memset(&all, 0, sizeof all);
	all.n = HC_MAX_PEOPLE;
	for (int i = 0; i < HC_MAX_PEOPLE; i++) {   /* the longest file there can be */
		struct person *p = &all.p[i];
		snprintf(p->id, sizeof p->id, "p100000%c", '0' + i);
		snprintf(p->name, sizeof p->name, "abcdefghijklmnopqrstuvw%c", '0' + i);
		for (int j = 0; j < HC_MAX_PHONES; j++)
			snprintf(p->phone[j], sizeof p->phone[j], "123456789012345678901%c%c7", '0' + i, '0' + j);
		p->nphones = HC_MAX_PHONES;
		strcpy(p->hash, PIN_HASH);
	}
	CHECK(people_check(&all) == NULL);
	CHECK(people_save(file, &all) == 0);
	CHECK(load() == 0);

	char text[4096];
	int n = 0;
	for (int i = 1; i <= 9; i++) {
		n += snprintf(text + n, sizeof text - n, "p%d\tP%d\t20%d\t0\t\n", i, i, i);
		put_text(text);
		CHECK(load() == (i <= 8 ? 0 : -1));
	}
}

#define LINE "p1\tAnna\t0700000001\t1\t" PIN_HASH "\n"

T(file_rights)
{
	unlink(file);
	CHECK(load() == 1);
	put_text(LINE);
	CHECK(load() == 0);
	const mode_t open_to_others[] = { 0640, 0620, 0610, 0604, 0602, 0601 };
	for (size_t i = 0; i < 6; i++) {
		put(file, LINE, strlen(LINE), open_to_others[i]);
		CHECK(load() == -1);
	}
	put(file, LINE, strlen(LINE), 0400);
	CHECK(load() == 0);
	if (syscall(SYS_geteuid) != 0) {
		put(file, LINE, strlen(LINE), 0000);
		CHECK(load() == -1);
	}

	put(other, LINE, strlen(LINE), 0600);
	unlink(file);
	CHECK(symlink(other, file) == 0);
	CHECK(load() == -1);
	unlink(file);
	CHECK(symlink("/nonexistent", file) == 0);
	CHECK(load() == -1);
	unlink(file);
	CHECK(link(other, file) == 0);   /* a second hard link */
	CHECK(load() == -1);
	unlink(other);
	CHECK(load() == 0);

	other_user = true;   /* the file now belongs to somebody else */
	CHECK(load() == -1);
	other_user = false;

	unlink(file);
	CHECK(mkdir(file, 0700) == 0);
	CHECK(load() == -1);
	rmdir(file);
	CHECK(mkfifo(file, 0600) == 0);
	alarm(5);   /* opening a pipe must not hang */
	CHECK(load() == -1);
	alarm(0);
	unlink(file);
}

T(damaged_file)
{
	const char *bad[] = {
		"p1\tAnna\t204\t1\t",                              /* no line end */
		LINE "p2\tBen\t205\t0\t",                          /* cut */
		"p1\tAnna\t204\t1\n",                              /* a field less */
		"p1\tAnna\t204\t1\t\t\n",                          /* a field more */
		"p1\tAnna\t204\t2\t\n",
		"p1\tAnna\t204\t\t\n",
		"p1\tAnna\t204\t01\t\n",
		"p1\tAnna\t204,\t1\t\n",
		"p1\tAnna\t,204\t1\t\n",
		"p1\tAnna\t201,202,203,204,205\t1\t\n",            /* 5 phones */
		"p1\tAnna\t100\t1\t\n",
		"p123456789\tAnna\t204\t1\t\n",
		"p1\tabcdefghijklmnopqrstuvwxy\t204\t1\t\n",
		"p1\tAnna\t1234567890123456789012345\t1\t\n",
		"p1\tAnna\t204\t1\tplaintext\n",
		"p1\tAnna\t204\t1\t$5$Abcdefgh./012345$v4EINN\n",  /* a cut hash */
		"p1\tAnna\t204\t1\t" PIN_HASH "x\n",
		"p1\tAnna\t204\t1\t" PIN_HASH "\r\n",
		LINE "\n",
		"\n" LINE,
		LINE "p2\tAnna\t205\t0\t\n",                       /* a name twice */
		LINE "p2\tBen\t94700000001\t0\t\n",                /* a phone twice */
	};
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		put_text(bad[i]);
		if (load() != -1) {
			fprintf(stderr, "damaged_file: case %zu was accepted\n", i);
			t_failures++;
		}
	}
	static const char nul[] = LINE "\0junk\n";
	put(file, nul, sizeof nul - 1, 0600);
	CHECK(load() == -1);
	static char big[5000];
	memset(big, 'a', sizeof big);
	big[sizeof big - 1] = '\n';
	put(file, big, sizeof big, 0600);
	CHECK(load() == -1);
}

T(save_is_whole)
{
	char sub[64], path[80];
	snprintf(sub, sizeof sub, "%s/ro", dir);
	snprintf(path, sizeof path, "%s/people", sub);
	CHECK(mkdir(sub, 0700) == 0);
	struct people all = one("204");
	CHECK(people_save(path, &all) == 0);
	const char *before = "p1\tAnna\t204\t0\t\n";
	CHECK_STR(slurp(path), before);
	strcpy(all.p[0].name, "Ben");

	if (syscall(SYS_geteuid) != 0) {
		chmod(sub, 0500);
		CHECK(people_save(path, &all) == -1);
		chmod(sub, 0700);
		CHECK_STR(slurp(path), before);
	}
	no_fsync = true;
	CHECK(people_save(path, &all) == -1);
	no_fsync = false;
	CHECK_STR(slurp(path), before);
	strcpy(all.p[0].name, "a,b");   /* never writes what it couldn't read back */
	CHECK(people_save(path, &all) == -1);
	CHECK_STR(slurp(path), before);

	unlink(path);
	CHECK(rmdir(sub) == 0);   /* no temporary file is left behind */
}

static ino_t inode(const char *path)
{
	struct stat st;
	return stat(path, &st) ? 0 : st.st_ino;
}

T(save_reaches_the_folder)
{
	char sub[64], path[80];
	snprintf(sub, sizeof sub, "%s/sync", dir);
	snprintf(path, sizeof path, "%s/people", sub);
	CHECK(mkdir(sub, 0700) == 0);
	struct people all = one("204");
	folder_synced = 0;
	CHECK(people_save(path, &all) == 0);
	CHECK(folder_synced == inode(sub));

	/* not known to be on disk: say so, though the new file is in place */
	strcpy(all.p[0].name, "Ben");
	no_folder_fsync = true;
	CHECK(people_save(path, &all) == -1);
	no_folder_fsync = false;
	CHECK_STR(slurp(path), "p1\tBen\t204\t0\t\n");

	/* a folder that can't be opened is noticed before anything changes */
	if (syscall(SYS_geteuid) != 0) {
		strcpy(all.p[0].name, "Cid");
		chmod(sub, 0300);
		CHECK(people_save(path, &all) == -1);
		chmod(sub, 0700);
		CHECK_STR(slurp(path), "p1\tBen\t204\t0\t\n");
	}

	char here[4096];
	CHECK(getcwd(here, sizeof here) != NULL);
	CHECK(chdir(sub) == 0);
	folder_synced = 0;
	CHECK(people_save("people", &all) == 0);   /* no slash: this folder */
	CHECK(folder_synced == inode(sub));
	CHECK(chdir(here) == 0);

	unlink(path);
	CHECK(rmdir(sub) == 0);
}

/* --- PINs --- */
T(pin_rules)
{
	const char *bad[] = { "", "12345", "90281", "902814902", "123456789", "111111", "00000000",
			      "123456", "654321", "012345", "987654", "12345678", "87654321",
			      "90281a", "90281 ", "-902814" };
	const char *good[] = { "112233", "902814", "9028147", "90281473", "123457", "223456",
			       "654320", "111112", "211111", "789012", "121212" };
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		const char *why = pin_check(bad[i]);
		CHECK(why != NULL);
		if (why && strlen(bad[i]) > 2) CHECK(!strstr(why, bad[i]));
	}
	for (size_t i = 0; i < sizeof good / sizeof *good; i++)
		CHECK(pin_check(good[i]) == NULL);
}

T(pin_round_trip)
{
	struct person p = mk("p1", "Anna", "204"), q = p;
	CHECK(pin_hash(PIN, p.hash) == 0);
	CHECK(pin_hash(PIN, q.hash) == 0);
	CHECK(strlen(p.hash) == 63 && !strncmp(p.hash, "$5$", 3) && p.hash[19] == '$');
	CHECK(!strstr(p.hash, "rounds="));
	CHECK(strcmp(p.hash, q.hash) != 0);   /* a new salt each time */
	CHECK(pin_matches(&p, PIN));
	CHECK(pin_matches(&q, PIN));
	CHECK(!pin_matches(&p, "902815"));
	CHECK(!pin_matches(&p, "90281"));
	CHECK(!pin_matches(&p, "9028140"));
	CHECK(!pin_matches(&p, ""));
	CHECK(!pin_matches(&p, NULL));
	struct people all = one("204");
	strcpy(all.p[0].hash, p.hash);
	CHECK(people_check(&all) == NULL);   /* what we make, we accept */
}

T(pin_stored_hash)
{
	struct person p = mk("p1", "Anna", "204");
	strcpy(p.hash, PIN_HASH);
	CHECK(pin_matches(&p, PIN));
	const int at[] = { 3, 20, 62 };   /* in the salt, the first and last of the hash */
	for (int k = 0; k < 3; k++) {
		int i = at[k];
		strcpy(p.hash, PIN_HASH);
		p.hash[i] = p.hash[i] == 'x' ? 'y' : 'x';
		CHECK(!pin_matches(&p, PIN));
	}
	strcpy(p.hash, PIN_HASH);
	p.hash[62] = '\0';
	CHECK(!pin_matches(&p, PIN));
}

T(pin_only_sha256)
{
	/* Both are 63 long and do match the PIN in libcrypt; neither is ours. */
	const char *settings[] = { "$y$j9T$abcdefghij..", "$5$rounds=1000$abcd", "$1$abcdefgh" };
	for (size_t i = 0; i < 3; i++) {
		struct person p = mk("p1", "Anna", "204");
		const char *h = crypt(PIN, settings[i]);
		CHECK(h && h[0] == '$' && strlen(h) < sizeof p.hash);
		if (i < 2) CHECK(h && strlen(h) == 63);
		snprintf(p.hash, sizeof p.hash, "%s", h ? h : "");
		CHECK(!pin_matches(&p, PIN));
		struct people all = one("204");
		strcpy(all.p[0].hash, p.hash);
		CHECK(people_check(&all) != NULL);
	}
}

/* the right shape under another algorithm's name */
#define OTHER_HASH "$6$Abcdefgh./012345$v4EINN..NlOwQ7XBnHSMlIwAEeGBZyFQSaKHRmfddP7"

T(pin_without_hash_still_hashes)
{
	struct person p = mk("p1", "Anna", "204");
	const char *stored[] = { "", "plaintext", PIN, OTHER_HASH };
	for (size_t i = 0; i < 4; i++) {
		snprintf(p.hash, sizeof p.hash, "%s", stored[i]);
		crypt_calls = 0;
		CHECK(!pin_matches(&p, PIN));
		CHECK(crypt_calls == 1 && !strncmp(crypt_setting, "$5$", 3) && !strstr(crypt_setting, "rounds="));
	}
	crypt_calls = 0;
	CHECK(!pin_matches(NULL, PIN));
	CHECK(crypt_calls == 1);
	struct people all = one("204");
	strcpy(all.p[0].hash, OTHER_HASH);
	CHECK(people_check(&all) != NULL);
}

T(pin_no_random)
{
	char out[64] = "x";
	no_random = true;
	CHECK(pin_hash(PIN, out) == -1);
	no_random = false;
	CHECK_STR(out, "");
}

/* --- wrong tries and locks --- */
T(lock_after_five)
{
	unlink(tries);
	CHECK(tries_left(tries, "p1", 1000) == 0);
	for (int i = 1; i <= 4; i++) {
		CHECK(tries_wrong(tries, "p1", 1000) == i);
		CHECK(tries_left(tries, "p1", 1000) == 0);
	}
	CHECK(tries_wrong(tries, "p1", 1000) == 5);
	CHECK(tries_left(tries, "p1", 1000) == 3600);
	CHECK(tries_left(tries, "p1", 1000 + 3599) == 1);
	CHECK(tries_left(tries, "p1", 1000 + 3600) == 0);
	CHECK(tries_wrong(tries, "p1", 1000 + 3600) == 1);
	struct stat st;
	CHECK(stat(tries, &st) == 0 && (st.st_mode & 07777) == 0600);
	CHECK_STR(slurp(tries), "p1 1 0\n");
}

T(wrong_while_locked)
{
	unlink(tries);
	for (int i = 1; i <= 5; i++) CHECK(tries_wrong(tries, "p1", 1000) == i);
	CHECK(tries_wrong(tries, "p1", 2000) == 6);   /* only one call ever gets 5 */
	CHECK(tries_wrong(tries, "p1", 3000) == 7);
	CHECK(tries_left(tries, "p1", 3000) == 1600);   /* and the lock isn't longer */
	CHECK(tries_wrong(tries, "p1", 4600) == 1);
	put(tries, "p1 1000000 4600\n", 16, 0600);   /* the count stops growing */
	CHECK(tries_wrong(tries, "p1", 1000) == 1000000);
	CHECK(tries_wrong(tries, "p1", 1000) == 1000000);
}

T(right_pin_clears)
{
	unlink(tries);
	CHECK(tries_clear(tries, "p1") == 0);
	for (int i = 1; i <= 4; i++) CHECK(tries_wrong(tries, "p1", 10) == i);
	CHECK(tries_clear(tries, "p1") == 0);
	CHECK(tries_wrong(tries, "p1", 10) == 1);
	for (int i = 2; i <= 5; i++) CHECK(tries_wrong(tries, "p1", 10) == i);
	CHECK(tries_clear(tries, "p1") == 0);   /* unlocks too */
	CHECK(tries_left(tries, "p1", 10) == 0);
}

T(locks_are_separate)
{
	unlink(tries);
	CHECK(tries_wrong(tries, "p2", 10) == 1);
	for (int i = 1; i <= 5; i++) CHECK(tries_wrong(tries, "p1", 10) == i);
	CHECK(tries_left(tries, "p1", 10) == 3600);
	CHECK(tries_left(tries, "p2", 10) == 0);
	CHECK(tries_wrong(tries, "p2", 10) == 2);
	CHECK(tries_clear(tries, "p2") == 0);
	CHECK(tries_left(tries, "p1", 10) == 3600);
}

static void put_tries(const char *text) { put(tries, text, strlen(text), 0600); }

T(lock_too_far_ahead)
{
	const char *far[] = { "p1 5 4601\n", "p1 5 999999999\n", "p1 5 99999999999999999999999\n" };
	for (size_t i = 0; i < 3; i++) {
		put_tries(far[i]);
		CHECK(tries_left(tries, "p1", 1000) == 3600);
		CHECK(tries_left(tries, "p1", 1001) == 3599);   /* it does run out */
		CHECK(tries_left(tries, "p1", 4600) == 0);
		put_tries(far[i]);
		CHECK(tries_wrong(tries, "p1", 1000) == 6);
		CHECK(tries_left(tries, "p1", 4600) == 0);
	}
	/* a lock is a lock whatever the count beside it says, and it runs out too */
	put_tries("p1 4 999999999\n");
	CHECK(tries_left(tries, "p1", 1000) == 3600);
	CHECK(tries_left(tries, "p2", 1000) == 0);   /* nobody else is locked by it */
	CHECK(tries_left(tries, "p1", 4600) == 0);
	put_tries("p1 4 999999999\n");
	CHECK(tries_wrong(tries, "p1", 1000) == 5);
	CHECK(tries_left(tries, "p1", 4600) == 0);
	put_tries("p1 5 4600\n");   /* as far ahead as a real one */
	CHECK(tries_left(tries, "p1", 1000) == 3600);
}

static void all_refuse(void)
{
	CHECK(tries_wrong(tries, "p1", 10) == -1);
	CHECK(tries_left(tries, "p1", 10) == -1);
	CHECK(tries_clear(tries, "p1") == -1);
}

T(tries_damaged)
{
	const char *bad[] = { "junk\n", "p1 1 0", "p1 5 3", "p1 1\n", "p1 1 0 0\n", "p1  1 0\n", "p1 -1 0\n",
			      "p1 0 0\n", "p1 1 -5\n", "p1 5 0\n", "p1 1x 0\n",
			      "p123456789 1 0\n", "p1 1 0\np1 1 0\n", "p2 1 0\n\n", "p1 99999999999 100\n" };
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		put_tries(bad[i]);
		if (tries_left(tries, "p1", 10) != -1) {
			fprintf(stderr, "tries_damaged: case %zu was accepted\n", i);
			t_failures++;
		}
		all_refuse();
		CHECK_STR(slurp(tries), bad[i]);   /* and it is left alone */
	}
}

T(tries_unsafe_file)
{
	unlink(tries);
	CHECK(tries_wrong(tries, "p1", 10) == 1);
	chmod(tries, 0640);
	all_refuse();
	chmod(tries, 0600);
	other_user = true;
	all_refuse();
	other_user = false;
	CHECK(link(tries, other) == 0);
	all_refuse();
	unlink(other);
	CHECK(rename(tries, other) == 0 && symlink(other, tries) == 0);
	all_refuse();
	unlink(tries);
	unlink(other);
	CHECK(symlink(other, tries) == 0);   /* dangling: nothing gets made behind it */
	all_refuse();
	CHECK(access(other, F_OK) != 0);
	unlink(tries);
	CHECK(mkfifo(tries, 0600) == 0);
	all_refuse();
	unlink(tries);

	char path[96];
	snprintf(path, sizeof path, "%s/none/tries", dir);
	CHECK(tries_wrong(path, "p1", 10) == -1);
	CHECK(tries_left(path, "p1", 10) == -1);
	CHECK(tries_clear(path, "p1") == -1);
	if (syscall(SYS_geteuid) != 0) {
		CHECK(tries_wrong(tries, "p1", 10) == 1);
		chmod(tries, 0400);
		all_refuse();
		chmod(tries, 0600);
	}
}

T(tries_removed_while_waiting)
{
	for (int call = 0; call < 3; call++) {
		put_tries("p1 1 0\n");
		int fd = open(tries, O_RDWR | O_CLOEXEC);
		CHECK(fd >= 0 && flock(fd, LOCK_EX) == 0);
		pid_t pid = fork();
		if (pid == 0) {
			close(fd);
			int64_t r = call == 0 ? tries_wrong(tries, "p1", 10) :
				    call == 1 ? tries_left(tries, "p1", 10) : tries_clear(tries, "p1");
			_exit(r == -1 ? 0 : 1);
		}
		int st = -1;
		usleep(300 * 1000);
		CHECK(waitpid(pid, &st, WNOHANG) == 0);
		CHECK(unlink(tries) == 0);   /* what it waits for has no name any more */
		flock(fd, LOCK_UN);
		CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
		close(fd);
	}
}

T(tries_need_a_running_time)
{
	const char *held = "p1 5 3000\n";
	const int64_t bad[] = { 0, -1, INT64_MIN };
	for (int i = 0; i < 3; i++) {
		put_tries(held);
		CHECK(tries_wrong(tries, "p1", bad[i]) == -1);
		CHECK(tries_wrong(tries, "p2", bad[i]) == -1);
		CHECK(tries_left(tries, "p1", bad[i]) == -1);
		CHECK(tries_left(tries, "p2", bad[i]) == -1);
		CHECK_STR(slurp(tries), held);   /* the lock is as it was */
	}
	CHECK(tries_left(tries, "p1", 1) == 2999);
}

T(tries_interrupted_lock)
{
	unlink(tries);
	flock_interrupts = 3;
	CHECK(tries_wrong(tries, "p1", 10) == 1);
	CHECK(flock_interrupts == 0);
}

T(tries_cannot_be_written)
{
	put_tries("p1 5 999999999\n");
	no_truncate = true;
	CHECK(tries_left(tries, "p1", 1000) == -1);   /* the cut lock can't be kept */
	CHECK(tries_wrong(tries, "p2", 1000) == -1);
	CHECK(tries_clear(tries, "p1") == -1);
	no_truncate = false;
}

T(no_room_reads_as_locked)
{
	/* a try that can't be counted must not be offered */
	const char *held[] = { NULL, "", "p2 1 0\n" };
	for (int i = 0; i < 3; i++) {
		unlink(tries);
		if (held[i]) put_tries(held[i]);
		no_space = true;
		CHECK(tries_left(tries, "p1", 10) == -1);
		CHECK(tries_clear(tries, "p2") == 0);   /* unlocking needs no room */
		no_space = false;
		CHECK(tries_left(tries, "p1", 10) == 0);
		CHECK_STR(slurp(tries), "");   /* the reservation adds nothing to the file */
	}
}

T(tries_full)
{
	unlink(tries);
	char id[9];
	for (int i = 0; i < 64; i++) {
		snprintf(id, sizeof id, "p%u", (unsigned)i % 100);
		CHECK(tries_wrong(tries, id, 10) == 1);
	}
	CHECK(tries_wrong(tries, "new", 10) == -1);   /* no room: locked, not forgotten */
	CHECK(tries_wrong(tries, "p0", 10) == 2);
	CHECK(tries_left(tries, "new", 10) == -1);   /* so it isn't offered a try either */
	CHECK(tries_left(tries, "p0", 10) == 0);     /* one that has its place still is */
	CHECK(tries_clear(tries, "p1") == 0);
	CHECK(tries_left(tries, "new", 10) == 0);
}

T(tries_bad_id)
{
	unlink(tries);
	const char *bad[] = { "", "p 1", "p1\np2", "p123456789" };
	for (size_t i = 0; i < 4; i++) {
		CHECK(tries_wrong(tries, bad[i], 10) == -1);
		CHECK(tries_left(tries, bad[i], 10) == -1);
		CHECK(tries_clear(tries, bad[i]) == -1);
	}
}

T(tries_wait_for_the_lock)
{
	unlink(tries);
	put_tries("");
	int fd = open(tries, O_RDWR | O_CLOEXEC);
	CHECK(fd >= 0 && flock(fd, LOCK_EX) == 0);
	pid_t pid = fork();
	if (pid == 0) {
		close(fd);   /* or the child would share our lock */
		_exit(tries_wrong(tries, "p1", 10) == 1 ? 0 : 1);
	}
	int st = -1;
	usleep(300 * 1000);
	CHECK(waitpid(pid, &st, WNOHANG) == 0);
	CHECK_STR(slurp(tries), "");
	flock(fd, LOCK_UN);
	CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
	CHECK_STR(slurp(tries), "p1 1 0\n");
	close(fd);
}

/* A save replaces the file; a reader that opened the old one looks again. */
T(load_while_saving)
{
	struct people all = { 0 }, got;
	int status = -1, loads = 0, bad = 0;

	all.n = 1;
	strcpy(all.p[0].id, "p1");
	strcpy(all.p[0].name, "Anna");
	unlink(file);
	CHECK(people_save(file, &all) == 0);
	/* shared with the child: both get their share, however they are run */
	struct { volatile int done, stop; } *both = mmap(NULL, sizeof *both, PROT_READ | PROT_WRITE,
							 MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(both != MAP_FAILED);
	pid_t pid = fork(), gone = 0;
	if (!pid) {
		/* ends by itself if this program is killed */
		while (!both->stop && both->done < 200000) {
			if (people_save(file, &all))
				_exit(1);
			both->done++;
		}
		_exit(0);
	}
	while ((both->done < 1000 || loads < 1000) && !(gone = waitpid(pid, &status, WNOHANG))) {
		bad += people_load(file, &got) != 0;
		loads++;
	}
	both->stop = 1;
	if (!gone)
		waitpid(pid, &status, 0);
	CHECK(status == 0);
	CHECK(both->done >= 1000);
	CHECK(bad == 0);
	munmap((void *)both, sizeof *both);
}

int main(void)
{
	if (!mkdtemp(dir)) return 1;
	snprintf(file, sizeof file, "%s/people", dir);
	snprintf(other, sizeof other, "%s/other", dir);
	snprintf(tries, sizeof tries, "%s/tries", dir);

	RUN(caller_forms);
	RUN(caller_length_edges);
	RUN(caller_odd);
	RUN(by_id);
	RUN(phone_taken);
	RUN(phone_rules);
	RUN(name_and_id_rules);
	RUN(save_and_load);
	RUN(eight_people);
	RUN(file_rights);
	RUN(damaged_file);
	RUN(save_is_whole);
	RUN(save_reaches_the_folder);
	RUN(load_while_saving);
	RUN(pin_rules);
	RUN(pin_round_trip);
	RUN(pin_stored_hash);
	RUN(pin_only_sha256);
	RUN(pin_without_hash_still_hashes);
	RUN(pin_no_random);
	RUN(lock_after_five);
	RUN(wrong_while_locked);
	RUN(right_pin_clears);
	RUN(locks_are_separate);
	RUN(lock_too_far_ahead);
	RUN(tries_damaged);
	RUN(tries_unsafe_file);
	RUN(tries_removed_while_waiting);
	RUN(tries_need_a_running_time);
	RUN(tries_interrupted_lock);
	RUN(tries_cannot_be_written);
	RUN(no_room_reads_as_locked);
	RUN(tries_full);
	RUN(tries_bad_id);
	RUN(tries_wait_for_the_lock);

	unlink(file);
	unlink(other);
	unlink(tries);
	rmdir(dir);
	return t_exit();
}
