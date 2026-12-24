#!/usr/bin/env python3
"""Extension 880, from the SIM line to the phone menu, with a real Asterisk.

Real are Asterisk (the one installed on this PC, started privately), the
dialplan and passwords that `trunk-setup apply` writes, trunkd and housecall
(the sanitizer builds, or TRUNKD_BIN and HOUSECALL_BIN). This file plays
mobiled (the keys of the caller), modemaudio (the caller's ear) and slicctl
(the bell of the house phone).

Everything runs in a network of its own (unshare): nothing from outside can
reach it, and the fixed ports of the router, 4580 to 4583, are free there even
when several of these run at once. Numbers are fake; PINs are random.
"""
import array
import concurrent.futures
import os
import queue
import random
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time
import unittest

import housecall_test as ht
from housecall_test import until

HERE = ht.HERE
TRUNK = os.path.join(HERE, "..")
FXS = os.path.join(TRUNK, "..", "fxs")
TRUNKD = os.environ.get("TRUNKD_BIN", os.path.join(HERE, "bin", "trunkd"))
MINI = os.path.join(HERE, "fixtures", "asterisk-mini")
ASTERISK = shutil.which("asterisk", path=os.environ.get("PATH", "") + ":/usr/sbin")
MODULES = "/usr/lib/asterisk/modules"
# Asterisk doesn't start without the documentation of its settings
DOCS = [d for d in ("/var/lib/asterisk/documentation", "/usr/share/asterisk/documentation") if os.path.isdir(d)]
PROMPTS = ("extension", "beep", "pls-hold-while-try")     # what trunkd says before 880
SILENCE = b"\x10\x01\x40" + bytes(320)


def listen(port):
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", port))
    s.listen(2)
    return s


def shut(s):
    """also if a thread waits in it: close() alone would leave the port taken"""
    try:
        s.shutdown(socket.SHUT_RDWR)
    except OSError:
        pass
    s.close()


def background(work, *args):
    threading.Thread(target=work, args=args, daemon=True).start()


class Line:
    """mobiled and modemaudio: the SIM card's end of a call"""

    def __init__(self, clips):
        self.clips = clips
        self.edge, self.media = listen(4581), listen(4580)
        self.trunkd = self.ear = None
        self.said = queue.Queue()       # what trunkd tells mobiled
        background(self._edge)
        background(self._media)

    def _edge(self):
        self.trunkd = self.edge.accept()[0]
        self.tell("HELLO 1", "STATE idle", "WAN fibre")
        try:
            for line in self.trunkd.makefile():
                self.said.put(line.strip())
        except OSError:
            pass

    def _media(self):
        while True:
            try:
                s = self.media.accept()[0]
            except OSError:
                return
            if s.recv(19, socket.MSG_WAITALL)[:3] != b"\1\0\x10":
                raise AssertionError("no ID first")
            self.ear = ht.Caller(0, self.clips, sock=s)
            background(self._sound, s)

    def _sound(self, s):
        """the caller's side is never quiet: modemaudio sends without a pause"""
        at = time.monotonic()
        try:
            while True:
                s.sendall(SILENCE)
                at += 0.02
                time.sleep(max(0, at - time.monotonic()))
        except OSError:
            pass

    def tell(self, *lines):
        self.trunkd.sendall(b"".join(l.encode() + b"\n" for l in lines))

    def keys(self, keys):
        """all in one packet"""
        self.tell(*("INDTMF " + k for k in keys))

    def expect(self, line, timeout=5):
        got = self.said.get(timeout=timeout)
        if got != line:
            raise AssertionError("trunkd told mobiled %r, not %r" % (got, line))

    def close(self):
        for s in (self.edge, self.media, self.trunkd, self.ear and self.ear.s):
            if s:
                shut(s)


