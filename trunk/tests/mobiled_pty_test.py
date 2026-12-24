#!/usr/bin/env python3
"""mobiled integration test: a pty plays the modem, a TCP client plays trunkd.

Standard library only. Every path comes from this file's location, never the
cwd. Each case runs a fresh mobiled (sanitizer build tests/bin/mobiled) with
every MOBILED_* variable pointed at a fake or a temp path, so nothing touches
a real modem, adb, network interface or /tmp file. Numbers are fake.
"""
import os
import re
import select
import shutil
import signal
import socket
import subprocess
import tempfile
import termios
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
MOBILED = os.environ.get("MOBILED_BIN", os.path.join(HERE, "bin", "mobiled"))
FAKES = os.path.join(HERE, "fakes")
NUM = "0700000001"
TIMEOUT = 5.0


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Rig:
    """One mobiled with its pty modem, edge client and temp dir."""

    def __init__(self, fibre="up", lte="down", extra_env=None, old_flag=False):
        self.dir = tempfile.mkdtemp(prefix="mobiled-test-")
        self.ifstate = os.path.join(self.dir, "ifstate")
        os.mkdir(self.ifstate)
        self.set_links(fibre, lte)
        self.conf = os.path.join(self.dir, "mobiletrunk")
        with open(self.conf, "w") as f:
            f.write("config trunk 'main'\n\toption enabled '1'\n\toption fibre 'fibre_test'\n")
        self.fake_log = os.path.join(self.dir, "fake.log")
        open(self.fake_log, "w").close()
        self.calls = os.path.join(self.dir, "log", "calls.csv")
        self.flag = os.path.join(self.dir, "mobile-call")
        self.dryrun = os.path.join(self.dir, "dryrun")
        self.mrlock = os.path.join(self.dir, "modem-restart.lock")
        self.stderr_path = os.path.join(self.dir, "stderr.txt")
        self.port = free_port()
        # Keep the slave fd open for the whole run: with no slave open the
        # master reads EIO before mobiled has opened the tty.
        self.master, self.slave = os.openpty()
        self.tty = os.ttyname(self.slave)
        # mobiled opens the port by this link, so replug() can swap the pty
        self.tty_link = os.path.join(self.dir, "ttyUSB0")
        os.symlink(self.tty, self.tty_link)
        self.mbuf = b""
        if old_flag:   # left behind by an earlier mobiled, 3 h ago
            open(self.flag, "w").close()
            old = time.time() - 3 * 3600
            os.utime(self.flag, (old, old))
        self.edge = None
        self.ebuf = b""
        env = dict(os.environ)
        env.update({
            "MOBILED_TTY": self.tty_link,
            "MOBILED_PORT": str(self.port),
            "MOBILED_ADB": os.path.join(FAKES, "adb"),
            "MOBILED_NOTIFY": os.path.join(FAKES, "house-notify"),
            "MOBILED_IFSTATUS": os.path.join(FAKES, "ifstatus"),
            "MOBILED_IFUP": os.path.join(FAKES, "ifup"),
            "MOBILED_LOG": self.calls,
            "MOBILED_FLAG": self.flag,
            "MOBILED_DRYRUN": self.dryrun,
            "MOBILED_CONF": self.conf,
            "MOBILED_MRLOCK": self.mrlock,
            "MOBILED_PIDFILE": os.path.join(self.dir, "mobiled.pid"),
            "MOBILED_STDERR": "1",
            "FAKE_LOG": self.fake_log,
            "FAKE_IFSTATE": self.ifstate,
        })
        env.update(extra_env or {})
        self.err = open(self.stderr_path, "w")
        self.proc = subprocess.Popen([MOBILED], env=env, stdin=subprocess.DEVNULL,
                                     stdout=self.err, stderr=self.err,
                                     start_new_session=True)

    # ---- fakes' state ----
    def set_links(self, fibre, lte):
        for name, st in (("fibre_test", fibre), ("wwan_4", lte)):
            with open(os.path.join(self.ifstate, name), "w") as f:
                f.write(st + "\n")

    def fake_lines(self):
        with open(self.fake_log) as f:
            return [l.rstrip("\n").split("\t") for l in f if l.strip()]

    def wait_fake(self, pred, timeout=TIMEOUT):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for argv in self.fake_lines():
                if pred(argv):
                    return argv
            time.sleep(0.02)
        raise AssertionError("fake call not seen; log: %r" % self.fake_lines())

    def log_rows(self):
        if not os.path.exists(self.calls):
            return []
        with open(self.calls) as f:
            return [l.rstrip("\n") for l in f if l.strip()]

    def stderr(self):
        with open(self.stderr_path) as f:
            return f.read()

    def wait_stderr(self, text, timeout=TIMEOUT):
        end = time.monotonic() + timeout
        while text not in self.stderr():
            if time.monotonic() > end:
                raise AssertionError("%r not logged; stderr:\n%s" % (text, self.stderr()))
            time.sleep(0.02)

    def replug(self):
        """Unplug the modem (close the pty) and plug a new one in at the same path."""
        os.close(self.master)
        os.close(self.slave)
        self.master, self.slave = os.openpty()
        self.tty = os.ttyname(self.slave)
        os.unlink(self.tty_link)
        os.symlink(self.tty, self.tty_link)
        self.mbuf = b""

    # ---- modem side (pty master) ----
    def cmd(self, timeout=TIMEOUT):
        """Next command mobiled wrote to the modem, without its "\\r"."""
        end = time.monotonic() + timeout
        while b"\r" not in self.mbuf:
            left = end - time.monotonic()
            if left <= 0:
                raise AssertionError("no AT command within %.1fs (have %r)" % (timeout, self.mbuf))
            r, _, _ = select.select([self.master], [], [], left)
            if r:
                self.mbuf += os.read(self.master, 1024)
        line, _, self.mbuf = self.mbuf.partition(b"\r")
        return line.decode().strip("\n")

    def no_cmd(self, wait):
        """Assert mobiled writes nothing to the modem for `wait` seconds."""
        r, _, _ = select.select([self.master], [], [], wait)
        data = os.read(self.master, 1024) if r else b""
        if self.mbuf or data:
            raise AssertionError("unexpected modem bytes %r" % (self.mbuf + data))

    def modem(self, *lines):
        os.write(self.master, b"".join(b"\r\n" + l.encode() + b"\r\n" for l in lines))

    # ---- trunkd side (edge client) ----
    def connect(self):
        end = time.monotonic() + TIMEOUT
        while True:
            try:
                self.edge = socket.create_connection(("127.0.0.1", self.port), timeout=TIMEOUT)
                self.ebuf = b""
                return
            except OSError:
                if time.monotonic() > end:
                    raise
                time.sleep(0.05)

    def line(self, timeout=TIMEOUT):
        """Next edge line from mobiled, without its "\\n"."""
        end = time.monotonic() + timeout
        while b"\n" not in self.ebuf:
            left = end - time.monotonic()
            if left <= 0:
                raise AssertionError("no edge line within %.1fs (have %r)" % (timeout, self.ebuf))
            self.edge.settimeout(left)
            try:
                data = self.edge.recv(1024)
            except socket.timeout:
                continue
            if not data:
                raise AssertionError("edge closed by mobiled")
            self.ebuf += data
        line, _, self.ebuf = self.ebuf.partition(b"\n")
        return line.decode()

    def send(self, line):
        self.edge.sendall(line.encode() + b"\n")

    # ---- common sequences ----
    def startup(self, clcc=()):
        """Check the startup commands, answer them, connect and check the greeting."""
        got = [self.cmd(), self.cmd(), self.cmd()]
        assert got == ["AT+CLIP=1", "AT+CRC=1", "AT+CLCC"], got
        self.modem("OK", "OK", *clcc, "OK")

    def greeting(self, wan="fibre"):
        self.connect()
        got = [self.line(), self.line(), self.line()]
        assert got == ["HELLO 1", "STATE idle", "WAN " + wan], got

    def ring_and_answer(self):
        self.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
        assert self.line() == "STATE busy"
        assert self.line() == "RING " + NUM
        self.send("ANSWER 100")
        assert self.cmd() == "ATA"
        self.modem("^DSCI: 1,1,0,0,0,%s,161" % NUM)
        assert self.line() == "ACTIVE"

    def close(self):
        """SIGTERM, check a clean exit 0 and no sanitizer report, then clean up."""
        rc = None
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                rc = self.proc.wait(TIMEOUT)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        else:
            rc = self.proc.returncode
        try:
            os.killpg(self.proc.pid, signal.SIGKILL)   # leftover fake adb children
        except ProcessLookupError:
            pass
        self.err.close()
        err = self.stderr()
        for fd in (self.master, self.slave):
            try:
                os.close(fd)
            except OSError:
                pass
        if self.edge:
            self.edge.close()
        shutil.rmtree(self.dir, ignore_errors=True)
        return rc, err


