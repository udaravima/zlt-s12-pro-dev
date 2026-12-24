#include "t.h"
#include "history.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define KB256 (256 * 1024)	/* "over 256 kB it is cut to its newest 1000 whole lines" */

static char dir[] = "/tmp/test_history_XXXXXX";
static char file[64], other[64];

static struct hist_row row(const char *what)
{
	struct hist_row r = { "2026-12-24 10:15:00", "ok", "Anna", "0700000001", "", "ok" };
	snprintf(r.what, sizeof r.what, "%s", what);
	return r;
}

static off_t size_of(const char *path)
{
	struct stat st;
	return stat(path, &st) ? -1 : st.st_size;
}

static void put(const char *path, const char *text)
{
	FILE *f = fopen(path, "a");
	fputs(text, f);
	fclose(f);
}

/* lines in the file that are exactly a row of row(), by their what */
static int count_rows(const char *path, const char *what)
{
	char line[256], want[128];
	int n = 0;
	FILE *f = fopen(path, "r");
	snprintf(want, sizeof want, "2026-12-24 10:15:00,ok,Anna,0700000001,%s,ok\n", what);
	while (f && fgets(line, sizeof line, f))
		n += !strcmp(line, want);
	if (f) fclose(f);
	return n;
}

static int count_lines(const char *path)
{
	int n = 0, ch;
	FILE *f = fopen(path, "r");
	while (f && (ch = getc(f)) != EOF)
		n += ch == '\n';
	if (f) fclose(f);
	return n;
}

T(row_round_trip)
{
	struct hist_row in = row("restart"), second = row("status"), out[3];
	unlink(file);
	CHECK(history_last(file, out, 3) == 0);
	CHECK(history_add(file, &in) == 0);
	CHECK(history_add(file, &second) == 0);
	CHECK(count_lines(file) == 2);		/* no header line */
	CHECK(count_rows(file, "restart") == 1);
	CHECK(history_last(file, out, 3) == 2);
	CHECK_STR(out[0].what, "status");	/* newest first */
	CHECK_STR(out[1].time, "2026-12-24 10:15:00");
	CHECK_STR(out[1].clock, "ok");
	CHECK_STR(out[1].person, "Anna");
	CHECK_STR(out[1].phone, "0700000001");
	CHECK_STR(out[1].what, "restart");
	CHECK_STR(out[1].result, "ok");
	CHECK(history_last(file, out, 1) == 1);
	CHECK_STR(out[0].what, "status");
	CHECK(history_last(file, out, 0) == 0);
	/* empty fields: a call from nobody we know has no person */
	in.person[0] = in.phone[0] = '\0';
	CHECK(history_add(file, &in) == 0);
	CHECK(history_last(file, out, 1) == 1);
	CHECK_STR(out[0].person, "");
	CHECK_STR(out[0].result, "ok");
}

T(odd_field_refused)
{
	const char *odd[] = { "a,b", "a\"b", "a\nb", "a\rb", "a\tb", "a\001b", "a\177b", "a\200b" };
	unlink(file);
	for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) {
		struct hist_row r = row("status");
		strcpy(r.person, odd[i]);
		CHECK(history_add(file, &r) == -1);
	}
	for (int f = 0; f < 6; f++) {		/* every column is looked at */
		struct hist_row r = row("status");
		char *field[] = { r.time, r.clock, r.person, r.phone, r.what, r.result };
		field[f][0] = ',';
		CHECK(history_add(file, &r) == -1);
	}
	struct hist_row r = row("status");
	memset(r.person, 'a', sizeof r.person);	/* no end */
	CHECK(history_add(file, &r) == -1);
	CHECK(size_of(file) == -1);
}

/* Fill the file with whole lines of row("old") until it has exactly n bytes;
 * the last line is longer to make up the rest. */
static void fill_to(size_t n)
{
	static const char line[] = "2026-12-24 10:15:00,ok,Anna,0700000001,old,ok\n";
	size_t len = sizeof line - 1;
	FILE *f = fopen(file, "w");
	chmod(file, 0600);
	while (n >= 2 * len) {
		fputs(line, f);
		n -= len;
	}
	for (size_t i = 1; i < n; i++)
		putc('x', f);
	putc('\n', f);
	fclose(f);
}

