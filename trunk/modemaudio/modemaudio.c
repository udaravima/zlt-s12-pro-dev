/* modemaudio: AudioSocket server for the modem's call audio (ALSA card 2,
 * saudiolte). Runs ON the modem; the router reaches it through
 * `adb forward tcp:PORT tcp:PORT`, and Asterisk's ARI externalMedia
 * (audiosocket, tcp, slin) connects to it. Grown from the spike asbridge.c.
 *
 *   modemaudio PORT pcm|fake MAX_SECONDS IDLE_SECONDS
 *     pcm   card 2 (needs an active call); mixer routes are set on connect and
 *           cleared on exit
 *     fake  no sound card: a 1 kHz tone at -12 dBFS paced at real time
 *
 * Start order: PID file (env MODEMAUDIO_PIDFILE, default /run/modemaudio.pid),
 * bind 127.0.0.1:PORT (loopback only), print "READY <pid>", accept ONE client.
 * Exit 0: no client within IDLE_SECONDS, hangup frame, TCP close, MAX_SECONDS.
 * Exit 1: bind/usage problem.  Exit 2: card error.
 *
 * Audio: card 2 capture is mono 8 kHz (the caller), playback is STEREO 8 kHz
 * (to the caller), period 320 frames = 40 ms, x4. One AudioSocket audio frame
 * is 320 BYTES = 160 samples = 20 ms, so each capture period becomes 2 frames
 * out; playback takes 320 samples per period from a small queue fed by
 * Asterisk, clocked by the capture (both directions on the modem's clock).
 *
 * Keys: on 2G a pressed key is a beep in the sound (dtmf.c). On 4G it is only
 * noted in the radio chip's log, so a child process reads that log (keylog.c)
 * for as long as modemaudio runs. Both print "INDTMF <key>" on stdout. The
 * log is /dev/slog_lte in pcm mode and nothing in fake mode; env
 * MODEMAUDIO_KEYLOG names another file, or none when empty.
 *
 * Build: see the Makefile (host) / build.sh (modem). -U_TIME_BITS
 * -U_FILE_OFFSET_BITS is essential for the modem's old kernel.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <tinyalsa/pcm.h>
#include <tinyalsa/mixer.h>
#include "dtmf.h"
#include "keylog.h"

#define RATE 8000
#define PER 320                 /* samples per capture period (40 ms) */
#define FR 160                  /* samples per AudioSocket frame (20 ms) */
#define QCAP 8000               /* playback queue: 1 s */
#define QHIGH (4 * PER)         /* above 160 ms queued, drop down to QLOW */
#define QLOW (2 * PER)

static short q[QCAP];
static int qh, qn;              /* head index, samples queued */

static void q_put(const short *s, int n)
{
    for (int i = 0; i < n; i++) {
        if (qn == QCAP) { qh = (qh + 1) % QCAP; qn--; }
        q[(qh + qn) % QCAP] = s[i];
        qn++;
    }
}

static int q_get(short *s, int n)
{
    int k = n < qn ? n : qn;
    for (int i = 0; i < k; i++) s[i] = q[(qh + i) % QCAP];
    qh = (qh + k) % QCAP;
    qn -= k;
    return k;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static volatile sig_atomic_t got_sig;

/* A signal stops a blocked send for good: SIGTERM (mobiled's `adb shell
 * kill`) must stop modemaudio even while Asterisk is not reading. The handler
 * has no SA_RESTART, so a send that copied nothing returns EINTR; one that
 * copied part of the frame returns the partial count instead, so got_sig is
 * checked before every send, not only on EINTR. */
static int send_all(int fd, const unsigned char *b, int n)
{
    while (n > 0) {
        if (got_sig) return -1;
        int w = send(fd, b, n, MSG_NOSIGNAL);
        if (w < 0) { if (errno == EINTR && !got_sig) continue; return -1; }
        b += w; n -= w;
    }
    return 0;
}

static int send_audio(int fd, const short *s)
{
    unsigned char b[3 + 2 * FR];
    b[0] = 0x10;
    b[1] = (2 * FR) >> 8;
    b[2] = (2 * FR) & 0xff;
    memcpy(b + 3, s, 2 * FR);   /* slin is little-endian, so is the modem */
    return send_all(fd, b, sizeof b);
}

static const char *pidfile;
static int mixer_used;
static int alsa_card = 2;
static struct pcm *g_cap, *g_pb;

/* saudiolte and saudiovoip race for card 2 vs card 3 at modem boot. */
static int find_saudiolte(void)
{
    for (int c = 0; c < 8; c++) {
        char path[64], id[32] = "";
        snprintf(path, sizeof path, "/proc/asound/card%d/id", c);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fgets(id, sizeof id, f)) id[strcspn(id, "\r\n")] = 0;
        fclose(f);
        if (!strcmp(id, "saudiolte")) return c;
    }
    return 2;
}

