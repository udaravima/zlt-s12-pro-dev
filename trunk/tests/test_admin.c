/* What the Python test can't reach: that the input holding the PIN is wiped on
 * every way out, what is said when only the folder's fsync fails, and a second
 * that passes while the ready file is read. */
#include "t.h"
#include "admin.h"
#include "people.h"
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *input_buf;	/* where standard input was read to */
static size_t input_len;
static bool wiped, no_file_fsync, no_folder_fsync;
static long running;		/* the running time, 0 = the real one */
static bool second_passes;	/* with the next read() */

/* _FORTIFY_SOURCE turns some calls of read() and explicit_bzero() into these */
ssize_t __read_chk(int fd, void *buf, size_t n, size_t room);
void __explicit_bzero_chk(void *p, size_t n, size_t room);

ssize_t read(int fd, void *buf, size_t n)
{
	ssize_t got = syscall(SYS_read, fd, buf, n);
	running += second_passes;
	second_passes = false;
	if (fd == 0 && got > 0) {
		if (!input_len)
			input_buf = buf;
		input_len += (size_t)got;
		wiped = false;
	}
	return got;
}

void explicit_bzero(void *p, size_t n)
{
	volatile char *c = p;
	if (input_len && (char *)p <= input_buf && (char *)p + n >= input_buf + input_len)
		wiped = true;
	while (n--)
		*c++ = 0;
}

ssize_t __read_chk(int fd, void *buf, size_t n, size_t room)
{
	(void)room;
	return read(fd, buf, n);
}

void __explicit_bzero_chk(void *p, size_t n, size_t room)
{
	(void)room;
	explicit_bzero(p, n);
}

int fsync(int fd)
{
	struct stat st;
	if (!fstat(fd, &st) && (S_ISDIR(st.st_mode) ? no_folder_fsync : no_file_fsync))
		return -1;
	return (int)syscall(SYS_fsync, fd);
}

int clock_gettime(clockid_t id, struct timespec *ts)
{
	if (id != CLOCK_BOOTTIME || !running)
		return (int)syscall(SYS_clock_gettime, id, ts);
	*ts = (struct timespec){ .tv_sec = running };
	return 0;
}

static char dir[] = "/tmp/test_admin_XXXXXX";
static char people[64], said[64];
static char out[512];

/* `admin set` with this on standard input; its exit code, the line in out */
static int set(const char *input)
{
	char *argv[] = { "housecall", "admin", "set", NULL };
	int in[2];
	int old_in = dup(0), old_out = dup(1);
	int fd = open(said, O_RDWR | O_CREAT | O_TRUNC, 0600);

	if (pipe(in) || write(in[1], input, strlen(input)) != (ssize_t)strlen(input))
		return -99;
	close(in[1]);
	fflush(stdout);
	dup2(in[0], 0);
	dup2(fd, 1);
	input_buf = NULL;
	input_len = 0;
	wiped = false;
	int rc = admin_main(3, argv);
	fflush(stdout);
	dup2(old_in, 0);
	dup2(old_out, 1);
	close(old_in);
	close(old_out);
	close(in[0]);
	ssize_t n = pread(fd, out, sizeof out - 1, 0);
	out[n < 0 ? 0 : n] = '\0';
	close(fd);
	return rc;
}

#define ANNA "id=\nname=Anna\nphones=0700000001\nrestart=1\npin=73920518\n"

T(input_wiped_on_every_way_out)
{
	const char *inputs[] = {
		ANNA,						/* saved */
		ANNA,						/* the name is taken */
		"pin=73920518\n",				/* lines missing */
		"pin 73920518\n",				/* not understood */
		"pin=73920518\npin=73920518\n",			/* twice */
		"other=73920518\n",
		"pin=73920518",					/* cut off */
		"id=\nname=Ben\nphones=\nrestart=2\npin=73920518\n",
		"id=nobody\nname=Ben\nphones=\nrestart=0\npin=73920518\n",
		"id=\nname=Ben\nphones=\nrestart=0\npin=12345678\n",
	};
	unlink(people);
	for (size_t i = 0; i < sizeof inputs / sizeof *inputs; i++) {
		int rc = set(inputs[i]);
		CHECK(rc == (i ? 1 : 0));
		CHECK(input_len == strlen(inputs[i]));
		CHECK(wiped);
		CHECK(!strstr(out, "7392"));
	}
}

