#!/usr/bin/env python3
"""modemaudio in fake mode: AudioSocket framing, exits, loopback-only bind,
and keys from a fake radio chip log (4G calls)."""
import os, random, re, shutil, signal, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.environ.get("MODEMAUDIO_BIN", os.path.join(HERE, "bin", "modemaudio"))
with socket.socket() as s:                  # a free port: two runs at once are fine
    s.bind(("127.0.0.1", 0))
    PORT = int(os.environ.get("MODEMAUDIO_PORT", s.getsockname()[1]))
signal.alarm(300)                           # a pipe without a reader never ends
fails = 0


def start(maxs=30, idle=2):
    d = tempfile.mkdtemp()
    pidf = os.path.join(d, "ma.pid")
    env = dict(os.environ, MODEMAUDIO_PIDFILE=pidf)
    p = subprocess.Popen([BIN, str(PORT), "fake", str(maxs), str(idle)],
                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                         env=env, text=True)
    line = p.stdout.readline().strip()
    return p, pidf, d, line


def cleanup(p, pidf, d):
    if p.poll() is None:
        p.kill()
    p.wait()
    p.stdout.close()
    try:
        os.unlink(pidf)
    except OSError:
        pass
    os.rmdir(d)


def wait_exit(p, secs):
    try:
        return p.wait(timeout=secs)
    except subprocess.TimeoutExpired:
        return None


def recv_n(s, n, deadline):
    buf = b""
    while len(buf) < n:
        s.settimeout(max(0.01, deadline - time.time()))
        try:
            c = s.recv(n - len(buf))
        except socket.timeout:
            return None
        if not c:
            return None
        buf += c
    return buf


def case(name):
    def deco(f):
        def run():
            global fails
            p, pidf, d, line = start(*f.__defaults__ if f.__defaults__ else ())
            try:
                r = f(p, pidf, line)
            except Exception as e:  # noqa
                r = "exception: %r" % (e,)
            finally:
                cleanup(p, pidf, d)
            if r in (True, None):
                print("PASS", name)
            elif isinstance(r, str) and r.startswith("SKIP"):
                print(r)
            else:
                fails += 1
                print("FAIL", name, r)
        return run
    return deco


@case("ready_line")
def ready_line(p, pidf, line):
    m = re.match(r"^READY ([0-9]+)$", line)
    if not m:
        return "bad line %r" % line
    if int(m.group(1)) != int(open(pidf).read().strip()):
        return "pid mismatch"
    if int(m.group(1)) != p.pid:
        return "pid != child pid"


@case("audio_flows")
def audio_flows(p, pidf, line):
    s = socket.create_connection(("127.0.0.1", PORT), 2)
    s.sendall(b"\x01\x00\x10" + bytes(range(16)))
    t0 = time.time()
    n = 0
    while n < 40:
        h = recv_n(s, 3, t0 + 1.2)
        if h is None:
            return "only %d audio frames in 1.2 s" % n
        ln = (h[1] << 8) | h[2]
        body = recv_n(s, ln, t0 + 1.2) if ln else b""
        if body is None:
            return "short body"
        if h[0] == 0x10:
            if ln != 320:
                return "audio length %d" % ln
            n += 1
    if time.time() - t0 > 1.2:
        return "too slow"
    s.sendall(b"\x00\x00\x00")
    rc = wait_exit(p, 1)
    s.close()
    if rc != 0:
        return "exit code %r" % rc
    if os.path.exists(pidf):
        return "pid file still there"


@case("audio_in_odd_offsets")
def audio_in_odd_offsets(p, pidf, line):
    """M3: Asterisk's audio frames land at odd offsets in the receive buffer
    (the first one right after its 3-byte header). Read as shorts in place,
    that is a misaligned, aliasing load: undefined behaviour that an
    alignment-checking build reports (and -Os on ARM may miscompile)."""
    s = socket.create_connection(("127.0.0.1", PORT), 2)
    frame = b"\x10\x01\x40" + bytes(320)          # 320 bytes of silence
    odd = b"\x10\x00\x03" + b"\x01\x02\x03"        # odd length: the next frame shifts
    s.sendall(frame + odd + frame + b"\x01\x00\x10" + bytes(range(16)) + frame)
    time.sleep(0.3)
    s.sendall(b"\x00\x00\x00")
    rc = wait_exit(p, 1)
    s.close()
    if rc != 0:
        return "exit code %r" % rc


@case("idle_exit")
def idle_exit(p, pidf, line):
    rc = wait_exit(p, 3)
    if rc != 0:
        return "exit code %r" % rc
    if os.path.exists(pidf):
        return "pid file still there"