class Tap:
    """Between Asterisk and housecall: hands everything on, and notes the keys."""

    def __init__(self, port):
        self.port = port
        self.keys, self.at = "", []
        self.calls = self.ended = 0
        self.door = listen(4583)
        background(self._accept)

    def _accept(self):
        while True:
            try:
                a = self.door.accept()[0]
            except OSError:
                return
            self.calls += 1
            background(self._call, a)

    def _call(self, asterisk):
        with asterisk, socket.create_connection(("127.0.0.1", self.port)) as housecall:
            back = threading.Thread(target=self._copy, args=(housecall, asterisk), daemon=True)
            back.start()
            self._copy(asterisk, housecall, self._note)
            back.join()
        self.ended += 1

    def _copy(self, a, b, note=lambda data: b""):
        data = b""
        try:
            while more := a.recv(4096):
                b.sendall(more)
                data = note(data + more)
            b.shutdown(socket.SHUT_WR)
        except OSError:
            pass

    def _note(self, data):
        """the frames that are complete; what is left comes back"""
        while len(data) >= 3 and len(data) >= 3 + (size := int.from_bytes(data[1:3], "big")):
            if data[0] == 3:
                self.keys += data[3:3 + size].decode()
                self.at.append(time.monotonic())
            data = data[3 + size:]
        return data