T(cut_to_1000_whole_lines)
{
	struct hist_row r = row("status"), out[2];
	size_t len = strlen("2026-12-24 10:15:00,ok,Anna,0700000001,status,ok\n");
	struct stat before, after;

	fill_to(KB256 - len);
	int lines = count_lines(file);
	CHECK(history_add(file, &r) == 0);	/* 256 kB: not over */
	CHECK(size_of(file) == KB256);
	CHECK(count_lines(file) == lines + 1);
	stat(file, &before);
	CHECK(history_add(file, &r) == 0);
	CHECK(count_lines(file) == 1000);
	CHECK(count_rows(file, "status") == 2);
	/* all whole: the long filler line is the only other one */
	CHECK(count_rows(file, "old") == 997);
	CHECK(history_last(file, out, 2) == 2);
	CHECK_STR(out[0].what, "status");
	stat(file, &after);
	CHECK((after.st_mode & 07777) == 0600);
	CHECK(before.st_ino != after.st_ino);	/* a new file, then rename */
}

T(mode_0600)
{
	struct hist_row r = row("status");
	struct stat st;
	mode_t old = umask(0);
	unlink(file);
	CHECK(history_add(file, &r) == 0);
	CHECK(!stat(file, &st) && (st.st_mode & 07777) == 0600);
	chmod(file, 0644);
	CHECK(history_add(file, &r) == 0);
	CHECK(!stat(file, &st) && (st.st_mode & 07777) == 0600);
	umask(old);
}

T(unsafe_file_refused)
{
	struct hist_row r = row("status"), out[2];
	unlink(file);
	unlink(other);
	CHECK(history_add(other, &r) == 0);
	off_t n = size_of(other);
	CHECK(!symlink(other, file));
	CHECK(history_add(file, &r) == -1);
	CHECK(history_last(file, out, 2) == 0);
	unlink(file);
	struct stat st;
	unlink(other);
	CHECK(!symlink(other, file));		/* nowhere yet: nothing is made there */
	CHECK(history_add(file, &r) == -1);
	CHECK(stat(other, &st) == -1);
	unlink(file);
	CHECK(history_add(other, &r) == 0);
	CHECK(!link(other, file));		/* a second name */
	CHECK(history_add(file, &r) == -1);
	CHECK(size_of(other) == n);
	unlink(file);
	CHECK(!mkfifo(file, 0600));
	alarm(5);				/* must not hang on the pipe */
	CHECK(history_add(file, &r) == -1);
	CHECK(history_last(file, out, 2) == 0);
	alarm(0);
	unlink(file);
}

T(clock_unset_kept)
{
	struct hist_row r = row("status"), out[1];
	strcpy(r.clock, "unset");
	unlink(file);
	CHECK(history_add(file, &r) == 0);
	CHECK(history_last(file, out, 1) == 1);
	CHECK_STR(out[0].clock, "unset");
}

T(damaged_line_skipped)
{
	struct hist_row out[10], r = row("status");
	unlink(file);
	r = row("first");
	CHECK(history_add(file, &r) == 0);
	put(file, "not a row\n\n,,,,\n,,,,,,\n"
		  "2026-12-24 10:15:00,ok,An\"na,1,what,ok\n"
		  "2026-12-24 10:15:00,ok,a name that is far too long for it,1,what,ok\n"
		  "2026-12-24 10:15:00,ok,Anna,1,what,ok\r\n");
	r = row("second");
	CHECK(history_add(file, &r) == 0);
	put(file, "2026-12-24 10:15:00,ok,Anna,1,torn,o");	/* a power cut */
	CHECK(history_last(file, out, 10) == 2);
	CHECK_STR(out[0].what, "second");
	CHECK_STR(out[1].what, "first");
	/* the next row must not be glued to the torn one */
	r = row("third");
	CHECK(history_add(file, &r) == 0);
	CHECK(history_last(file, out, 10) >= 1);
	CHECK_STR(out[0].what, "third");
	CHECK(count_rows(file, "third") == 1);
}

T(no_folder_no_file)
{
	struct hist_row r = row("status"), out[1];
	char path[128], folder[96];
	struct stat st;
	snprintf(folder, sizeof folder, "%s/stick", dir);
	snprintf(path, sizeof path, "%s/house.csv", folder);
	CHECK(history_add(path, &r) == -1);
	CHECK(stat(folder, &st) == -1);		/* not made */
	CHECK(history_last(path, out, 1) == 0);
	CHECK(!mkdir(folder, 0500));		/* read-only */
	if (getuid())
		CHECK(history_add(path, &r) == -1);
	CHECK(stat(path, &st) == -1);
	rmdir(folder);
}

