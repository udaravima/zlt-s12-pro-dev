#!/usr/bin/env python3
"""modemaudio in fake mode: AudioSocket framing, exits, loopback-only bind."""
import os, socket, subprocess, sys, tempfile, time, re

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.environ.get("MODEMAUDIO_BIN", os.path.join(HERE, "bin", "modemaudio"))
PORT = 45800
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
    import signal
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
for c in (ready_line, audio_flows, audio_in_odd_offsets, idle_exit, tcp_close_exit, sigterm_while_peer_not_reading, loopback_only):
    c()
print("modemaudio_fake_test: %s" % ("FAILED" if fails else "ok"))
sys.exit(1 if fails else 0)