static void msleep(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void on_sig(int s) { (void)s; got_sig = 1; }

/* Card 2 mixer: control ids as in spike #4. on = call-audio routes (gains
 * 16384, capture route 1, mixer route 1); off = everything back to 0.
 * Pace each write by 10 ms so the 4-slot SIPC control ring (sblock 5-10)
 * never exhausts and causes TRIGGER_STOP (-61) / pcm_close (-62) failures. */
static void mixer_set(int on)
{
    static const int on_ctl[][2] = { {6, 16384}, {7, 16384}, {0, 0}, {1, 1}, {4, 1} };
    static const int off_ctl[] = { 0, 1, 4, 5, 6, 7 };
    struct mixer *m = mixer_open(alsa_card);
    if (!m) { fprintf(stderr, "modemaudio: mixer_open(%d) failed\n", alsa_card); return; }
    int n = on ? (int)(sizeof on_ctl / sizeof on_ctl[0]) : (int)(sizeof off_ctl / sizeof off_ctl[0]);
    for (int i = 0; i < n; i++) {
        int id = on ? on_ctl[i][0] : off_ctl[i], v = on ? on_ctl[i][1] : 0;
        struct mixer_ctl *c = mixer_get_ctl(m, id);
        if (!c) { fprintf(stderr, "modemaudio: no mixer ctl %d\n", id); continue; }
        unsigned nv = mixer_ctl_get_num_values(c);
        for (unsigned k = 0; k < nv; k++) mixer_ctl_set_value(c, k, v);
        msleep(10);
    }
    mixer_close(m);
}

/* ---- keys from the radio chip's log (4G calls) ----
 * A process of its own: the log runs at about 2 MB/s in a call and its buffer
 * holds a fraction of a second, so the reader can't wait for the sound card or
 * the socket, and nothing it does can hold up the sound. */
#define KEYLOG_PATH "/dev/slog_lte"

struct keylog_report {      /* shared with the child; counts only, never which keys */
    volatile int err;       /* errno of a failed open or read, 0 = fine */
    volatile unsigned long long bytes, records, lost, junk;
    volatile unsigned long lines, old_lines, keys, restarts, resumed;
    struct keylog_why why[KEYLOG_WHY];
};
static struct keylog_report *klr;
static pid_t kl_pid;
static int kl_fd = -1;

/* A recorder for finding out how the chip logs a press. It shows which keys were
 * pressed, so it only runs while somebody has made this file by hand:
 *   adb shell 'umask 077; touch /tmp/keylog-trace'   (in memory: gone when the modem restarts) */
#define TRACE_PATH "/tmp/keylog-trace"
#define TRACE_MAX  (128 * 1024)
static int trace_fd = -1;
static long trace_left;

static void trace_write(const char *s, int n)
{
    if (n > trace_left || write(trace_fd, s, (size_t)n) != n) trace_left = 0;
    else trace_left -= n;
}

static void trace_line(const struct keylog *k, const uint8_t *text, size_t n, int64_t t)
{
    char s[KEYLOG_LINE_MAX + 100];
    int o = snprintf(s, sizeof s, "%lld ms  %llu kB  %llu lost  %lu keys  ", (long long)(t - k->t0),
                     (unsigned long long)k->bytes / 1000, (unsigned long long)k->lost, k->keys);

    for (size_t i = 0; i < n && text[i] >= ' ' && text[i] < 127; i++) s[o++] = (char)text[i];
    s[o++] = '\n';
    trace_write(s, o);
}

static void trace_open(struct keylog *k)
{
    const char *path = getenv("MODEMAUDIO_TRACE");
    struct stat st;

    trace_fd = open(path ? path : TRACE_PATH, O_WRONLY | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (trace_fd < 0) return;
    /* it will hold pressed keys: only a file of our own that nobody else can open */
    if (fstat(trace_fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
        st.st_nlink != 1 || (st.st_mode & 077)) {
        close(trace_fd);
        trace_fd = -1;
        return;
    }
    trace_left = TRACE_MAX - (long)st.st_size;
    k->trace = trace_line;
    trace_write("--- a call\n", 11);
}

static void keylog_child(const char *path, int out, pid_t parent)
{
    static struct keylog k;
    static uint8_t buf[65536];
    char keys[16];
    int fd, idle = 0;

    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    prctl(PR_SET_PDEATHSIG, SIGKILL); /* never outlive the call */
    if (getppid() != parent) _exit(0);
    /* let go of adb's pipes, or adb would wait for this process too */
    fd = open("/dev/null", O_RDWR);
    if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
    setpriority(PRIO_PROCESS, 0, -10); /* ignored if not allowed */
    keylog_init(&k);
    trace_open(&k);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { klr->err = errno; _exit(0); }
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {  /* never seen on the modem: try again for 10 s */
            if (++idle > 200) { klr->err = n < 0 ? errno : ENODATA; _exit(0); }
            msleep(50);
            continue;
        }
        idle = 0;
        int nk = keylog_feed(&k, buf, (size_t)n, (int64_t)(now() * 1000), keys, sizeof keys);
        if (nk > 0 && write(out, keys, (size_t)nk) != nk) _exit(0);
        klr->bytes = k.bytes;
        klr->records = k.records;
        klr->lost = k.lost;
        klr->junk = k.junk;
        klr->lines = k.lines;
        klr->old_lines = k.old_lines;
        klr->keys = k.keys;
        klr->restarts = k.restarts;
        klr->resumed = k.resumed;
        if (nk > 0) memcpy(klr->why, k.why, sizeof k.why);
    }
}

/* No failure in here ends the call: without the log, 4G keys are missing. */
static void keylog_start(const char *path)
{
    int p[2];
    pid_t self = getpid();
    void *m = mmap(NULL, sizeof *klr, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);

    signal(SIGCHLD, SIG_DFL);   /* if inherited as "ignore", waitpid could not tell how it ended */
    if (m == MAP_FAILED) { fprintf(stderr, "modemaudio: chip log: mmap: %s\n", strerror(errno)); return; }
    klr = m;
    if (pipe2(p, O_CLOEXEC | O_NONBLOCK) < 0) { klr->err = errno; return; }
    fflush(NULL);
    kl_pid = fork();
    if (kl_pid == 0) { close(p[0]); keylog_child(path, p[1], self); }
    close(p[1]);
    if (kl_pid < 0) { klr->err = errno; kl_pid = 0; close(p[0]); return; }
    kl_fd = p[0];
}

/* keys that came in since the last look (never waits) */
static int keylog_take(char *keys, int max)
{
    if (kl_fd < 0) return 0;
    ssize_t n = read(kl_fd, keys, (size_t)max);
    if (n > 0) return (int)n;
    if (n == 0) { close(kl_fd); kl_fd = -1; } /* the child is gone */
    return 0;
}

static int kl_early;        /* gone before it was told to: its counts say nothing */

static void keylog_kill(void)
{
    if (kl_pid <= 0) return;
    if (waitpid(kl_pid, NULL, WNOHANG) == kl_pid) { kl_early = 1; kl_pid = 0; }
    else kill(kl_pid, SIGKILL);
}

/* Why the first presses counted, so that a wrong count explains itself. Not for more
 * than KEYLOG_WHY: it shows where a key was repeated, and later keys may be a PIN. */
static void keylog_reasons(void)
{
    static const char *const text[] = { "?", "another key", "same key, released", "same key, late stop", "same key, no stop", "same key, pause" };

    fprintf(stderr, "modemaudio: chip log: why keys counted: first");
    for (unsigned long i = 1; i < KEYLOG_WHY && i < klr->keys; i++) {
        struct keylog_why w = klr->why[i];
        fprintf(stderr, "; %s, %d ms after a press of %d ms", text[w.kind], w.pause, w.held);
    }
    fprintf(stderr, "\n");
}

static void keylog_report(void)
{
    if (!klr) return;
    if (kl_pid > 0) {
        /* it dies at once unless the driver holds it: don't wait for that */
        for (int i = 0; i < 10 && waitpid(kl_pid, NULL, WNOHANG) == 0; i++) msleep(10);
        kl_pid = 0;
    }
    if (klr->err)
        fprintf(stderr, "modemaudio: chip log: %s; no keys from 4G calls\n", strerror(klr->err));
    else if (kl_early)
        fprintf(stderr, "modemaudio: chip log: the reader stopped early, after %.1f MB; no keys from 4G calls\n", klr->bytes / 1e6);
    else if (!klr->bytes)
        fprintf(stderr, "modemaudio: chip log: empty (is it switched on? AT+ARMLOG?); no keys from 4G calls\n");
    else
        fprintf(stderr, "modemaudio: chip log: %.1f MB, %llu records, %llu lost, %llu kB odd, %lu key lines (%lu old), %lu keys, %lu restarts, %lu resumed\n",
            klr->bytes / 1e6, klr->records, klr->lost, klr->junk / 1000, klr->lines, klr->old_lines, klr->keys, klr->restarts, klr->resumed);
    if (klr->keys) keylog_reasons();
    klr = NULL;
}

static void report_key(struct keymerge *m, char key, int src)
{
    if (((key < '0' || key > '9') && key != '*' && key != '#') ||
        !keymerge_ok(m, key, src, (int64_t)(now() * 1000))) return;
    printf("INDTMF %c\n", key);
    fflush(stdout);
}

/* Leave: stop PCM streams while sblock 5-10 is free, then turn mixer off,
 * drop the PID file, and _exit. Never pcm_close: saudio close can hang while
 * the other stream is open. */
static void finish(int rc)
{
    signal(SIGHUP, SIG_IGN);    /* adb may hang up now: still leave the sound card tidy */
    keylog_kill();              /* only the signal: nothing here may delay the lines below */
    if (g_pb) { pcm_stop(g_pb); msleep(20); }
    if (g_cap) { pcm_stop(g_cap); msleep(20); }
    if (mixer_used) { mixer_set(0); msleep(20); }
    if (pidfile) unlink(pidfile);
    keylog_report();
    _exit(rc);
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: modemaudio PORT pcm|fake MAX_SECONDS IDLE_SECONDS\n");
        return 2;
    }
    int port = atoi(argv[1]), fake = !strcmp(argv[2], "fake");
    int maxs = atoi(argv[3]), idle = atoi(argv[4]);
    if (!fake && strcmp(argv[2], "pcm")) {
        fprintf(stderr, "modemaudio: mode must be pcm or fake\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa = { .sa_handler = on_sig };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    setvbuf(stderr, NULL, _IOLBF, 0);

    pidfile = getenv("MODEMAUDIO_PIDFILE");
    if (!pidfile || !*pidfile) pidfile = "/run/modemaudio.pid";
    FILE *pf = fopen(pidfile, "w");
    if (pf) { fprintf(pf, "%d\n", (int)getpid()); fclose(pf); }
    else fprintf(stderr, "modemaudio: cannot write %s: %s\n", pidfile, strerror(errno));

    const char *klpath = getenv("MODEMAUDIO_KEYLOG");
    if (!klpath) klpath = fake ? "" : KEYLOG_PATH;
    if (*klpath) keylog_start(klpath);

    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) < 0 || listen(ls, 1) < 0) {
        fprintf(stderr, "modemaudio: bind/listen 127.0.0.1:%d: %s\n", port, strerror(errno));
        finish(1);
    }
    printf("READY %d\n", (int)getpid());
    fflush(stdout);

    struct pollfd lp = { .fd = ls, .events = POLLIN };
    int pr = 0;
    double w0 = now();
    while (!got_sig && (pr = poll(&lp, 1, 200)) == 0 && now() - w0 < idle) {}
    if (got_sig || pr <= 0) {
        fprintf(stderr, "modemaudio: nobody connected (%s)\n", got_sig ? "signal" : "idle timeout");
        finish(0);
    }
    int fd = accept(ls, NULL, NULL);
    close(ls);
    if (fd < 0) { fprintf(stderr, "modemaudio: accept: %s\n", strerror(errno)); finish(1); }
    fprintf(stderr, "modemaudio: connected\n");

    int rc = 0;
    struct pcm *cap = NULL, *pb = NULL;
    if (!fake) {
        alsa_card = find_saudiolte();
        fprintf(stderr, "modemaudio: using ALSA card %d (saudiolte)\n", alsa_card);
        mixer_used = 1;
        mixer_set(1);
        struct pcm_config cc = { .channels = 1, .rate = RATE, .period_size = PER,
                                 .period_count = 4, .format = PCM_FORMAT_S16_LE };
        struct pcm_config pc = { .channels = 2, .rate = RATE, .period_size = PER,
                                 .period_count = 4, .format = PCM_FORMAT_S16_LE };
        cap = pcm_open(alsa_card, 0, PCM_IN, &cc);
        if (!pcm_is_ready(cap)) { fprintf(stderr, "capture open: %s\n", pcm_get_error(cap)); finish(2); }
        g_cap = cap;
        pb = pcm_open(alsa_card, 0, PCM_OUT, &pc);
        if (!pcm_is_ready(pb)) { fprintf(stderr, "playback open: %s\n", pcm_get_error(pb)); finish(2); }
        g_pb = pb;
        pcm_prepare(cap);
        pcm_prepare(pb);
        pcm_start(cap);             /* started now, so pcm_wait can see its periods */
        short z[2 * PER];
        memset(z, 0, sizeof z);
        /* two periods of silence: no instant underrun */
        if (pcm_writei(pb, z, PER) < 0 || pcm_writei(pb, z, PER) < 0) {
            fprintf(stderr, "playback prefill: %s\n", pcm_get_error(pb));
            finish(2);
        }
    }

    static unsigned char rb[65536];
    int rn = 0, primed = 0, stop = 0;
    long periods = 0, f_out = 0, f_in = 0, underruns = 0, dropped = 0, rerr = 0, werr = 0, wstall = 0;
    int peak_out = 0, peak_in = 0, have_uuid = 0;
    short in[PER], out[PER], st[2 * PER];
    struct dtmf_det det;
    dtmf_init(&det);
    struct keymerge merge = { 0 };
    char lk[16];
    while (keylog_take(lk, sizeof lk) > 0) {}   /* before the caller was connected: not theirs */
    double t0 = now(), next = t0, last_stat = t0;
    const char *why = "time limit";
    double last_data = t0;      /* last time capture delivered a period */

    while (!stop && !got_sig && now() - t0 < maxs) {
        /* 0. keys the radio chip logged (4G) */
        for (int i = 0, n = keylog_take(lk, sizeof lk); i < n; i++) report_key(&merge, lk[i], KEY_LOG);

        /* 1. one period from the caller (or the fake tone, paced at real time).
         * Capture is never waited on for more than 200 ms without looking at the
         * stop flag, MAX_SECONDS and the socket (have = 0 skips to step 2). */
        int have = 1;
        if (!fake) {
            int w = pcm_wait(cap, 200);
            if (w == 0) {
                have = 0;
                if (now() - last_data >= (periods > 0 ? 2 : 60)) {
                    why = periods > 0 ? "capture stalled for 2 s" : "capture never started (60 s)";
                    rc = 2;
                    break;
                }
            } else if (w > 0) {
                last_data = now();
            }
            /* w < 0 (xrun etc.): falls to the read below, which reports and recovers */
        }
        if (!have) {
            /* nothing to send or play this tick */
        } else if (fake) {
            next += (double)PER / RATE;
            double d = next - now();
            if (d > 0) {
                struct timespec ts = { (time_t)d, (long)((d - (time_t)d) * 1e9) };
                nanosleep(&ts, NULL);
            }
            for (int i = 0; i < PER; i++)
                in[i] = (short)(8192 * sinf(2 * (float)M_PI * 1000 * (periods * PER + i) / RATE));
        } else if (pcm_readi(cap, in, PER) < 0) {
            if (++rerr <= 5) fprintf(stderr, "read error at period %ld: %s\n", periods, pcm_get_error(cap));
            if (rerr > 50) { why = "too many read errors"; rc = 2; break; }
            memset(in, 0, sizeof in);
            pcm_prepare(cap);
            pcm_start(cap);
            last_data = now();
        }
        if (have) {
            int pk = 0;
            for (int i = 0; i < PER; i++) { int v = abs(in[i]); if (v > pk) pk = v; }
            if (pk > peak_out) peak_out = pk;
            if (!fake) {
                char keys[8];
                int nk = dtmf_feed(&det, in, PER, keys, sizeof keys);
                for (int i = 0; i < nk; i++) report_key(&merge, keys[i], KEY_BEEP);
                /* Strip latched DTMF tone from raw audio (RFC 4733 style) so
                 * bridged apps receive clean out-of-band DTMF without tail echo. */
                if (nk > 0 || det.held) memset(in, 0, sizeof in);
            }
            if (send_audio(fd, in) < 0 || send_audio(fd, in + FR) < 0) { why = "send failed (Asterisk gone)"; break; }
            f_out += 2;
        }

        /* 2. everything Asterisk sent since last period */
        for (;;) {
            if (rn >= (int)sizeof rb) break;
            int r = recv(fd, rb + rn, sizeof rb - rn, MSG_DONTWAIT);
            if (r > 0) { rn += r; if (rn < (int)sizeof rb) continue; }
            if (r == 0) { why = "Asterisk closed the connection"; stop = 1; }
            if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                why = "recv failed"; stop = 1;
            }
            break;
        }
        int p = 0;
        while (rn - p >= 3) {
            int kind = rb[p], len = (rb[p + 1] << 8) | rb[p + 2];
            if (3 + len > (int)sizeof rb) {
                fprintf(stderr, "modemaudio: oversized frame len %d\n", len);
                why = "framing error"; stop = 1; break;
            }
            if (rn - p < 3 + len) break;
            const unsigned char *d = rb + p + 3;
            if (kind == 0x10) {
                /* d is often at an odd offset: copy out, never read shorts in
                 * place (a misaligned, aliasing load is undefined) */
                for (int o = 0; len - o >= 2;) {
                    short tmp[FR];
                    int k = (len - o) / 2 > FR ? FR : (len - o) / 2;
                    memcpy(tmp, d + o, 2 * (size_t)k);
                    if (periods > 0 || have) q_put(tmp, k);
                    for (int i = 0; i < k; i++) { int v = abs(tmp[i]); if (v > peak_in) peak_in = v; }
                    o += 2 * k;
                }
                f_in++;
            } else if (kind == 0x01 && len == 16) {
                if (!have_uuid++) {
                    fprintf(stderr, "modemaudio: uuid ");
                    for (int i = 0; i < 16; i++) fprintf(stderr, "%02x", d[i]);
                    fprintf(stderr, "\n");
                }
            } else if (kind == 0x00) {
                why = "Asterisk sent hangup"; stop = 1;
            } else if (kind == 0x03 && len >= 1) {
                fprintf(stderr, "modemaudio: a key came from Asterisk\n");   /* never which one */
            } else if (kind == 0xff) {
                why = "Asterisk sent an error frame"; stop = 1;
            } else {
                fprintf(stderr, "modemaudio: frame kind 0x%02x len %d ignored\n", kind, len);
            }
            p += 3 + len;
        }
        memmove(rb, rb + p, rn - p);
        rn -= p;

        if (!have) continue;    /* no capture period yet: nothing to play */

        /* 3. one period to the caller, from the queue */
        if (qn > QHIGH) {
            int drop = qn - QLOW;
            dropped += drop;
            qh = (qh + drop) % QCAP;
            qn -= drop;
        }
        if (!primed && qn >= QLOW) primed = 1;
        memset(out, 0, sizeof out);
        if (primed) {
            int k = q_get(out, PER);
            if (k < PER) { underruns++; if (k == 0) primed = 0; }
        }
        if (!fake) {
            static const short zero[2 * PER];
            for (int i = 0; i < PER; i++) st[2 * i] = st[2 * i + 1] = out[i];
            int pw = pcm_wait(pb, 20);
            if (pw < 0) {
                if (got_sig) break;
                pcm_prepare(pb);
                if (pcm_writei(pb, zero, PER) < 0) { /* best-effort prefill */ }
                pw = 1;
            } else if (pw == 0) {
                if (++wstall <= 5) fprintf(stderr, "playback wait timeout at period %ld\n", periods);
            }
            if (pw > 0 && pcm_writei(pb, st, PER) < 0) {
                if (got_sig) break;
                if (++werr <= 5) fprintf(stderr, "write error at period %ld: %s\n", periods, pcm_get_error(pb));
                if (werr > 50) { why = "too many write errors"; rc = 2; break; }
                pcm_prepare(pb);
                if (pcm_writei(pb, zero, PER) < 0) { /* best-effort prefill */ }
            }
        }
        periods++;

        if (now() - last_stat >= 5) {
            last_stat = now();
            fprintf(stderr, "modemaudio: %4.0f s  to-Asterisk %ld frames (peak %d)  from-Asterisk %ld frames (peak %d)  queue %d  underruns %ld  dropped %ld\n",
                    last_stat - t0, f_out, peak_out, f_in, peak_in, qn, underruns, dropped);
            peak_out = peak_in = 0;
        }
    }
    if (got_sig) why = "signal";
    fprintf(stderr, "modemaudio: stopped after %.1f s: %s. to-Asterisk %ld frames, from-Asterisk %ld frames, underruns %ld, dropped %ld samples, read errors %ld, write errors %ld\n",
            now() - t0, why, f_out, f_in, underruns, dropped, rerr, werr);
    unsigned char h[3] = { 0x00, 0, 0 };
    send(fd, h, 3, MSG_NOSIGNAL | MSG_DONTWAIT);   /* best effort: never block on the way out */
    close(fd);
    finish(rc);
    return rc;
}