def after_call_under_lock():
    """End a call with WWAN down on three rigs at once, one per age of the
    modem-restart lock at the 30 s check, so the tests share one wait."""
    rigs, res = {}, {}
    try:
        for case in ("new", "stale", "future"):
            r = rigs[case] = Rig()
            r.startup()
            r.greeting()
            r.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
            r.modem("NO CARRIER")
            while r.line() != "STATE idle":   # the call has ended
                pass
            os.mkdir(r.mrlock)
            if case != "new":   # over 600 s old, or ahead, when the check reads it
                check = time.time() + 30
                # 606, not 601: 5 s spare in case this test lags mobiled's timer
                mtime = check - 606 if case == "stale" else check + 606
                os.utime(r.mrlock, (mtime, mtime))
        for case, r in rigs.items():
            r.wait_stderr("after call:", timeout=35)
            res[case] = [a for a in r.fake_lines() if a[0] == "ifup"]
    finally:
        closed = {case: r.close() for case, r in rigs.items()}
    return {case: (ifups,) + closed[case] for case, ifups in res.items()}


class MobiledPty(unittest.TestCase):
    after_call = None   # result or exception of the one shared run

    def setUp(self):
        self.r = Rig()

    def tearDown(self):
        self.check_closed(*self.r.close())

    def check_closed(self, rc, err):
        for bad in ("AddressSanitizer", "LeakSanitizer", "runtime error"):
            self.assertNotIn(bad, err, err)
        self.assertEqual(rc, 0, "mobiled exit status on SIGTERM; stderr:\n" + err)
        # P12/R15: a full number only ever appears in the call-log fallback line.
        for l in err.splitlines():
            if "call-log fallback" not in l:
                self.assertIsNone(re.search(r"\d{7}", l), "unmasked number in log: " + l)

    def after_call_case(self, case):
        """(ifup calls, log) of one rig of after_call_under_lock()."""
        self.r.startup()   # so tearDown's SIGTERM finds a running mobiled
        if MobiledPty.after_call is None:
            try:
                MobiledPty.after_call = after_call_under_lock()
            except Exception as e:   # don't wait 30 s again in the next test
                MobiledPty.after_call = e
        if isinstance(MobiledPty.after_call, Exception):
            raise MobiledPty.after_call
        ifups, rc, err = MobiledPty.after_call[case]
        self.check_closed(rc, err)
        return ifups, err

    def test_no_redial_during_modem_restart(self):
        ifups, err = self.after_call_case("new")
        self.assertEqual(ifups, [], err)
        self.assertIn("after call: modem restart running; no ifup", err)

    def test_redial_with_stale_lock(self):
        ifups, err = self.after_call_case("stale")
        self.assertEqual(ifups, [["ifup", "wwan"]], err)

    def test_redial_with_future_lock(self):
        ifups, err = self.after_call_case("future")
        self.assertEqual(ifups, [["ifup", "wwan"]], err)

    def test_startup_commands(self):
        r = self.r
        r.startup()
        r.greeting("fibre")

    def test_startup_leftover_call(self):
        r = self.r
        open(r.flag, "w").close()
        r.startup(clcc=('+CLCC: 1,1,0,0,0,"0700000003",129',))
        self.assertEqual(r.cmd(), "ATH")
        r.wait_fake(lambda a: a == ["adb", "shell", "kill $(cat /run/modemaudio.pid)"])
        end = time.monotonic() + TIMEOUT
        while os.path.exists(r.flag) and time.monotonic() < end:
            time.sleep(0.02)
        self.assertFalse(os.path.exists(r.flag))
        r.wait_stderr("LTE check in 30 s")   # M10: like any call end (R19)
        r.greeting("fibre")

    def test_incoming_answered(self):
        r = self.r
        r.startup()
        r.greeting()
        r.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.line(), "RING " + NUM)
        self.assertTrue(os.path.exists(r.flag))
        # The adb fake prints READY at once, so ANSWER leads straight to ATA.
        r.wait_fake(lambda a: a[:3] == ["adb", "shell", "/mnt/userdata/trunk/modemaudio"])
        r.send("ANSWER 100")
        self.assertEqual(r.cmd(), "ATA")
        r.modem("^DSCI: 1,1,0,0,0,%s,161" % NUM)
        self.assertEqual(r.line(), "ACTIVE")
        r.modem("^DSCI: 1,1,6,0,0,%s,161,,16" % NUM)
        self.assertEqual(r.line(), "END 16")
        self.assertEqual(r.line(), "STATE idle")
        self.assertFalse(os.path.exists(r.flag))
        rows = r.log_rows()
        self.assertEqual(len(rows), 1, rows)
        self.assertRegex(rows[0], r"^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d,in,%s,100,answered,\d+,16,$" % NUM)
        fl = r.fake_lines()
        self.assertIn(["adb", "forward", "tcp:4580", "tcp:4580"], fl)
        self.assertIn(["adb", "shell", "/mnt/userdata/trunk/modemaudio", "4580", "pcm", "14400", "120"], fl)
        self.assertLess(fl.index(["adb", "forward", "tcp:4580", "tcp:4580"]),
                        fl.index(["adb", "shell", "/mnt/userdata/trunk/modemaudio", "4580", "pcm",
                                  "14400", "120"]))
        # TM_AUDIO_KILL (2 s after the end): the fake modemaudio never exits by
        # itself, so mobiled kills it on the modem by the READY pid.
        r.wait_fake(lambda a: a == ["adb", "shell", "kill", "4242"], timeout=4)
        # R15: the log shows the number masked.
        self.assertIn("*******001", r.stderr())

    def test_keys_stay_out_of_the_log(self):
        self.r.close()
        d = tempfile.mkdtemp(prefix="mobiled-say-")
        say = os.path.join(d, "say")
        try:
            r = self.r = Rig(extra_env={"FAKE_ADB_SAY": say})
            r.startup()
            r.greeting()
            r.ring_and_answer()
            with open(say + ".new", "w") as f:
                f.write("INDTMF 5\nINDTMF #\nmodemaudio: DTMF 8\n")
            os.rename(say + ".new", say)
            self.assertEqual(r.line(), "INDTMF 5")    # trunkd gets the real keys
            self.assertEqual(r.line(), "INDTMF #")
            r.send("DTMF 7")
            self.assertEqual(r.cmd(), "AT+VTS=7")     # and so does the modem
            r.wait_stderr("modem > AT+VTS=?")
            r.wait_stderr("modemaudio: DTMF ?")
            log = r.stderr()
            self.assertEqual(log.count("edge > INDTMF ?"), 2, log)
            self.assertIn("edge < DTMF ?", log)
            self.assertIsNone(re.search(r"DTMF [0-9*#]|VTS=[0-9*#]", log), log)
        finally:
            shutil.rmtree(d)

    def test_missed_mail_argv(self):
        r = self.r
        r.startup()
        r.greeting()
        r.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.line(), "RING " + NUM)
        r.modem("NO CARRIER")
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        argv = r.wait_fake(lambda a: a[0] == "house-notify")
        self.assertEqual(argv[:4], ["house-notify", "notice", "missed-call", "0"])
        self.assertEqual(len(argv), 6, argv)
        self.assertEqual(argv[4], "Missed call from " + NUM)
        self.assertRegex(argv[5], r"^Missed call on the mobile line at \d{4}-\d\d-\d\d \d\d:\d\d:\d\d "
                                  r"from %s\.$" % NUM)
        rows = r.log_rows()
        self.assertEqual(len(rows), 1, rows)
        self.assertRegex(rows[0], r",in,%s,-,missed,0,-,$" % NUM)

    def test_trunkd_disconnect_mid_call(self):
        r = self.r
        r.startup()
        r.greeting()
        r.ring_and_answer()
        r.edge.close()
        r.edge = None
        self.assertEqual(r.cmd(), "ATH")
        # The release line ends the call; a new trunkd sees an idle line.
        r.modem("^DSCI: 1,1,6,0,0,%s,161,,16" % NUM)
        end = time.monotonic() + TIMEOUT
        while not r.log_rows() and time.monotonic() < end:
            time.sleep(0.02)
        self.assertRegex(r.log_rows()[0], r",in,%s,100,answered," % NUM)
        r.greeting("fibre")

    def test_pty_closed_mid_call(self):
        r = self.r
        r.startup()
        r.greeting()
        r.ring_and_answer()
        os.close(r.master)
        os.close(r.slave)
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        self.assertFalse(os.path.exists(r.flag))
        rows = r.log_rows()
        self.assertEqual(len(rows), 1, rows)
        self.assertRegex(rows[0], r",in,%s,100,failed,\d+,-,$" % NUM)
        # Still alive and serving the edge with the port gone. A dial cannot
        # reach the modem, so it ends at once, logged (P42): no call starts.
        r.send("DIAL 0700000002 100")
        self.assertEqual(r.line(), "END -")
        self.assertRegex(r.log_rows()[1], r",out,0700000002,100,failed,0,-,modem-reset$")

    def test_back_to_back_calls(self):
        """P17/P24: a new call kills the last call's still-running modemaudio
        at once; the last call's TM_AUDIO_KILL then leaves the new one alone."""
        r = self.r
        r.startup()
        r.greeting()
        ma = ["adb", "shell", "/mnt/userdata/trunk/modemaudio", "4580", "pcm", "14400", "120"]

        def kills():
            return [a for a in r.fake_lines() if a[:2] == ["adb", "shell"] and a[2].startswith("kill")]

        r.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.line(), "RING " + NUM)
        r.modem("NO CARRIER")
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        self.assertEqual(r.cmd(), "ATH")   # P41: an id-less end is made sure of
        r.modem("^DSCI: 2,1,4,0,0,0700000002,161")
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.line(), "RING 0700000002")
        # The fake logs from its own process: wait for the second start.
        end = time.monotonic() + TIMEOUT
        while r.fake_lines().count(ma) < 2 and time.monotonic() < end:
            time.sleep(0.02)
        fl = r.fake_lines()
        starts = [i for i, a in enumerate(fl) if a == ma]
        self.assertEqual(len(starts), 2, fl)
        self.assertEqual(len(kills()), 1, fl)
        self.assertLess(fl.index(kills()[0]), starts[1])
        time.sleep(2.5)   # past call 1's TM_AUDIO_KILL
        self.assertEqual(len(kills()), 1, r.fake_lines())
        r.send("ANSWER 100")   # call 2's READY reached the machine
        self.assertEqual(r.cmd(), "ATA")

    def test_wan_signal(self):
        r = self.r
        r.startup()
        r.greeting("fibre")
        r.set_links("down", "up")
        os.kill(r.proc.pid, signal.SIGUSR1)
        self.assertEqual(r.line(), "WAN lte")
        r.set_links("down", "down")
        os.kill(r.proc.pid, signal.SIGUSR1)
        self.assertEqual(r.line(), "WAN none")

    def test_dial_out(self):
        r = self.r
        r.startup()
        r.greeting()
        r.send("DIAL 0700000002 100")
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.cmd(), "ATD0700000002;")
        r.modem("^DSCI: 1,0,3,0,0,0700000002,129")
        self.assertEqual(r.line(), "ALERTING")
        r.send("HANGUP")
        self.assertEqual(r.cmd(), "ATH")
        r.modem("NO CARRIER")
        self.assertEqual(r.cmd(), "ATH")   # P41: an id-less end is made sure of
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        self.assertRegex(r.log_rows()[0], r",out,0700000002,100,no-answer,0,-,$")

    def test_dial_dryrun(self):
        r = self.r
        r.startup()
        r.greeting()
        open(r.dryrun, "w").close()
        r.send("DIAL 0700000002 100")
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        r.no_cmd(0.3)   # R7: no ATD
        self.assertRegex(r.log_rows()[0], r",out,0700000002,100,failed,0,-,dryrun$")
        self.assertIn("would dial *******002", r.stderr())

    def test_dial_rule_refused(self):
        """mobiled enforces dial_classify on the edge socket (toll-fraud guard)."""
        r = self.r
        r.startup()
        r.greeting()
        for bad in ("00990700000001", "+94700000001", "1234"):
            r.send("DIAL %s 100" % bad)
            self.assertEqual(r.line(), "END -")
        r.no_cmd(0.3)   # no ATD ever sent
        rows = r.log_rows()
        self.assertEqual(len(rows), 3, rows)
        self.assertRegex(rows[0], r",out,00990700000001,100,refused-rule,0,-,$")
        self.assertRegex(rows[1], r",out,\+94700000001,100,refused-rule,0,-,$")
        self.assertRegex(rows[2], r",out,1234,100,refused-rule,0,-,$")
        self.assertIn("dial refused by rule", r.stderr())
        # Updating emergency list in UCI is picked up on the next DIAL; dryrun avoids ATD.
        with open(r.conf, "a") as f:
            f.write("\tlist emergency '9999'\n")
        open(r.dryrun, "w").close()
        r.send("DIAL 9999 100")
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        self.assertRegex(r.log_rows()[3], r",out,9999,100,failed,0,-,dryrun$")

    # ---- the fix wave's cases (final review C1, I1, I2, M7, M9) ----

    def test_hangup_write_stalls(self):
        """C1: an ATH the port does not take within 1 s counts as a lost
        port: the call ends failed at once (before, the ATH was dropped
        and R8 logged it answered after 5 s, with the call still up), and
        the reopen's +CLCC check sends the ATH that got stuck."""
        r = self.r
        r.startup()
        r.greeting()
        r.ring_and_answer()
        termios.tcflow(r.slave, termios.TCOOFF)   # the port stops taking bytes
        r.send("HANGUP")
        self.assertEqual(r.line(timeout=3), "END -")
        self.assertEqual(r.line(), "STATE idle")
        self.assertRegex(r.log_rows()[0], r",in,%s,100,failed,\d+,-,$" % NUM)
        self.assertFalse(os.path.exists(r.flag))
        termios.tcflow(r.slave, termios.TCOON)
        os.kill(r.proc.pid, signal.SIGUSR2)       # hotplug: reopen and probe
        self.assertEqual([r.cmd(), r.cmd(), r.cmd()], ["AT+CLIP=1", "AT+CRC=1", "AT+CLCC"])
        r.modem("OK", "OK", '+CLCC: 1,1,0,0,0,"%s",161' % NUM, "OK")
        self.assertEqual(r.cmd(), "ATH")

    def test_r8_ath_and_recheck(self):
        """C1/P41: ATH gets no release line: R8 sends ATH again and ends the
        call; 2 s later AT+CLCC, and a listed call that is not ringing or
        waiting gets one more ATH (a waiting one never does, P21)."""
        r = self.r
        r.startup()
        r.greeting()
        r.ring_and_answer()
        r.send("HANGUP")
        self.assertEqual(r.cmd(), "ATH")
        self.assertEqual(r.cmd(timeout=6.5), "ATH")   # R8, 5 s later
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        self.assertEqual(r.cmd(timeout=3.5), "AT+CLCC")
        r.modem('+CLCC: 2,1,5,0,0,"0700000002",161', '+CLCC: 1,1,0,0,0,"%s",161' % NUM, "OK")
        self.assertEqual(r.cmd(), "ATH")
        r.no_cmd(0.5)

    def test_dial_during_reprobe(self):
        """I1/P42: while the port is gone, or reopened and still being
        probed, a DIAL ends at once with a row and never reaches the modem."""
        r = self.r
        r.startup()
        r.greeting()
        r.replug()
        r.wait_stderr("modem port lost")
        r.send("DIAL 0700000002 100")
        self.assertEqual(r.line(), "END -")
        os.kill(r.proc.pid, signal.SIGUSR2)       # hotplug: reopen, drain, probe
        self.assertEqual([r.cmd(), r.cmd(), r.cmd()], ["AT+CLIP=1", "AT+CRC=1", "AT+CLCC"])
        r.send("DIAL 0700000003 100")             # inside the probe
        self.assertEqual(r.line(), "END -")
        r.no_cmd(0.3)                             # no ATD
        r.modem("OK", "OK", "OK")                 # probe over
        time.sleep(0.2)
        r.send("DIAL 0700000004 100")
        self.assertEqual(r.line(), "STATE busy")
        self.assertEqual(r.cmd(), "ATD0700000004;")
        rows = r.log_rows()
        self.assertRegex(rows[0], r",out,0700000002,100,failed,0,-,modem-reset$")
        self.assertRegex(rows[1], r",out,0700000003,100,failed,0,-,modem-reset$")

    def test_ring_before_slow_adb(self):
        """I2/P43: RING reaches trunkd at once, even while adb forward takes
        seconds (a cold adb server); the house must start ringing."""
        self.r.close()
        self.r = r = Rig(extra_env={"FAKE_ADB_SLEEP_FORWARD": "3"})
        r.startup()
        r.greeting()
        r.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
        self.assertEqual(r.line(timeout=1), "STATE busy")
        self.assertEqual(r.line(timeout=1), "RING " + NUM)
        r.wait_fake(lambda a: a[:3] == ["adb", "shell", "/mnt/userdata/trunk/modemaudio"])

    def test_stop_mid_call_logs_the_call(self):
        """M7: mobiled stopped mid-call still hangs up, tells trunkd and
        writes the row (every mobile-line call is on the Calls page)."""
        r = self.r
        r.startup()
        r.greeting()
        r.ring_and_answer()
        r.proc.send_signal(signal.SIGTERM)
        self.assertEqual(r.cmd(), "ATH")
        self.assertEqual(r.line(), "END -")
        self.assertEqual(r.line(), "STATE idle")
        self.assertEqual(r.proc.wait(TIMEOUT), 0)
        self.assertFalse(os.path.exists(r.flag))
        rows = r.log_rows()
        self.assertEqual(len(rows), 1, rows)
        self.assertRegex(rows[0], r",in,%s,100,failed,\d+,-,$" % NUM)

    def test_flag_fresh(self):
        """M9: a flag left by an earlier mobiled is removed at start, and a
        call's flag is fresh even if an old one is still there (lte-standby
        takes a flag older than 2 h for stale)."""
        self.r.close()
        self.r = r = Rig(old_flag=True)
        r.startup()
        r.greeting()
        self.assertFalse(os.path.exists(r.flag))
        open(r.flag, "w").close()
        old = time.time() - 3 * 3600
        os.utime(r.flag, (old, old))
        r.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
        self.assertEqual(r.line(), "STATE busy")
        self.assertGreater(os.stat(r.flag).st_mtime, time.time() - 60)

    def test_flag_is_always_our_own_file(self):
        """A file, link or folder already at the flag's place is replaced, not reused:
        it could belong to another program, and the readers (lte-standby,
        modem-restart) count only a plain file owned by root."""
        r = self.r
        r.startup()
        r.greeting()
        kept = r.flag + ".planted"
        open(kept, "w").close()
        def folder(_, path):    # unlink() can't remove this one
            os.makedirs(os.path.join(path, "inside"))
        for plant in (os.link, os.symlink, folder):
            with self.subTest(plant.__name__):
                plant(kept, r.flag)
                r.modem("^DSCI: 1,1,4,0,0,%s,161" % NUM)
                self.assertEqual(r.line(), "STATE busy")
                self.assertEqual(r.line(), "RING " + NUM)
                self.assertFalse(os.path.islink(r.flag))
                self.assertTrue(os.path.isfile(r.flag))
                self.assertFalse(os.path.samefile(r.flag, kept))
                r.modem("^DSCI: 1,1,6,0,0,%s,161,,16" % NUM)
                self.assertEqual(r.line(), "END 16")
                self.assertEqual(r.line(), "STATE idle")
                self.assertFalse(os.path.lexists(r.flag))

    def test_idle_no_wakeups(self):
        r = self.r
        r.startup()
        r.greeting()
        time.sleep(0.5)

        def switches():
            with open("/proc/%d/status" % r.proc.pid) as f:
                for l in f:
                    if l.startswith("voluntary_ctxt_switches:"):
                        return int(l.split()[1])
            raise AssertionError("no voluntary_ctxt_switches")

        before = switches()
        time.sleep(3)
        after = switches()
        self.assertLessEqual(after - before, 2, "mobiled woke %d times while idle" % (after - before))


if __name__ == "__main__":
    if not os.access(MOBILED, os.X_OK):
        raise SystemExit("FAIL: %s not built" % MOBILED)
    unittest.main(verbosity=2)