@case("tcp_close_exit")
def tcp_close_exit(p, pidf, line):
    s = socket.create_connection(("127.0.0.1", PORT), 2)
    time.sleep(0.1)
    s.close()
    rc = wait_exit(p, 1)
    if rc != 0:
        return "exit code %r" % rc


@case("sigterm_while_peer_not_reading")
def sigterm_while_peer_not_reading(p, pidf, line, maxs=60, idle=5):
    # The peer connects with a tiny receive buffer and never reads, so
    # modemaudio's send() fills up and blocks. SIGTERM must still stop it.
    # A send that has copied part of a frame returns the partial count (not
    # EINTR), which an EINTR-only check missed. Whether the block lands
    # mid-frame depends on the kernel, so this proves "SIGTERM stops a
    # blocked sender", and catches the old bug only when the block is mid-frame.
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
    s.connect(("127.0.0.1", PORT))
    s.sendall(b"\x01\x00\x10" + bytes(16))
    time.sleep(12)          # 32 kB/s of audio fills the socket buffers
    if p.poll() is not None:
        return "exited early (rc %r) before SIGTERM" % p.returncode
    p.send_signal(signal.SIGTERM)
    t0 = time.time()
    rc = wait_exit(p, 2)
    s.close()
    if rc is None:
        return "still running 2 s after SIGTERM (blocked in send)"
    if rc != 0:
        return "exit code %r" % rc
    if time.time() - t0 > 1.5:
        return "slow exit"


# ---- keys from the chip log ----

