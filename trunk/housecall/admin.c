/* The commands for the web page and for Asterisk; see admin.h. Run as root,
 * except door. Nothing here may quote what came in: it can hold a PIN. */
#define _GNU_SOURCE	/* explicit_bzero */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "admin.h"
#include "caller.h"
#include "fileio.h"
#include "history.h"
#include "people.h"
#include "rules.h"

#define DIGITS		"0123456789"
#define NUMBER		"880"
#define SET_MAX		1024
#define SHOWN_ROWS	20
#define DOOR_S		2

/* How a change went: whether it is in place, and the line if it failed. */
struct outcome { bool changed; char line[128]; };

/* --- what the service shares --- */

static const char *env_or(const char *name, const char *def)
{
	const char *v = getenv(name);
	return v && *v ? v : def;
}

static bool in_run(char out[HC_PATH], const struct hc_paths *p, const char *name)
{
	return (size_t)snprintf(out, HC_PATH, "%s/%s", p->run, name) < HC_PATH;
}

int hc_paths_fill(struct hc_paths *p)
{
	p->people = env_or("HOUSECALL_PEOPLE", "/etc/housecall/people");
	p->conf = env_or("HOUSECALL_CONF", "/etc/config/mobiletrunk");
	p->run = env_or("HOUSECALL_RUN", "/var/run/housecall");
	p->history = env_or("HOUSECALL_HISTORY", "/srv/log/mobiletrunk/house.csv");
	p->uptime = env_or("HOUSECALL_UPTIME", "/proc/uptime");
	p->uci = env_or("HOUSECALL_UCI", "/sbin/uci");
	p->init = env_or("HOUSECALL_INIT", "/etc/init.d/housecall");
	p->voice = env_or("HOUSECALL_VOICE", "/usr/share/housecall");
	p->modem_restart = env_or("HOUSECALL_MR", "/usr/sbin/modem-restart");
	p->notify = env_or("HOUSECALL_NOTIFY", "/usr/sbin/house-notify");
	p->facts.state_dir = env_or("HOUSECALL_STATE", "/root/spool/housemsg/state");
	p->facts.mr_result = env_or("HOUSECALL_MRRESULT", "/var/run/modem-recovery/last-result");
	p->facts.own_result = p->last_restart;
	p->facts.uptime = p->uptime;
	p->facts.boot_id = env_or("HOUSECALL_BOOTID", "/proc/sys/kernel/random/boot_id");
	return in_run(p->ready, p, "ready") && in_run(p->clock_set, p, "clock-set") &&
	       in_run(p->tries, p, "tries") && in_run(p->admin_lock, p, "admin.lock") &&
	       in_run(p->last_restart, p, "last-restart") ? 0 : -1;
}

int hc_run_make(const struct hc_paths *p)
{
	struct stat st;

	if (!mkdir(p->run, 0755))
		return chmod(p->run, 0755);	/* whatever the umask is */
	return errno == EEXIST && !stat(p->run, &st) && S_ISDIR(st.st_mode) ? 0 : -1;
}

int64_t hc_uptime(const struct hc_paths *p)
{
	char text[64];

	/* "12345.67 23456.78": whole seconds of the first */
	if (hc_read_short(p->uptime, text, sizeof text) < 0)
		return 0;
	size_t n = strspn(text, DIGITS);
	return n && n < 16 && (text[n] == '.' || text[n] == ' ') ? strtoll(text, NULL, 10) : 0;
}

int hc_boot_id(const struct hc_paths *p, char *out, size_t cap)
{
	int n = hc_read_short(p->facts.boot_id, out, cap);

	if (n < 2 || out[n - 1] != '\n')
		return -1;
	out[n - 1] = '\0';
	return 0;
}

/* Not hc_uptime(): that is a file, and tests set it. Goes on while the PC of a
 * test sleeps, so what was written before is old then. */
static long running_s(void)
{
	struct timespec ts;

	return clock_gettime(CLOCK_BOOTTIME, &ts) ? -1 : (long)ts.tv_sec;
}

int hc_ready_put(const struct hc_paths *p, int places)
{
	char text[48];

	snprintf(text, sizeof text, "%ld %ld %d\n", (long)getpid(), running_s(), places);
	return hc_put_file(p->ready, 0644, text);
}