class House(ht.Service):
    maxDiff = None

    def setUp(self):
        super().setUp()
        for name in PROMPTS:
            self.clips[name] = 1000 + len(self.clips)
        self.asterisk = self.trunkd = self.tap = None
        self.line = Line(self.clips)
        self.addCleanup(self.line.close)
        self.addCleanup(self.show_logs)
        self.write(self.conf, "config trunk 'main'\n\toption enabled '1'\n\toption house_menu '1'\n"
                   "\tlist direct_allow '%s'\n\tlist direct_allow '%s'\n" % (self.ANNA, self.BEN))
        self.root = self.path("root")
        self.etc = os.path.join(self.root, "etc", "asterisk")
        self.setup_asterisk()

    # --- the parts ---

    def slic(self, name):
        return self.path("slic." + name)

    def setup_asterisk(self):
        """the house's own dialplan, and what trunk-setup makes of it"""
        r = self.root
        os.mkdir(self.path("bin"))
        for d in (self.etc, "etc/init.d", "usr/sbin", "usr/share/mobiletrunk", "usr/lib/asterisk", "ast/sounds/en"):
            os.makedirs(os.path.join(r, d))
        os.symlink(MODULES, os.path.join(r, MODULES[1:]))
        os.symlink(DOCS[0], os.path.join(r, "ast/documentation"))
        for f in ("usr/sbin/mobiled", "usr/sbin/trunkd", "usr/sbin/housecall", "usr/share/mobiletrunk/modemaudio"):
            self.write(os.path.join(r, f), "")
        for s in ("mobiled", "trunkd", "housecall"):
            self.write(os.path.join(r, "etc/init.d", s), "#!/bin/sh\n", 0o755)
        shutil.copy(os.path.join(TRUNK, "asterisk", "extensions_mobiletrunk.conf.in"),
                    os.path.join(r, "usr/share/mobiletrunk"))
        for f in os.listdir(MINI):
            with open(os.path.join(MINI, f)) as src:
                text = src.read().replace("@DIR@", r).replace("@MODULES@", MODULES)
            self.write(os.path.join(self.etc, f), text)
        shutil.copy(os.path.join(HERE, "fixtures", "asterisk", "ari.conf"), self.etc)
        # numbers of the owner: a phone whose number is an attack, and an inside phone
        self.write(os.path.join(self.etc, "extensions_local.conf"),
                   "[house-local]\n"
                   "exten => 811,1,Set(CALLERID(num)=0700000001\\;touch attacked\\;)\n"
                   " same => n,Goto(880,1)\n")
        with open(os.path.join(FXS, "asterisk", "pjsip.conf")) as f:
            text = f.read()
        for name, value in (("IP", "127.0.0.1"), ("NET", "127.0.0.1"), ("MASK", "255.255.255.255")):
            text = text.replace("@LAN_%s@" % name, value)
        self.write(os.path.join(self.etc, "pjsip.conf"), text)
        self.write(os.path.join(self.etc, "pjsip_local.conf"), "[204](lan-endpoint)\naors=204\n[204](lan-aor)\n")
        with open(os.path.join(FXS, "asterisk", "extensions.conf")) as f:
            text = f.read()
        self.assertEqual(text.count("=/var/run/slic."), 3)
        self.write(os.path.join(self.etc, "extensions.conf"),
                   text.replace("=/var/run/slic.", "=" + self.slic("")))
        # trunk-setup's `asterisk` is the private one (which doesn't run yet)
        self.write(self.path("bin/asterisk"), '#!/bin/sh\nexec "%s" -C "%s" "$@"\n'
                   % (ASTERISK, os.path.join(self.etc, "asterisk.conf")), 0o755)
        self.trunk_setup("apply")
        self.dialplan = os.path.join(self.etc, "extensions_mobiletrunk.conf")
        self.program("/usr/sbin/housecall", ht.HOUSECALL)

        for name in PROMPTS:
            with open(os.path.join(r, "ast/sounds/en", name + ".sln"), "wb") as f:
                f.write(array.array("h", [self.clips[name]] * 1600).tobytes())
        self.write(self.slic("state"), "state=idle\n")
        os.mkfifo(self.slic("ctl"))
        self.bell = os.open(self.slic("ctl"), os.O_RDWR | os.O_NONBLOCK)
        self.addCleanup(os.close, self.bell)

    def trunk_setup(self, what):
        env = dict(os.environ, ROOT=self.root, FAKE_LOG=self.path("setup.log"),
                   PATH=":".join((self.path("bin"), os.path.join(HERE, "fakes"), os.environ["PATH"])))
        r = subprocess.run(["sh", os.path.join(TRUNK, "trunk-setup"), what], env=env,
                           capture_output=True, text=True, timeout=20)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def program(self, old, new):
        """Asterisk runs this program as the door"""
        with open(self.dialplan) as f:
            text = f.read()
        self.assertEqual(text.count(old + " door "), 1)
        self.write(self.dialplan, text.replace(old + " door ", new + " door "))

    def spawn(self, log, argv, **env):
        with open(self.path(log), "ab") as out:
            p = subprocess.Popen(argv, env=dict(self.env, **env), cwd=self.dir, stdin=subprocess.DEVNULL,
                                 stdout=out, stderr=out)
        self.procs.append(p)
        return p

    def start(self, menu=True):
        """trunkd first: Asterisk connects to it once, then again only after 5 s"""
        self.trunkd = self.spawn("trunkd.txt", [TRUNKD], TRUNKD_CONF=self.conf, TRUNKD_STDERR="1",
                                 TRUNKD_WSCONF=os.path.join(self.etc, "websocket_client.conf"))
        until(lambda: self.line.trunkd, "trunkd on the edge")
        self.asterisk = self.spawn("asterisk.txt", [ASTERISK, "-C", os.path.join(self.etc, "asterisk.conf"), "-f"])
        if menu:
            self.serve()
            self.tap = Tap(self.port)
            self.addCleanup(shut, self.tap.door)
        until(lambda: "ARI app registered" in self.logs() and "Asterisk Ready" in self.logs(), self.logs, 20)
        self.only_on_this_machine()

    def only_on_this_machine(self):
        """no way out of this network, and none in"""
        self.assertEqual([name for _, name in socket.if_nameindex()], ["lo"])
        for kind in ("tcp", "tcp6"):
            for row in self.read("/proc/net/" + kind).decode().splitlines()[1:]:
                self.assertRegex(row.split()[1], r"\A(0{24}|0{16}FFFF0000)?0100007F:", kind)

    def cli(self, command):
        r = subprocess.run([self.path("bin/asterisk"), "-rx", command], capture_output=True, text=True, timeout=20)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout

    def logs(self):
        return "\n".join((self.read(self.path(f)) or b"").decode() for f in
                         ("trunkd.txt", "asterisk.txt", "root/ast/messages", "stderr.txt"))

    def show_logs(self):
        if not self._outcome.success:
            print(self.logs(), file=sys.stderr)

    # --- a call ---

    def ring(self, num=ht.Service.ANNA):
        self.line.tell("RING " + num)
        self.line.expect("ANSWER direct")
        self.line.tell("ACTIVE")
        until(lambda: self.line.ear, self.logs)
        self.callers.append(self.line.ear)
        return self.line.ear

    def bell_line(self):
        """what the dialplan asks slicctl for"""
        said = []

        def more():
            try:
                said.append(os.read(self.bell, 4096).decode())
            except BlockingIOError:
                pass
            return "".join(said).endswith("\n")
        until(more, self.logs)
        return "".join(said)

    def bell_rings(self, num, in_the_menu=0):
        said = self.bell_line()
        self.assertRegex(said, r"\Acall [0-9a-f-]{36} 45 %s \n\Z" % re.escape(num))
        self.assertEqual(self.tap.calls if self.tap else 0, in_the_menu)
        return said.split()[1]

    def anna(self):
        """a PIN with doubled digits, for a phone outside and one in the house"""
        a, b, c = random.sample("0123456789", 3)
        pin = a + a + b + b + b + c + a + a
        self.pins.append(pin)
        self.add(name="Anna", phones=self.ANNA + ",204", pin=pin)
        return pin

    def no_channel_left(self):
        until(lambda: "\n0 active channels" in self.cli("core show channels"), self.logs, 2)

    def originate(self, number):
        """a call that doesn't come from the SIM line"""
        self.cli("channel originate Local/%s@house-local/n application Wait 20" % number)

    # --- the tests ---

    def test_sim_caller_gets_in(self):
        pin = self.anna()
        self.start()
        c = self.ring()
        c.wait_for("extension")
        self.line.keys("880")
        c.wait_for("greet")
        self.line.keys(pin + "#")
        c.wait_for("menu_restart")
        heard = c.heard()
        self.assertEqual(heard[heard.index("greet"):], ["greet"] + self.STATUS + ["menu_restart"])
        self.wait_rows(("Anna", self.ANNA, "status", "heard"))

    def test_keys_in_order(self):
        """typed faster than Asterisk hands them on (about 0.3 s each)"""
        pin = self.anna()
        self.start()
        c = self.ring()
        self.line.keys("880")
        c.wait_for("greet")
        keys = pin + "#**" + "1" + pin + "#"
        for key in keys:
            self.line.keys(key)
            time.sleep(0.1)
        c.wait_for("will_restart", 10)
        self.assertEqual(self.tap.keys, keys)

    def at_once(self, kept, hold=False):
        """880, the PIN and # in one go. kept: how many of the 9 keys after 880
        trunkd gets before 880 answers; the others follow right after that"""
        keys = self.anna() + "#"
        self.start()
        c = self.ring()
        if hold:
            self.addCleanup(self.proc.send_signal, signal.SIGCONT)
            self.hold()
        self.line.keys("880" + keys[:kept])
        until(lambda: self.tap.calls, self.logs)
        if keys[kept:]:
            self.line.keys(keys[kept:])
        else:
            # on a slow PC the menu is reached before trunkd has built the bridge
            until(lambda: "POST bridges " in self.logs(), self.logs)
            log = self.logs()
            self.assertLess(log.rindex("INDTMF ?"), log.index("POST bridges "), "not kept")
        if hold:
            until(lambda: len(self.tap.keys) >= len(keys), lambda: "9 keys, not " + self.tap.keys)
            self.assertNotIn("greet", c.heard())
            self.proc.send_signal(signal.SIGCONT)
        c.wait_for("menu_restart")
        self.assertEqual(self.tap.keys, keys)
        self.wait_rows(("Anna", self.ANNA, "status", "heard"))

    def test_all_keys_at_once(self):
        self.at_once(9)

    def test_all_keys_at_once_around_the_answer(self):
        self.at_once(4)

    def test_all_keys_before_the_menu_talks(self):
        """housecall is held still until Asterisk has sent every key"""
        self.at_once(9, hold=True)

    def test_house_phone_rings_instead(self):
        """housecall isn't running"""
        self.start(menu=False)
        self.ring()
        self.line.keys("880")
        id = self.bell_rings(self.ANNA)
        self.line.tell("END 16", "STATE idle")
        self.assertEqual(self.bell_line(), "hangup %s\n" % id)
        self.no_channel_left()

    def test_missing_program(self):
        self.anna()
        self.program(ht.HOUSECALL, "/nowhere/housecall")
        self.start()
        self.ring()
        self.line.keys("880")
        self.bell_rings(self.ANNA)

    def test_hanging_program(self):
        """the real one, stuck: it can't get rid of its answer"""
        self.anna()
        pipe = self.path("full")
        os.mkfifo(pipe)
        fd = os.open(pipe, os.O_RDWR | os.O_NONBLOCK)
        self.addCleanup(os.close, fd)
        try:
            while True:
                os.write(fd, bytes(4096))
        except BlockingIOError:
            pass
        self.write(self.path("stuck"), '#!/bin/sh\nexec "%s" "$@" > "%s"\n' % (ht.HOUSECALL, pipe), 0o755)
        self.program(ht.HOUSECALL, self.path("stuck"))
        self.start()
        self.ring()
        self.line.keys("880")
        self.bell_rings(self.ANNA)

    def test_menu_held_still(self):
        """housecall is there, does nothing, and the kernel takes its calls"""
        self.anna()
        self.start()
        self.hold()
        self.addCleanup(self.proc.send_signal, signal.SIGCONT)
        time.sleep(11.5)
        self.ring()
        self.line.keys("880")
        self.bell_rings(self.ANNA)

    def test_held_still_in_a_call(self):
        """nobody hangs up but the dialplan's own limit (here 3 s, not 240)"""
        with open(self.dialplan) as f:
            text = f.read()
        self.assertEqual(text.count("TIMEOUT(absolute)=240)"), 1)
        self.write(self.dialplan, text.replace("TIMEOUT(absolute)=240)", "TIMEOUT(absolute)=3)"))
        self.anna()
        self.start()
        c = self.ring()
        self.line.keys("880")
        c.wait_for("greet")
        self.hold()
        self.addCleanup(self.proc.send_signal, signal.SIGCONT)
        self.line.expect("HANGUP", 5)
        self.no_channel_left()

    def test_dies_in_a_call(self):
        self.anna()
        self.start()
        c = self.ring()
        self.line.keys("880")
        c.wait_for("greet")
        self.stop(signal.SIGKILL)
        self.line.expect("HANGUP")
        self.no_channel_left()

    def test_port_closed(self):
        """the door says yes, but nobody answers there any more"""
        self.anna()
        self.start()
        shut(self.tap.door)
        self.ring()
        self.line.keys("880")
        self.line.expect("HANGUP")
        self.no_channel_left()
        self.assertEqual(self.tap.calls, 0)

    def test_third_call(self):
        """two are in the menu: the house phone rings. Then one has left"""
        self.anna()
        self.start()
        self.originate(811)
        self.originate(811)
        until(lambda: self.logged().count("call from") == 2, self.logs)
        self.ring()
        self.line.keys("880")
        id = self.bell_rings(self.ANNA, in_the_menu=2)
        self.line.tell("END 16", "STATE idle")
        self.assertEqual(self.bell_line(), "hangup %s\n" % id)

    def test_withheld_number(self):
        self.anna()
        self.start()
        self.originate(880)
        self.bell_rings("-")

    def test_number_is_an_attack(self):
        """what a phone sends as its number never reaches the shell"""
        self.anna()
        self.start()
        self.originate(811)
        until(lambda: "call from *******001, Anna" in self.logged(), self.logs)
        self.assertFalse(os.path.exists(self.path("attacked")))

    def sip_phone(self, number, port):
        """dials on phone 204, with the SIP sample of this repo: what it says"""
        r = subprocess.run([sys.executable, os.path.join(FXS, "tools", "sip_bot.py"), "--server", "127.0.0.1",
                            "--user", "204", "--port", str(port), "call", number], cwd=self.dir,
                           env=dict(os.environ, SIP_PASSWORD="none"), capture_output=True, text=True, timeout=20)
        return r.stdout + r.stderr

    def test_inside_phone(self):
        """also with the # that a softphone may send along"""
        self.anna()
        self.start()
        dialled = {"880": "answered", "880%23": "answered", "999": "call failed: 404", "999%23": "call failed: 603"}
        with concurrent.futures.ThreadPoolExecutor() as pool:
            said = pool.map(self.sip_phone, dialled, range(5070, 5080))
        for (number, what), text in zip(dialled.items(), said):
            self.assertIn("calling %s\n" % number, text)
            self.assertIn("\n%s\n" % what, text)
        self.assertEqual(self.logged().count("call from 204, Anna"), 2)

    def dialled(self, numbers):
        """number -> what comes of it if a SIP phone dials it"""
        got = {}

        def more():
            for l in self.logs().splitlines():
                if m := re.search(r'Executing \[.*\] (\w+)\("Local/([^@]+)@from-lan-\w+;2", "(.*)"\) in', l):
                    if m[1] != "Goto":
                        got.setdefault(m[2], (m[1], m[3]))
                elif m := re.search(r"Local/([^@]+)@from-lan-.* sent to invalid .*priority=(.*)", l):
                    got[m[1]] = ("nothing at", m[2])
                elif m := re.search(r"No such extension/context (.*)@from-lan ", l):
                    got[m[1]] = "no such number"    # the SIP phone gets a 404
            return set(numbers) <= set(got)
        for n in numbers:
            self.cli("channel originate Local/%s@from-lan/n application Wait 1" % n)
        until(more, lambda: "%s\n%s" % (got, self.logs()))
        return got

    def test_dialled_on_a_sip_phone(self):
        """a softphone may send a # along: only that is cut off, never a digit"""
        does = {"100": ("NoOp", "ring the RJ11 phone"),
                "204": ("Dial", "PJSIP/204,30,"),
                "600": ("Answer", ""),
                "800": ("Answer", ""),
                "811": ("Set", "CALLERID(num)=0700000001;touch attacked;"),
                "880": ("Set", "HC="),
                "119": ("Stasis", "mobiletrunk,dial,119"),
                "0700000001": ("Stasis", "mobiletrunk,dial,0700000001"),
                "+94700000001": ("Stasis", "mobiletrunk,dial,0700000001"),
                "+" + "7" * 15: ("Stasis", "mobiletrunk,dial,+" + "7" * 15),
                "00" + "7" * 15: ("Stasis", "mobiletrunk,dial,00" + "7" * 15)}
        want = dict(does, **{n + "#": what for n, what in does.items()})
        for n in ("7" * i for i in range(1, 18)):       # none of these exists
            want[n] = "no such number"
            want[n + "#"] = ("nothing at", "house,%s,1" % n)
        want["*7"] = want["*7#"] = want["#"] = "no such number"
        self.start(menu=False)
        got = self.dialled(want)
        self.assertEqual(["%s: %s" % (n, got[n]) for n in want if got[n] != want[n]], [])

    def test_goodbye_closes_both_legs(self):
        pin = self.anna()
        self.start()
        self.result("ok")
        c = self.ring()
        self.line.keys("880" + pin + "#")
        c.wait_for("menu_restart")
        self.line.keys("1" + pin + "#")
        c.wait_for("bye")
        self.line.expect("HANGUP")
        self.no_channel_left()
        self.assertEqual(self.tap.ended, 1)
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "ok"))
        self.assertEqual(self.restarts(), 1)

    def test_caller_hangs_up(self):
        """a restart that was promised waits for exactly this"""
        pin = self.anna()
        self.start()
        self.result("ok")
        c = self.ring()
        self.line.keys("880" + pin + "#")
        c.wait_for("menu_restart")
        self.line.keys("1" + pin + "#")
        c.wait_for("will_restart")
        self.line.tell("END 16", "STATE idle")
        self.no_channel_left()
        self.assertIn("call over: Asterisk closed it", self.logged())
        until(self.restarts, self.logs)

    def test_off(self):
        """no 880 any more; the house phone and the owner's numbers stay"""
        self.anna()
        self.start()
        self.assertIn("'880' =>", self.cli("dialplan show 880@house"))
        self.trunk_setup("off")
        self.assertIn("There is no existence of 880@house", self.cli("dialplan show 880@house"))
        for number in ("100", "204", "600", "811"):
            self.assertIn("1 extension", self.cli("dialplan show %s@house" % number), number)
        self.cli("channel originate Local/100@house/n application Wait 20")
        self.bell_rings("-")


def own_network():
    """Runs this file again in a new network that has only 127.0.0.1."""
    if os.environ.get("HOUSE_CALL_NET") == "own":
        return
    argv = ["unshare", "--user", "--map-root-user", "--net", "sh", "-c", 'ip link set lo up && exec "$@"', "sh"]
    try:
        r = subprocess.run(argv + ["true"], capture_output=True, text=True)
        why = r.returncode and (r.stderr.strip() or "unshare failed")
    except OSError as e:
        why = e
    if why:
        print("SKIPPED: no private network on this PC (%s)" % why)
        sys.exit(0)
    os.environ["HOUSE_CALL_NET"] = "own"
    os.execvp(argv[0], argv + [sys.executable, os.path.abspath(__file__)] + sys.argv[1:])


if __name__ == "__main__":
    if not ASTERISK or not DOCS or not os.path.exists(MODULES + "/app_audiosocket.so"):
        print("SKIPPED: no Asterisk with app_audiosocket on this PC")
        sys.exit(0)
    own_network()
    unittest.main()