class ChipLog:
    """A named pipe standing in for /dev/slog_lte."""

    def __init__(self, path):
        self.path, self.seq, self.f = path, 1000, None
        os.mkfifo(path)

    def open(self):
        self.f = open(self.path, "wb", buffering=0)   # waits for the reader

    def rec(self, payload):
        r = (b"~~~~" + struct.pack("<HBB", 12 + len(payload), 1, 0x9c) + b"\x5a\x5a\x4a\x07"
             + struct.pack("<I", self.seq) + payload)
        self.seq += 1
        return r

    def noise(self, n):
        body = random.randbytes(584)
        self.f.write(b"".join(self.rec(body) for _ in range(n // 600)))

    def key(self, digit, lines=6):
        for i in range(lines):
            t = b"[IMS]ve: [DTMF] Decode digit=%d, coderType=8 status:%d playDtmf:1\n\0" % (digit, 256 if i else 0)
            self.f.write(self.rec(struct.pack("<HHHHH", 10 + len(t), 0x198, 0, 0x9104, 4 + len(t)) + t))


def run_with_log(log_arg, maxs=30, setup=None):
    d = tempfile.mkdtemp()
    env = dict(os.environ, MODEMAUDIO_PIDFILE=os.path.join(d, "ma.pid"), MODEMAUDIO_KEYLOG=log_arg or os.path.join(d, "log"))
    log = ChipLog(os.path.join(d, "log"))
    p = subprocess.Popen([BIN, str(PORT), "fake", str(maxs), "5"], stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, env=env, text=True, preexec_fn=setup)
    return p, log, d, p.stdout.readline().strip()


def children(pid):
    try:
        return [int(x) for x in open("/proc/%d/task/%d/children" % (pid, pid)).read().split()]
    except OSError:
        return []


def gone(pid, secs=1.0):
    end = time.time() + secs
    while time.time() < end:
        try:
            if open("/proc/%d/stat" % pid).read().rsplit(")", 1)[1].split()[0] == "Z":
                return True
        except OSError:
            return True
        time.sleep(0.02)
    return False


def finish_log(p, log, d):
    if p.poll() is None:
        p.kill()
    out, err = p.communicate(timeout=5)
    if log.f:
        log.f.close()
    for f in os.listdir(d):
        os.unlink(os.path.join(d, f))
    os.rmdir(d)
    return out.split("\n"), err


def log_case(name):
    def deco(f):
        def run():
            global fails
            try:
                r = f()
            except Exception as e:  # noqa
                r = "exception: %r" % (e,)
            if r is None:
                print("PASS", name)
            else:
                fails += 1
                print("FAIL", name, r)
        return run
    return deco


@log_case("keys_from_chip_log")
def keys_from_chip_log():
    """Old keys stay out, new ones come through while 2 MB/s of log flows and
    the sound keeps its pace."""
    p, log, d, line = run_with_log(None)
    log.open()
    kid = children(p.pid)
    log.key(9); log.noise(250000); log.seq += 1820194     # old data, two jumps
    log.key(8); log.noise(150000); log.seq += 3852
    s = socket.create_connection(("127.0.0.1", PORT), 2)
    s.sendall(b"\x01\x00\x10" + bytes(16))
    frames = [0]

    def eat():
        try:
            while recv_n(s, 323, time.time() + 2):
                frames[0] += 1
        except OSError:
            pass
    th = threading.Thread(target=eat)
    th.start()
    t0 = time.time()
    keys, sent = [1, 0, 0, 10, 11, 5], {}
    for step in range(150):                               # 3 s, 40 kB every 20 ms
        log.noise(40000)
        if step >= 40 and step % 15 == 0 and keys:
            sent[step] = keys[0]
            log.key(keys.pop(0))
        time.sleep(max(0, t0 + (step + 1) * 0.02 - time.time()))
    log.seq += 7
    log.noise(5000)
    time.sleep(0.2)
    secs = time.time() - t0
    s.sendall(b"\x00\x00\x00")
    rc = wait_exit(p, 2)
    th.join()
    s.close()
    out, err = finish_log(p, log, d)
    got = "".join(x[7:] for x in out if x.startswith("INDTMF "))
    if got != "100*#5":
        return "keys %r" % got
    if rc != 0:
        return "exit code %r" % rc
    if len(kid) != 1 or not gone(kid[0]):
        return "log reader still there: %r" % kid
    if not 48 * secs <= frames[0] <= 52 * secs + 4:
        return "%d sound frames in %.1f s" % (frames[0], secs)
    m = re.search(r"chip log: (.*)", err)
    if not m or "7 lost, 0 kB odd, 36 key lines (12 old), 6 keys, 0 restarts, 0 resumed" not in m.group(1):
        return "report %r" % (m and m.group(1))
    # 1 0 0 10 11 5: only the first three are explained, and no key is named
    m = re.search(r"why keys counted: (.*)", err)
    if not m or not re.fullmatch(r"first; another key, \d+ ms after a press of \d+ ms; same key, no stop, \d+ ms after a press of \d+ ms", m.group(1)):
        return "reasons %r" % (m and m.group(1))


@log_case("trace_only_when_switched_on")
def trace_only_when_switched_on():
    """The recorder for the chip's key lines: off without its file, and never a big file."""
    d0 = tempfile.mkdtemp()
    trace = os.path.join(d0, "trace")
    os.environ["MODEMAUDIO_TRACE"] = trace
    try:
        # no file, one that others may read, an empty one, an almost full one
        for size, mode in ((None, 0), (0, 0o644), (0, 0o600), (128 * 1024 - 300, 0o600)):
            if size is not None:
                with open(trace, "wb") as f:
                    f.write(b"x" * size)
                os.chmod(trace, mode)
            p, log, d, line = run_with_log(None)
            log.open()
            s = socket.create_connection(("127.0.0.1", PORT), 2)
            log.noise(900000)
            time.sleep(0.3)
            log.key(10)
            log.noise(60000)
            time.sleep(0.3)
            s.sendall(b"\x00\x00\x00")
            rc = wait_exit(p, 2)
            s.close()
            out, err = finish_log(p, log, d)
            if rc != 0 or out.count("INDTMF *") != 1:
                return "size %r: exit %r, %r" % (size, rc, out)
            if size is None:
                if os.path.exists(trace):
                    return "made the file by itself"
                continue
            with open(trace, "rb") as f:
                got = f.read()[size:].decode()
            if mode == 0o644:
                if got:
                    return "wrote keys to a file that others may read"
                continue
            if size == 0:
                rows = got.splitlines()
                if not rows[0].startswith("--- ") or len(rows) != 7:
                    return "rows %r" % rows
                if not re.fullmatch(r"\d+ ms  \d+ kB  0 lost  0 keys  \[DTMF\] Decode digit=10, coderType=8 status:0 playDtmf:1", rows[1]):
                    return "first row %r" % rows[1]
                if "1 keys" not in rows[2] or "status:256" not in rows[2]:
                    return "second row %r" % rows[2]
            elif not 0 < len(got) <= 300:
                return "%d bytes past the limit" % (len(got) - 300)
    finally:
        del os.environ["MODEMAUDIO_TRACE"]
        shutil.rmtree(d0)


@log_case("chip_log_missing")
def chip_log_missing():
    p, log, d, line = run_with_log("/nonexistent/log")
    if not line.startswith("READY "):
        return "bad line %r" % line
    s = socket.create_connection(("127.0.0.1", PORT), 2)
    ok = recv_n(s, 323 * 10, time.time() + 1.5)
    s.sendall(b"\x00\x00\x00")
    rc = wait_exit(p, 1)
    s.close()
    out, err = finish_log(p, log, d)
    if ok is None or rc != 0:
        return "sound %r, exit code %r" % (ok is not None, rc)
    if "chip log: No such file" not in err:
        return "not reported: %r" % err


@log_case("reader_dies_with_modemaudio")
def reader_dies_with_modemaudio():
    for sig in (signal.SIGTERM, signal.SIGKILL):
        p, log, d, line = run_with_log(None)
        log.open()
        log.noise(5000)
        kid = children(p.pid)
        held = [os.readlink("/proc/%d/fd/%d" % (kid[0], n)) for n in (0, 1, 2)]
        if held != ["/dev/null"] * 3:
            return "the reader holds adb's pipes: %r" % held
        p.send_signal(sig)
        rc = wait_exit(p, 2)
        ok = len(kid) == 1 and gone(kid[0])
        finish_log(p, log, d)
        if rc is None or not ok:
            return "signal %d: exit %r, reader %r still there" % (sig, rc, kid)


@log_case("sound_goes_on_without_reader")
def sound_goes_on_without_reader():
    # adb may start programs with SIGCHLD ignored; the report must not suffer
    for setup in (None, lambda: signal.signal(signal.SIGCHLD, signal.SIG_IGN)):
        p, log, d, line = run_with_log(None, setup=setup)
        log.open()
        kid = children(p.pid)[0]
        os.kill(kid, signal.SIGKILL)
        s = socket.create_connection(("127.0.0.1", PORT), 2)
        ok = recv_n(s, 323 * 20, time.time() + 1.5)
        s.sendall(b"\x00\x00\x00")
        rc = wait_exit(p, 1)
        s.close()
        out, err = finish_log(p, log, d)
        if ok is None or rc != 0:
            return "sound %r, exit code %r" % (ok is not None, rc)
        if "chip log: the reader stopped early" not in err:
            return "not reported: %r" % err


@log_case("keys_before_the_caller_are_dropped")
def keys_before_the_caller_are_dropped():
    p, log, d, line = run_with_log(None)
    log.open()
    log.noise(900000)
    log.key(9)
    log.noise(60000)
    time.sleep(0.3)
    s = socket.create_connection(("127.0.0.1", PORT), 2)
    recv_n(s, 323 * 6, time.time() + 1)
    log.key(1)
    log.noise(60000)
    recv_n(s, 323 * 10, time.time() + 1)
    s.sendall(b"\x00\x00\x00")
    wait_exit(p, 1)
    s.close()
    out, err = finish_log(p, log, d)
    got = [x for x in out if x.startswith("INDTMF")]
    if got != ["INDTMF 1"]:
        return "%r" % got


@log_case("silent_log_is_reported")
def silent_log_is_reported():
    """A log that is switched off must not look like "0 lost"."""
    p, log, d, line = run_with_log(None)
    log.open()
    s = socket.create_connection(("127.0.0.1", PORT), 2)
    time.sleep(0.2)
    s.sendall(b"\x00\x00\x00")
    rc = wait_exit(p, 1)
    s.close()
    out, err = finish_log(p, log, d)
    if rc != 0 or "chip log: empty" not in err or "lost" in err:
        return "exit code %r, %r" % (rc, err)


def other_ipv4():
    try:
        out = subprocess.run(["ip", "-4", "-o", "addr"], capture_output=True,
                             text=True).stdout
    except OSError:
        return None
    for ln in out.splitlines():
        m = re.search(r"inet (\d+\.\d+\.\d+\.\d+)", ln)
        if m and not m.group(1).startswith("127."):
            return m.group(1)
    return None


@case("loopback_only")
def loopback_only(p, pidf, line):
    ip = other_ipv4()
    if ip is None:
        return "SKIP loopback_only (no non-loopback IPv4 on this machine)"
    try:
        socket.create_connection((ip, PORT), 1).close()
    except OSError:
        return True
    return "connected to %s:%d" % (ip, PORT)


if not os.path.exists(BIN):
    print("missing", BIN)
    sys.exit(1)
for c in (ready_line, audio_flows, audio_in_odd_offsets, idle_exit, tcp_close_exit, sigterm_while_peer_not_reading, loopback_only,
          keys_from_chip_log, trace_only_when_switched_on, chip_log_missing, reader_dies_with_modemaudio, sound_goes_on_without_reader,
          silent_log_is_reported, keys_before_the_caller_are_dropped):
    c()
print("modemaudio_fake_test: %s" % ("FAILED" if fails else "ok"))
sys.exit(1 if fails else 0)