/* Three numbers of at most 9 digits, one space between them, and nothing else. */
static bool ready_read(const char *path, long v[3])
{
	char text[48];
	int n = hc_read_short(path, text, sizeof text);
	const char *s = text;

	for (int i = 0; n > 0 && i < 3; i++) {
		size_t digits = strspn(s, DIGITS);

		if (digits < 1 || digits > 9 || s[digits] != (i < 2 ? ' ' : '\n'))
			return false;
		v[i] = strtol(s, NULL, 10);
		s += digits + 1;
	}
	return n > 0 && s == text + n;
}

/* A live process that is called housecall, but not this one: door and admin
 * have that name too. */
static bool service_lives(long pid)
{
	char path[32], comm[32], stat[1024];

	if (pid <= 0 || pid == getpid())
		return false;
	/* comm, not exe: user asterisk may not look at root's exe */
	snprintf(path, sizeof path, "/proc/%ld/comm", pid);
	if (hc_read_short(path, comm, sizeof comm) <= 0 || strcmp(comm, "housecall\n"))
		return false;
	/* a dead process keeps its name until it is reaped. "pid (name) state ...",
	 * and the name may hold anything */
	snprintf(path, sizeof path, "/proc/%ld/stat", pid);
	if (hc_read_short(path, stat, sizeof stat) <= 0)
		return false;
	const char *end = strrchr(stat, ')');
	return end && end[1] == ' ' && end[2] && !strchr("ZX", end[2]);
}

int hc_ready_places(const struct hc_paths *p)
{
	long v[3], now;

	if (!ready_read(p->ready, v))
		return -1;
	now = running_s();	/* after the file: it may have been renewed just now */
	if (v[1] > now || now - v[1] > HC_READY_S || !service_lives(v[0]))
		return -1;
	return (int)v[2];
}

pid_t hc_start(char *const argv[])
{
	pid_t pid = fork();

	if (pid)
		return pid;
	/* Both outlive execv(). A script whose `kill` or `wait` waits for a
	 * blocked signal would hang for ever. */
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	setsid();
	int null = open("/dev/null", O_RDWR);
	if (null < 0 || dup2(null, 0) < 0 || dup2(null, 1) < 0 || dup2(null, 2) < 0)
		_exit(127);
	if (null > 2)
		close(null);
	execv(argv[0], argv);
	_exit(127);
}

/* --- door --- */

/* Asterisk waits for door without a limit, and the caller hears it ring. Ended
 * by this it has said nothing, and 880 rings the house phone. A signal's
 * setting and mask come from whoever started us. */
static void door_limit(void)
{
	sigset_t s;

	signal(SIGALRM, SIG_DFL);
	sigemptyset(&s);
	sigaddset(&s, SIGALRM);
	sigprocmask(SIG_UNBLOCK, &s, NULL);
	alarm(DOOR_S);
}

int door_main(int argc, char **argv)
{
	struct hc_paths p;
	struct caller c = { 0 };
	char id[37];

	door_limit();
	if (argc != 4 || hc_paths_fill(&p))
		return 0;
	const char *num = argv[3];
	if (*num == '+')
		num++;
	if (strlen(num) >= sizeof c.num)	/* cut short it would be another number */
		return 0;
	strcpy(c.num, num);
	c.kind = strcmp(argv[2], "Local") ? CALLER_INSIDE : CALLER_SIM;
	if (!caller_to_uuid(&c, id) && hc_ready_places(&p) > 0)
		puts(id);
	return 0;
}

/* --- admin get --- */

static void json_string(const char *s)
{
	putchar('"');
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (c == '"' || c == '\\')
			printf("\\%c", c);
		else if (c < ' ' || c > '~')
			printf("\\u%04x", c);
		else
			putchar(c);
	}
	putchar('"');
}

static void json_pair(const char *before, const char *value)
{
	fputs(before, stdout);
	json_string(value);
}