/* A write that stops half way must leave no half line. */
T(half_written_line_taken_back)
{
	struct hist_row r = row("status");
	unlink(file);
	CHECK(history_add(file, &r) == 0);
	off_t n = size_of(file);
	pid_t pid = fork();
	if (!pid) {
		struct rlimit lim = { (rlim_t)n + 10, (rlim_t)n + 10 };
		signal(SIGXFSZ, SIG_IGN);
		setrlimit(RLIMIT_FSIZE, &lim);
		_exit(history_add(file, &r) == -1 ? 0 : 1);
	}
	int status = -1;
	waitpid(pid, &status, 0);
	CHECK(status == 0);
	CHECK(size_of(file) == n);
}

static pid_t writer(const char *what, int n)
{
	pid_t pid = fork();
	if (!pid) {
		struct hist_row r = row(what);
		int bad = 0;
		for (int i = 0; i < n; i++)
			bad |= history_add(file, &r);
		_exit(bad ? 1 : 0);
	}
	return pid;
}

static void two(int n)
{
	pid_t a = writer("one", n), b = writer("two", n);
	int status = -1;
	waitpid(a, &status, 0);
	CHECK(status == 0);
	waitpid(b, &status, 0);
	CHECK(status == 0);
}

T(two_writers)
{
	unlink(file);
	two(200);
	CHECK(count_lines(file) == 400);
	CHECK(count_rows(file, "one") == 200);
	CHECK(count_rows(file, "two") == 200);
}

/* The same while the file gets cut: no new row may go with the old file. */
T(two_writers_across_a_cut)
{
	for (int round = 0; round < 3; round++) {
		fill_to(KB256 - 2000);
		two(200);
		CHECK(count_rows(file, "one") == 200);
		CHECK(count_rows(file, "two") == 200);
	}
}

/* A writer waits for the lock, and when the file was replaced meanwhile it
 * writes to the new one. */
T(waits_and_follows_the_new_file)
{
	struct hist_row r = row("status");
	unlink(file);
	CHECK(history_add(file, &r) == 0);
	int fd = open(file, O_RDONLY);
	CHECK(!flock(fd, LOCK_EX));
	pid_t pid = writer("late", 1);
	usleep(300000);
	int status = -1;
	CHECK(waitpid(pid, &status, WNOHANG) == 0);	/* waiting */
	CHECK(count_lines(file) == 1);
	unlink(other);
	put(other, "");
	chmod(other, 0600);
	CHECK(!rename(other, file));
	flock(fd, LOCK_UN);	/* the child has this descriptor too: close() isn't enough */
	close(fd);
	waitpid(pid, &status, 0);
	CHECK(status == 0);
	CHECK(count_rows(file, "late") == 1);
}

/* A cut replaces the file; a reader that opened the old one looks again. */
T(read_while_the_file_is_replaced)
{
	struct hist_row r = row("status"), out[1];
	int status = -1, loads = 0, bad = 0;

	unlink(file);
	CHECK(history_add(file, &r) == 0);
	/* shared with the child: both get their share, however they are run */
	struct { volatile int done, stop; } *both = mmap(NULL, sizeof *both, PROT_READ | PROT_WRITE,
							 MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(both != MAP_FAILED);
	pid_t pid = fork(), gone = 0;
	if (!pid) {
		/* ends by itself if this program is killed */
		while (!both->stop && both->done < 200000) {
			unlink(other);
			if (history_add(other, &r) || rename(other, file))
				_exit(1);
			both->done++;
		}
		_exit(0);
	}
	while ((both->done < 1000 || loads < 1000) && !(gone = waitpid(pid, &status, WNOHANG))) {
		bad += history_last(file, out, 1) != 1;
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
	if (!mkdtemp(dir))
		return 1;
	snprintf(file, sizeof file, "%s/house.csv", dir);
	snprintf(other, sizeof other, "%s/other", dir);
	RUN(row_round_trip);
	RUN(odd_field_refused);
	RUN(cut_to_1000_whole_lines);
	RUN(mode_0600);
	RUN(unsafe_file_refused);
	RUN(clock_unset_kept);
	RUN(damaged_line_skipped);
	RUN(no_folder_no_file);
	RUN(half_written_line_taken_back);
	RUN(two_writers);
	RUN(two_writers_across_a_cut);
	RUN(waits_and_follows_the_new_file);
	RUN(read_while_the_file_is_replaced);
	unlink(file);
	unlink(other);
	rmdir(dir);
	return t_exit();
}