T(folder_sync_failure_is_said_as_it_is)
{
	struct people all;
	unlink(people);
	no_folder_fsync = true;
	CHECK(set(ANNA) == 1);
	no_folder_fsync = false;
	CHECK_STR(out, "Saved, but it may be lost if the power fails now.\n");
	CHECK(!people_load(people, &all) && all.n == 1);
}

T(failed_save_is_not_saved)
{
	struct people all;
	unlink(people);
	no_file_fsync = true;
	CHECK(set(ANNA) == 1);
	no_file_fsync = false;
	CHECK_STR(out, "Not saved: the list of people could not be written.\n");
	CHECK(people_load(people, &all) == 1);
}

/* the service renews the file just as door asks: that is no file from the future */
T(renewed_while_it_is_read)
{
	struct hc_paths p;
	char line[48];
	int up[2];
	CHECK(!hc_paths_fill(&p) && !hc_run_make(&p) && !pipe(up));
	pid_t service = fork();
	if (!service) {
		prctl(PR_SET_NAME, "housecall");
		_exit(write(up[1], "", 1) == 1 ? pause() : 1);
	}
	CHECK(read(up[0], line, 1) == 1);
	FILE *f = fopen(p.ready, "w");
	fprintf(f, "%ld 1001 2\n", (long)service);
	fclose(f);
	running = 1001;
	CHECK(hc_ready_places(&p) == 2);
	running = 1000;
	second_passes = true;
	CHECK(hc_ready_places(&p) == 2);
	CHECK(running == 1001);
	running = 1000;
	CHECK(hc_ready_places(&p) == -1);	/* really from the future */
	running = 0;
	kill(service, SIGKILL);
	waitpid(service, NULL, 0);
	close(up[0]);
	close(up[1]);
}

int main(void)
{
	char path[64];
	if (!mkdtemp(dir))
		return 1;
	/* nothing may reach this PC's own files or programs */
	const char *set_to[][2] = {
		{ "HOUSECALL_PEOPLE", "people" }, { "HOUSECALL_CONF", "conf" },
		{ "HOUSECALL_RUN", "run" }, { "HOUSECALL_HISTORY", "house.csv" },
		{ "HOUSECALL_UPTIME", "uptime" },
	};
	for (size_t i = 0; i < sizeof set_to / sizeof *set_to; i++) {
		snprintf(path, sizeof path, "%s/%s", dir, set_to[i][1]);
		if (setenv(set_to[i][0], path, 1))
			return 1;
	}
	if (setenv("HOUSECALL_UCI", "/bin/true", 1) || setenv("HOUSECALL_INIT", "/bin/true", 1))
		return 1;
	snprintf(people, sizeof people, "%s/people", dir);
	snprintf(said, sizeof said, "%s/said", dir);
	snprintf(path, sizeof path, "%s/uptime", dir);
	FILE *f = fopen(path, "w");
	fputs("1000.00 1000.00\n", f);
	fclose(f);
	RUN(input_wiped_on_every_way_out);
	RUN(folder_sync_failure_is_said_as_it_is);
	RUN(failed_save_is_not_saved);
	RUN(renewed_while_it_is_read);
	const char *made[] = { "people", "said", "uptime", "run/tries", "run/admin.lock", "run/ready", "run" };
	for (size_t i = 0; i < sizeof made / sizeof *made; i++) {
		snprintf(path, sizeof path, "%s/%s", dir, made[i]);
		remove(path);
	}
	rmdir(dir);
	return t_exit();
}