static int admin_get(const struct hc_paths *p)
{
	static struct hist_row rows[SHOWN_ROWS];
	struct people all;
	struct mt_conf conf;

	if (people_load(p->people, &all) < 0) {
		puts("The list of people is damaged or not safe to use.");
		return 1;
	}
	hc_run_make(p);		/* without it everybody would look locked */
	conf_load(p->conf, &conf);
	int64_t up = hc_uptime(p);

	printf("{\"on\":%s,\"ready\":%s,\"number\":\"" NUMBER "\",\"clock\":\"%s\",\"people\":[",
	       conf.house_menu ? "true" : "false", hc_ready_places(p) >= 0 ? "true" : "false",
	       access(p->clock_set, F_OK) ? "unset" : "ok");
	for (int i = 0; i < all.n; i++) {
		const struct person *who = &all.p[i];

		json_pair(i ? ",{\"id\":" : "{\"id\":", who->id);
		json_pair(",\"name\":", who->name);
		fputs(",\"phones\":[", stdout);
		for (int j = 0; j < who->nphones; j++)
			json_pair(j ? "," : "", who->phone[j]);
		printf("],\"may_restart\":%s,\"pin_set\":%s,\"locked_s\":%lld}",
		       who->may_restart ? "true" : "false", who->hash[0] ? "true" : "false",
		       (long long)tries_left(p->tries, who->id, up));
	}
	fputs("],\"history\":[", stdout);
	int n = history_last(p->history, rows, SHOWN_ROWS);
	for (int i = 0; i < n; i++) {
		json_pair(i ? ",{\"time\":" : "{\"time\":", rows[i].time);
		json_pair(",\"clock\":", rows[i].clock);
		json_pair(",\"person\":", rows[i].person);
		json_pair(",\"phone\":", rows[i].phone);
		json_pair(",\"what\":", rows[i].what);
		json_pair(",\"result\":", rows[i].result);
		putchar('}');
	}
	puts("]}");
	return fflush(stdout) || ferror(stdout) ? 1 : 0;
}

/* --- changes --- */

/* The first line of a failure is the one that is kept. */
static void say(struct outcome *o, const char *line)
{
	if (!o->line[0])
		snprintf(o->line, sizeof o->line, "%s", line);
}

/* A text of people_check() or pin_check() as a sentence. */
static void say_why(struct outcome *o, const char *why)
{
	if (!o->line[0])
		snprintf(o->line, sizeof o->line, "%c%s.", toupper((unsigned char)why[0]), why + 1);
}

/* The lock that every change holds; close() gives it back. */
static int admin_lock(const struct hc_paths *p, struct outcome *o)
{
	int fd = -1, r = -1;

	if (!hc_run_make(p))
		fd = open(p->admin_lock, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
	if (fd >= 0)
		do
			r = flock(fd, LOCK_EX);
		while (r && errno == EINTR);
	if (!r)
		return fd;
	if (fd >= 0)
		close(fd);
	say(o, "Not saved: the folder for running files can't be used.");
	return -1;
}

/* The list as it is, to be changed. 0, or -1 with the line said. */
static int list_load(const struct hc_paths *p, struct people *all, struct outcome *o)
{
	char dir[HC_PATH] = ".";
	const char *slash = strrchr(p->people, '/');
	struct stat st;

	if (slash)
		snprintf(dir, sizeof dir, "%.*s", slash == p->people ? 1 : (int)(slash - p->people), p->people);
	if (stat(dir, &st) || !S_ISDIR(st.st_mode))
		say(o, "Not saved: the folder for the list of people is missing.");
	else if (people_load(p->people, all) < 0)
		say(o, "Not saved: the list of people is damaged or not safe to use, so it was left as it is.");
	else
		return 0;
	return -1;
}

static bool same_list(const struct people *a, const struct people *b)
{
	if (a->n != b->n)
		return false;
	for (int i = 0; i < a->n; i++) {
		const struct person *x = &a->p[i], *y = &b->p[i];

		if (strcmp(x->id, y->id) || strcmp(x->name, y->name) || strcmp(x->hash, y->hash) ||
		    x->may_restart != y->may_restart || x->nphones != y->nphones)
			return false;
		for (int j = 0; j < x->nphones; j++)
			if (strcmp(x->phone[j], y->phone[j]))
				return false;
	}
	return true;
}

static void list_save(const struct hc_paths *p, const struct people *all, struct outcome *o)
{
	struct people back;

	if (!people_save(p->people, all)) {
		o->changed = true;
	} else if (!people_load(p->people, &back) && same_list(&back, all)) {
		o->changed = true;	/* only the sync of the folder failed */
		say(o, "Saved, but it may be lost if the power fails now.");
	} else {
		say(o, "Not saved: the list of people could not be written.");
	}
}

/* The five values of `set`, cut out of text; NULL where a key is missing. */
struct request { char *id, *name, *phones, *restart, *pin; };

static int parse_request(char *text, size_t len, struct request *q, struct outcome *o)
{
	static const char *const keys[] = { "id", "name", "phones", "restart", "pin" };
	char **values[] = { &q->id, &q->name, &q->phones, &q->restart, &q->pin };

	if (len > SET_MAX) {
		say(o, "Not saved: the request is too long.");
		return -1;
	}
	/* cut off on the way, it could say something else */
	if (!len || memchr(text, '\0', len) || text[len - 1] != '\n') {
		say(o, "Not saved: the request is not complete.");
		return -1;
	}
	for (char *line = text, *end; (end = strchr(line, '\n')) != NULL; line = end + 1) {
		char *eq;
		size_t i = 0;

		*end = '\0';
		eq = strchr(line, '=');
		if (eq) {
			*eq = '\0';
			while (i < 5 && strcmp(line, keys[i]))
				i++;
		}
		if (!eq || i == 5) {
			say(o, "Not saved: the request has a line that isn't understood.");
			return -1;
		}
		if (*values[i]) {
			say(o, "Not saved: the request says something twice.");
			return -1;
		}
		*values[i] = eq + 1;
	}
	if (!q->id || !q->name || !q->phones || !q->restart) {
		say(o, "Not saved: the request is missing something.");
		return -1;
	}
	if (strcmp(q->restart, "0") && strcmp(q->restart, "1")) {
		say(o, "Not saved: the restart choice must be 0 or 1.");
		return -1;
	}
	return 0;
}

/* Too long for its place: left as something people_check() refuses. */
static void put_word(char *dst, size_t cap, const char *src, const char *refused)
{
	snprintf(dst, cap, "%s", strlen(src) < cap ? src : refused);
}

static void put_phones(struct person *who, char *text)
{
	char *to = text, *save = NULL;

	/* what people type inside a number */
	for (const char *from = text; *from; from++)
		if (!strchr(" +-().", *from))
			*to++ = *from;
	*to = '\0';
	who->nphones = 0;
	for (char *w = strtok_r(text, ",", &save); w; w = strtok_r(NULL, ",", &save)) {
		if (who->nphones == HC_MAX_PHONES) {
			who->nphones++;		/* people_check() says it */
			return;
		}
		put_word(who->phone[who->nphones], sizeof who->phone[0], w, "x");
		who->nphones++;
	}
}

static int new_id(const struct people *all, char id[9])
{
	uint32_t r;

	do {
		if (getrandom(&r, sizeof r, 0) != (ssize_t)sizeof r)
			return -1;
		snprintf(id, 9, "p%07x", (unsigned)(r & 0xfffffff));
	} while (people_by_id(all, id));
	return 0;
}

/* The person that the request names, or a new one at the end. */
static struct person *person_for(struct people *all, const char *id, struct outcome *o)
{
	if (*id) {
		const struct person *who = people_by_id(all, id);

		if (who)
			return &all->p[who - all->p];
		say(o, "There is no such person.");
		return NULL;
	}
	if (all->n == HC_MAX_PEOPLE) {
		struct people more = *all;

		more.n++;
		say_why(o, people_check(&more));
		return NULL;
	}
	struct person *who = &all->p[all->n];
	if (new_id(all, who->id)) {
		say(o, "Not saved: no random numbers to be had.");
		return NULL;
	}
	all->n++;
	return who;
}

static void set_person(const struct hc_paths *p, const struct request *q, struct outcome *o)
{
	struct people all;
	const char *pin = q->pin ? q->pin : "", *why;

	if (list_load(p, &all, o))
		return;
	struct person *who = person_for(&all, q->id, o);
	if (!who)
		return;
	put_word(who->name, sizeof who->name, q->name, "");
	put_phones(who, q->phones);
	who->may_restart = *q->restart == '1';
	why = *pin ? pin_check(pin) : NULL;
	if (!why)
		why = people_check(&all);
	if (why) {
		say_why(o, why);
		return;
	}
	if (*pin && pin_hash(pin, who->hash)) {
		say(o, "Not saved: the PIN could not be stored.");
		return;
	}
	list_save(p, &all, o);
	if (o->changed && *pin && tries_clear(p->tries, who->id))
		say(o, "Saved, but the wrong tries could not be cleared, so this person may still be locked.");
}

/* in holds the PIN; the caller wipes it, however this ends. */
static void set_from_input(const struct hc_paths *p, char in[SET_MAX + 2], struct outcome *o)
{
	struct request q = { 0 };
	size_t len = 0;

	while (len <= SET_MAX) {
		ssize_t n = read(STDIN_FILENO, in + len, SET_MAX + 1 - len);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			say(o, "Not saved: the request could not be read.");
			return;
		}
		if (!n)
			break;
		len += (size_t)n;
	}
	in[len] = '\0';
	if (parse_request(in, len, &q, o))
		return;
	int lock = admin_lock(p, o);
	if (lock < 0)
		return;
	set_person(p, &q, o);
	close(lock);
}

static void admin_set(const struct hc_paths *p, struct outcome *o)
{
	char in[SET_MAX + 2];

	set_from_input(p, in, o);
	explicit_bzero(in, sizeof in);
}

static void delete_person(const struct hc_paths *p, const char *id, struct outcome *o)
{
	struct people all;

	if (list_load(p, &all, o))
		return;
	const struct person *who = people_by_id(&all, id);
	if (!who) {
		say(o, "There is no such person.");
		return;
	}
	int i = (int)(who - all.p);
	memmove(&all.p[i], &all.p[i + 1], (size_t)(--all.n - i) * sizeof all.p[0]);
	list_save(p, &all, o);
	if (o->changed)
		/* Only frees its place in the table. If the file is damaged, `get`
		 * shows everybody locked and `unlock` is the way out. */
		tries_clear(p->tries, id);
}

static void unlock_person(const struct hc_paths *p, const char *id, struct outcome *o)
{
	struct people all;

	if (list_load(p, &all, o))
		return;
	if (!people_by_id(&all, id)) {
		say(o, "There is no such person.");
		return;
	}
	/* without it tries_left() gives -1 for a good file too */
	int64_t up = hc_uptime(p);
	if (!up) {
		say(o, "Not unlocked: the router's running time can't be read.");
		return;
	}
	bool cleared = !tries_clear(p->tries, id);
	/* damaged: without the file all locks are open, the owner's way out */
	if (tries_left(p->tries, id, up) < 0)
		cleared = !unlink(p->tries) || errno == ENOENT;
	if (cleared && !tries_left(p->tries, id, up))
		o->changed = true;
	else
		say(o, "Not unlocked: the file with the wrong tries can't be used.");
}

/* 0 if the program ended well. */
static int run_quiet(char *const argv[])
{
	int status;
	pid_t pid = hc_start(argv);

	if (pid < 0)
		return -1;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) && !WEXITSTATUS(status) ? 0 : -1;
}

static void admin_switch(const struct hc_paths *p, bool on, struct outcome *o)
{
	char *uci = (char *)p->uci;
	char *set[] = { uci, "-q", "set", on ? "mobiletrunk.main.house_menu=1" : "mobiletrunk.main.house_menu=0", NULL };
	char *commit[] = { uci, "-q", "commit", "mobiletrunk", NULL };
	char *revert[] = { uci, "-q", "revert", "mobiletrunk.main.house_menu", NULL };

	if (run_quiet(set) || run_quiet(commit)) {
		/* a change left staged would go in with the next commit of anybody */
		if (run_quiet(revert))
			say(o, "Not saved, but the change may still take effect later.");
		else
			say(o, "Not saved: uci could not change the setting.");
		return;
	}
	o->changed = true;
	/* shut the door now, whether the service reacts or not */
	if (!on && unlink(p->ready) && errno != ENOENT)
		say(o, "Saved, but the menu may still answer until the service restarts.");
}

int admin_main(int argc, char **argv)
{
	struct hc_paths p;
	struct outcome o = { 0 };
	const char *cmd = argc > 2 ? argv[2] : "";

	signal(SIGCHLD, SIG_DFL);	/* or waitpid() learns nothing */
	if (hc_paths_fill(&p)) {
		puts("The name of the folder for running files is too long.");
		return 1;
	}
	if (argc == 3 && !strcmp(cmd, "get"))
		return admin_get(&p);
	if (argc == 3 && !strcmp(cmd, "set")) {
		admin_set(&p, &o);
	} else if (argc == 3 && (!strcmp(cmd, "on") || !strcmp(cmd, "off"))) {
		/* uci has one staged change for everybody: two at once would mix */
		int lock = admin_lock(&p, &o);

		if (lock >= 0) {
			admin_switch(&p, cmd[1] == 'n', &o);
			close(lock);
		}
	} else if (argc == 4 && (!strcmp(cmd, "del") || !strcmp(cmd, "unlock"))) {
		int lock = admin_lock(&p, &o);

		if (lock >= 0) {
			(*cmd == 'd' ? delete_person : unlock_person)(&p, argv[3], &o);
			close(lock);
		}
	} else {
		say(&o, "Unknown command, or the wrong number of arguments.");
	}
	/* the service reads everything again; that this fails changes nothing */
	if (o.changed) {
		char *reload[] = { (char *)p.init, "reload", NULL };

		run_quiet(reload);
	}
	if (!o.line[0])
		return 0;
	puts(o.line);
	return 1;
}
