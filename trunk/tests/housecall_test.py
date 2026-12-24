#!/usr/bin/env python3
"""housecall: its commands for the web page and for Asterisk, and the service.

Runs the sanitizer build tests/bin/housecall (or HOUSECALL_BIN). Every path and
program it uses is redirected into a scratch folder: uci, the init script,
modem-restart and house-notify are decoys that note their arguments. For the
service this file plays Asterisk's side of the AudioSocket. Numbers and names
are fake; PINs are random.
"""
import array
import concurrent.futures
import fcntl
import itertools
import json
import os
import random
import re
import resource
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "housecall")
HOUSECALL = os.environ.get("HOUSECALL_BIN", os.path.join(HERE, "bin", "housecall"))
# the spec's overrides and what stands behind each without them
DEFAULTS = {
    "HOUSECALL_PEOPLE": "/etc/housecall/people",
    "HOUSECALL_CONF": "/etc/config/mobiletrunk",
    "HOUSECALL_RUN": "/var/run/housecall",
    "HOUSECALL_HISTORY": "/srv/log/mobiletrunk/house.csv",
    "HOUSECALL_UPTIME": "/proc/uptime",
    "HOUSECALL_UCI": "/sbin/uci",
    "HOUSECALL_INIT": "/etc/init.d/housecall",
    "HOUSECALL_VOICE": "/usr/share/housecall",
    "HOUSECALL_STATE": "/root/spool/housemsg/state",
    "HOUSECALL_MR": "/usr/sbin/modem-restart",
    "HOUSECALL_MRRESULT": "/var/run/modem-recovery/last-result",
    "HOUSECALL_NOTIFY": "/usr/sbin/house-notify",
    "HOUSECALL_BOOTID": "/proc/sys/kernel/random/boot_id",
}
UP = 1000       # the router's running time, seconds
LOCK_S = 3600


def new_pin():
    while True:
        pin = "".join(random.choice("0123456789") for _ in range(8))
        if len(set(pin)) > 2:
            return pin


class Base(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="housecall-test-")
        self.addCleanup(shutil.rmtree, self.dir)
        self.addCleanup(self.stop_leftovers)
        d = self.path
        os.mkdir(d("etc"))
        os.mkdir(d("log"))
        self.people = d("etc", "people")
        self.run_dir = d("run")
        self.conf = d("mobiletrunk")
        self.history = d("log", "house.csv")
        self.notes = d("notes")
        self.write(d("uptime"), "%d.25 7.00\n" % UP)
        for name in ("uci", "init"):
            # "<name>.fail" holds words: a call with one of them as an argument fails
            self.write(d(name), '#!/bin/sh\necho "%s $*" >> "%s"\necho noise\necho noise >&2\n'
                       'for word in $(cat "%s.fail" 2>/dev/null); do\n'
                       '    for arg in "$@"; do [ "$arg" != "$word" ] || exit 1; done\ndone\n'
                       % (name, self.notes, d(name)), 0o755)
        for name in ("modem-restart", "house-notify"):
            shutil.copy(os.path.join(HERE, "fakes", name), d(name))
        self.write(d("boot"), "boot-a\n")
        for name in ("voice", "state"):
            os.mkdir(d(name))
        self.env = dict(os.environ, FAKE_LOG=self.notes, FAKE_DIR=self.dir)
        self.env.update({
            "HOUSECALL_PEOPLE": self.people,
            "HOUSECALL_CONF": self.conf,
            "HOUSECALL_RUN": self.run_dir,
            "HOUSECALL_HISTORY": self.history,
            "HOUSECALL_UPTIME": d("uptime"),
            "HOUSECALL_UCI": d("uci"),
            "HOUSECALL_INIT": d("init"),
            "HOUSECALL_VOICE": d("voice"),
            "HOUSECALL_STATE": d("state"),
            "HOUSECALL_MR": d("modem-restart"),
            "HOUSECALL_MRRESULT": d("last-result"),
            "HOUSECALL_NOTIFY": d("house-notify"),
            "HOUSECALL_BOOTID": d("boot"),
        })
        for name in DEFAULTS:
            self.assertTrue(self.env.get(name, "").startswith(self.dir + os.sep),
                            name + " is not redirected")

    def stop_leftovers(self):
        """what would outlive this test, such as a restart that waits for ever:
        its arguments name this test's own folder"""
        for pid in filter(str.isdigit, os.listdir("/proc")):
            pid = int(pid)
            try:
                with open("/proc/%d/cmdline" % pid, "rb") as f:
                    if self.dir.encode() + b"/" not in f.read():
                        continue
                if os.getpgid(pid) == pid:      # with its children
                    os.killpg(pid, signal.SIGKILL)
                else:
                    os.kill(pid, signal.SIGKILL)
            except (FileNotFoundError, ProcessLookupError):
                pass

    def path(self, *parts):
        return os.path.join(self.dir, *parts)

    def write(self, path, text, mode=0o600):
        with open(path, "w") as f:
            f.write(text)
        os.chmod(path, mode)

    def read(self, path):
        try:
            with open(path, "rb") as f:
                return f.read()
        except FileNotFoundError:
            return None

    def noted(self):
        return (self.read(self.notes) or b"").decode().splitlines()

    def cmd(self, *args, stdin="", env=None):
        return subprocess.run([HOUSECALL, *args], input=stdin.encode(), env=env or self.env,
                              capture_output=True, timeout=20)

    def ok(self, *args, stdin=""):
        r = self.cmd("admin", *args, stdin=stdin)
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, b"", b""), args)

    def get(self):
        r = self.cmd("admin", "get")
        self.assertEqual((r.returncode, r.stderr), (0, b""), r.stdout)
        self.assertEqual(r.stdout.count(b"\n"), 1)
        self.assertNotIn(b"$5$", r.stdout)
        return json.loads(r.stdout)

    def lines(self, id="", name="Anna", phones="0700000001", restart="1", pin=None):
        text = "id=%s\nname=%s\nphones=%s\nrestart=%s\n" % (id, name, phones, restart)
        return text if pin is None else text + "pin=%s\n" % pin

    def add(self, **kw):
        self.ok("set", stdin=self.lines(**kw))
        return self.person(kw.get("name", "Anna"))["id"]

    def person(self, name):
        return [p for p in self.get()["people"] if p["name"] == name][0]

    def stored(self):
        """id -> [name, phones, restart, hash], as the file has them"""
        rows = (self.read(self.people) or b"").decode().splitlines()
        return {r.split("\t")[0]: r.split("\t")[1:] for r in rows}

    def tries(self, text):
        os.makedirs(self.run_dir, exist_ok=True)
        self.write(os.path.join(self.run_dir, "tries"), text)


class Admin(Base):
    def refused(self, *args, says, stdin=""):
        """exit 1, exactly one line, the people file as before, no reload"""
        before, noted = self.read(self.people), self.noted()
        r = self.cmd("admin", *args, stdin=stdin)
        self.assertEqual((r.returncode, r.stderr), (1, b""), (args, stdin, r.stdout))
        out = r.stdout.decode()
        self.assertRegex(out, r"\A[A-Z][^\n]*\.\n\Z")
        self.assertEqual(self.read(self.people), before, (args, stdin))
        self.assertEqual(self.noted(), noted)
        self.assertEqual(out, says + "\n", (args, stdin))
        return out

    def test_every_path_redirected(self):
        source = ""
        for name in os.listdir(SRC):
            if name.endswith((".c", ".h")):
                source += self.read(os.path.join(SRC, name)).decode()
        self.assertEqual(set(re.findall(r'"(HOUSECALL_[A-Z_]+)"', source)), set(DEFAULTS) |
                         {"HOUSECALL_PORT", "HOUSECALL_STDERR", "HOUSECALL_TEST_FAST"})
        for name, default in DEFAULTS.items():
            self.assertRegex(source, r'"%s",\s*"%s"' % (name, re.escape(default)))

    def test_add_and_get(self):
        self.assertEqual(self.get(), {"on": False, "ready": False, "number": "880",
                                      "clock": "unset", "people": [], "history": []})
        pin = new_pin()
        self.ok("set", stdin=self.lines(phones="0700000001,204", pin=pin))
        self.ok("set", stdin=self.lines(name="Ben-2 B", phones="", restart="0", pin=""))
        anna, ben = self.get()["people"]
        self.assertRegex(anna["id"], r"\Ap[0-9a-f]{7}\Z")
        self.assertNotEqual(anna["id"], ben["id"])
        self.assertEqual(anna, {"id": anna["id"], "name": "Anna",
                                "phones": ["0700000001", "204"], "may_restart": True,
                                "pin_set": True, "locked_s": 0})
        self.assertEqual(ben, {"id": ben["id"], "name": "Ben-2 B", "phones": [],
                               "may_restart": False, "pin_set": False, "locked_s": 0})
        self.assertEqual(os.stat(self.people).st_mode & 0o7777, 0o600)
        self.write(self.conf, "config trunk 'main'\n\toption house_menu '1'\n")
        os.makedirs(self.run_dir, exist_ok=True)
        self.write(os.path.join(self.run_dir, "clock-set"), "")
        got = self.get()
        self.assertEqual((got["on"], got["clock"], got["ready"]), (True, "ok", False))

    def test_new_pin_wins(self):
        id = self.add(pin=new_pin())
        old = self.stored()[id][3]
        self.ok("set", stdin=self.lines(id=id, pin=new_pin()))
        self.assertTrue(self.stored()[id][3].startswith("$5$"))
        self.assertNotIn(old.encode(), self.read(self.people))

    def test_change_phones_keeps_pin(self):
        id = self.add(pin=new_pin())
        old = self.stored()[id][3]
        self.tries("%s 5 %d\n" % (id, UP + 100))
        for pin in (None, ""):
            self.ok("set", stdin=self.lines(id=id, name="Anne", phones="0700000002",
                                            restart="0", pin=pin))
            self.assertEqual(self.stored(), {id: ["Anne", "0700000002", "0", old]})
        self.assertEqual(self.person("Anne")["locked_s"], 100)    # no new PIN, still locked

    def test_phone_forms_cleaned(self):
        id = self.add(phones="+94 70 000 0001, 204")
        self.assertEqual(self.stored()[id][1], "94700000001,204")
        for typed, kept in [(" (070) 000-0001 ,, 2.0.4 ,", "0700000001,204"),
                            (" , + ,", ""), ("201 202", "201202")]:
            self.ok("set", stdin=self.lines(id=id, phones=typed))
            self.assertEqual(self.stored()[id][1], kept, typed)

    def test_refused_and_unchanged(self):
        pin = new_pin()
        ben = self.add(name="Ben", phones="0700000002")
        for stdin, says in [
            (self.lines(name=""), "A name must be 1 to 24 letters, digits, spaces or hyphens."),
            (self.lines(name="   "), "A name must be 1 to 24 letters, digits, spaces or hyphens."),
            (self.lines(name="a" * 25), "A name must be 1 to 24 letters, digits, spaces or hyphens."),
            (self.lines(name="An,na"), "A name must be 1 to 24 letters, digits, spaces or hyphens."),
            (self.lines(name="Ben"), "Two people have the same name."),
            (self.lines(phones="1"), "A phone number must be 2 to 24 digits."),
            (self.lines(phones="07000x0001"), "A phone number must be 2 to 24 digits."),
            (self.lines(phones="7" * 25), "A phone number must be 2 to 24 digits."),
            (self.lines(phones="204\t205"), "A phone number must be 2 to 24 digits."),
            (self.lines(phones="201,202,203,204,205"), "A person can have at most 4 phones."),
            (self.lines(phones="100"), "Extension 100 can't be used: its keys reach programs only as sound."),
            (self.lines(phones="+94 700000002"),
             "A phone is listed twice; it can belong to one person only."),
            (self.lines(phones="204;205"), "A phone number must be 2 to 24 digits."),
            (self.lines(phones="204/205"), "A phone number must be 2 to 24 digits."),
            (self.lines(phones="94700000002"),
             "A phone is listed twice; it can belong to one person only."),
            (self.lines(pin="12345"), "A PIN is 6 to 8 digits."),
            (self.lines(pin="123456789"), "A PIN is 6 to 8 digits."),
            (self.lines(pin=pin[:5] + "a"), "A PIN is 6 to 8 digits."),
            (self.lines(pin="777777"), "A PIN can't be one digit repeated."),
            (self.lines(pin="654321"), "A PIN can't be a row of digits counting up or down."),
            (self.lines(restart="2"), "Not saved: the restart choice must be 0 or 1."),
            (self.lines(restart=""), "Not saved: the restart choice must be 0 or 1."),
            (self.lines(id="p0000000"), "There is no such person."),
            (self.lines() + "colour=red\n", "Not saved: the request has a line that isn't understood."),
            (self.lines() + "\n", "Not saved: the request has a line that isn't understood."),
            (self.lines() + "pin %s\n" % pin, "Not saved: the request has a line that isn't understood."),
            (self.lines() + "name=Anna\n", "Not saved: the request says something twice."),
            (self.lines(pin=pin) + "pin=\n", "Not saved: the request says something twice."),
            ("name=Anna\nphones=\nrestart=1\n", "Not saved: the request is missing something."),
            ("id=\nphones=\nrestart=1\n", "Not saved: the request is missing something."),
            ("id=\nname=Anna\nrestart=1\n", "Not saved: the request is missing something."),
            ("id=\nname=Anna\nphones=\n", "Not saved: the request is missing something."),
            ("", "Not saved: the request is not complete."),
            (self.lines()[:-1], "Not saved: the request is not complete."),
            (self.lines(name="An\0na"), "Not saved: the request is not complete."),
            (self.lines(phones=" " * 1000), "Not saved: the request is too long."),
        ]:
            with self.subTest(stdin=stdin):
                self.refused("set", stdin=stdin, says=says)
        self.refused("del", "p0000000", says="There is no such person.")
        self.refused("unlock", "p0000000", says="There is no such person.")
        for args in [(), ("sett",), ("set", "x"), ("get", "x"), ("on", "x"), ("off", "x"),
                     ("del",), ("unlock",), ("del", ben, "x")]:
            with self.subTest(args=args):
                self.refused(*args, says="Unknown command, or the wrong number of arguments.")

    def test_input_limit_is_1024_bytes(self):
        base = self.lines(phones="")
        fits = self.lines(phones=" " * (1024 - len(base)))
        self.assertEqual(len(fits), 1024)
        self.refused("set", stdin=self.lines(phones=" " * (1025 - len(base))),
                     says="Not saved: the request is too long.")
        self.ok("set", stdin=fits)

    def test_ninth_person(self):
        for i in range(8):
            self.add(name="P%d" % i, phones="20%d" % i)
        self.refused("set", stdin=self.lines(name="P8", phones="208"),
                     says="There can be at most 8 people.")

    def test_damaged_file_not_overwritten(self):
        id = self.add()
        good = self.read(self.people).decode()

        def damaged():
            says = "Not saved: the list of people is damaged or not safe to use, so it was left as it is."
            self.refused("set", stdin=self.lines(name="Ben", phones="204"), says=says)
            self.refused("set", stdin=self.lines(id=id), says=says)
            self.refused("del", id, says=says)
            self.refused("unlock", id, says=says)
            r = self.cmd("admin", "get")
            self.assertEqual((r.returncode, r.stdout),
                             (1, b"The list of people is damaged or not safe to use.\n"))

        self.write(self.people, good + "rubbish\n")
        damaged()
        self.write(self.people, good, 0o644)
        damaged()
        os.unlink(self.people)
        self.write(self.path("real"), good)
        os.symlink(self.path("real"), self.people)
        damaged()
        self.assertTrue(os.path.islink(self.people))
        self.assertEqual(self.read(self.path("real")).decode(), good)

    def test_missing_people_folder(self):
        os.rmdir(self.path("etc"))
        self.refused("set", stdin=self.lines(),
                     says="Not saved: the folder for the list of people is missing.")
        self.assertFalse(os.path.exists(self.path("etc")))

    def test_run_folder(self):
        """made with 0755 whatever the umask: user asterisk must get into it"""
        old = os.umask(0o077)
        self.addCleanup(os.umask, old)
        for args, stdin in [(("get",), ""), (("set",), self.lines())]:
            shutil.rmtree(self.run_dir, ignore_errors=True)
            self.assertEqual(self.cmd("admin", *args, stdin=stdin).returncode, 0)
            self.assertEqual(os.stat(self.run_dir).st_mode & 0o7777, 0o755)
        self.assertEqual(self.person("Anna")["locked_s"], 0)
        shutil.rmtree(self.run_dir)
        self.env["HOUSECALL_RUN"] = self.path("gone", "run")    # no parent
        self.refused("set", stdin=self.lines(name="Ben", phones="204"),
                     says="Not saved: the folder for running files can't be used.")

    def test_locked_s(self):
        id = self.add()
        for text, left in [("%s 4 0\n" % id, 0), ("%s 5 %d\n" % (id, UP + LOCK_S), LOCK_S),
                           ("%s 5 %d\n" % (id, UP + 1), 1), ("rubbish\n", -1)]:
            self.tries(text)
            self.assertEqual(self.person("Anna")["locked_s"], left, text)

    def test_unlock_one(self):
        a, b = self.add(), self.add(name="Ben", phones="204")
        self.tries("%s 5 %d\n%s 5 %d\n" % (a, UP + 100, b, UP + 200))
        self.ok("unlock", a)
        self.assertEqual([p["locked_s"] for p in self.get()["people"]], [0, 200])

    def test_unlock_damaged_tries(self):
        a, b = self.add(), self.add(name="Ben", phones="204")
        tries = os.path.join(self.run_dir, "tries")
        for damage in ("rubbish\n", None):
            if damage:
                self.tries(damage)
            else:
                os.unlink(tries)
                os.symlink(self.path("nowhere"), tries)
            self.assertEqual([p["locked_s"] for p in self.get()["people"]], [-1, -1])
            self.ok("unlock", a)
            self.assertEqual([p["locked_s"] for p in self.get()["people"]], [0, 0])
        os.unlink(tries)
        os.mkdir(tries)
        self.refused("unlock", a, says="Not unlocked: the file with the wrong tries can't be used.")

    def test_unlock_without_running_time(self):
        """-1 then doesn't mean damaged: the other locks must stay"""
        a = self.add()
        self.tries("%s 5 %d\nother 5 %d\n" % (a, UP + 100, UP + 200))
        before = self.read(os.path.join(self.run_dir, "tries"))
        self.write(self.path("uptime"), "soon\n")
        self.refused("unlock", a, says="Not unlocked: the router's running time can't be read.")
        self.assertEqual(self.read(os.path.join(self.run_dir, "tries")), before)

    def test_new_pin_clears_tries(self):
        a = self.add()
        self.tries("%s 5 %d\n" % (a, UP + 100))
        self.ok("set", stdin=self.lines(id=a, pin=new_pin()))
        self.assertEqual(self.person("Anna")["locked_s"], 0)
        self.tries("rubbish\n")
        r = self.cmd("admin", "set", stdin=self.lines(id=a, pin=new_pin()))
        self.assertEqual((r.returncode, r.stdout), (1,
                         b"Saved, but the wrong tries could not be cleared, so this person may still be locked.\n"))
        self.assertEqual(self.noted()[-1], "init reload")

    def test_del_clears_tries(self):
        a, b = self.add(), self.add(name="Ben", phones="204")
        self.tries("%s 5 %d\n%s 5 %d\n" % (a, UP + 100, b, UP + 200))
        self.ok("del", a)
        self.assertEqual(list(self.stored()), [b])
        self.assertEqual(self.read(os.path.join(self.run_dir, "tries")),
                         b"%s 5 %d\n" % (b.encode(), UP + 200))

    def test_del_with_damaged_tries(self):
        a, b = self.add(), self.add(name="Ben", phones="204")
        self.tries("rubbish\n")
        self.ok("del", a)
        self.assertEqual(list(self.stored()), [b])
        self.assertEqual(self.person("Ben")["locked_s"], -1)    # the page shows it

    def test_on_off_runs_uci(self):
        for word, value in (("on", 1), ("off", 0)):
            os.path.exists(self.notes) and os.unlink(self.notes)
            self.ok(word)
            self.assertEqual(self.noted(), ["uci -q set mobiletrunk.main.house_menu=%d" % value,
                                            "uci -q commit mobiletrunk", "init reload"])
        revert = "uci -q revert mobiletrunk.main.house_menu"
        put = "uci -q set mobiletrunk.main.house_menu=1"
        commit = "uci -q commit mobiletrunk"
        for failing, ran, says in [
                ("set", [put, revert], b"Not saved: uci could not change the setting.\n"),
                ("commit", [put, commit, revert], b"Not saved: uci could not change the setting.\n"),
                ("set revert", [put, revert], b"Not saved, but the change may still take effect later.\n"),
                ("commit revert", [put, commit, revert],
                 b"Not saved, but the change may still take effect later.\n")]:
            os.unlink(self.notes)
            self.write(self.path("uci.fail"), failing)
            r = self.cmd("admin", "on")
            self.assertEqual((r.returncode, r.stdout), (1, says), failing)
            self.assertEqual(self.noted(), ran, failing)      # no reload
        os.unlink(self.path("uci"))
        r = self.cmd("admin", "off")
        self.assertEqual((r.returncode, r.stdout),
                         (1, b"Not saved, but the change may still take effect later.\n"))

    def test_off_shuts_the_door(self):
        """also when the service doesn't react to the reload"""
        os.mkdir(self.run_dir)
        ready = os.path.join(self.run_dir, "ready")
        # the reload decoy notes whether the file is still there
        self.write(self.path("init"), '#!/bin/sh\nif [ -e "%s" ]; then echo there; else echo gone; fi >> "%s"\n'
                   % (ready, self.notes), 0o755)
        self.write(ready, "1\n", 0o644)
        self.ok("on")
        self.assertEqual(self.read(ready), b"1\n")
        for failing in ("set", "commit"):
            self.write(self.path("uci.fail"), failing)
            self.assertEqual(self.cmd("admin", "off").returncode, 1)
            self.assertEqual(self.read(ready), b"1\n", failing)      # not saved: as before
        os.unlink(self.path("uci.fail"))
        os.unlink(self.notes)
        self.ok("off")
        self.assertIsNone(self.read(ready))
        self.assertEqual(self.noted()[-1], "gone")
        self.ok("off")                                               # no file is fine

    def test_off_says_when_the_door_stays(self):
        os.mkdir(self.run_dir)
        self.write(os.path.join(self.run_dir, "ready"), "1\n", 0o644)
        self.write(os.path.join(self.run_dir, "admin.lock"), "")
        os.chmod(self.run_dir, 0o500)
        self.addCleanup(os.chmod, self.run_dir, 0o700)
        r = self.cmd("admin", "off")
        self.assertEqual((r.returncode, r.stdout), (1,
                         b"Saved, but the menu may still answer until the service restarts.\n"))
        self.assertEqual(self.noted()[-1], "init reload")

    def test_on_and_off_at_once(self):
        """uci keeps one staged change for everybody: whoever is second must
        wait, or `off` could say it worked with the menu still on"""
        os.mkdir(self.run_dir)
        ready = os.path.join(self.run_dir, "ready")
        staged, value = self.path("staged"), self.path("value")
        # like uci: `set` stages the value, `commit` stores what is staged
        self.write(self.path("uci"), """#!/bin/sh
case $2 in
set) echo "$3" > "%(staged)s"; sleep 0.01 ;;
commit) [ ! -e "%(staged)s" ] || mv "%(staged)s" "%(value)s"; sleep 0.01 ;;
esac
echo "$2 $3" >> "%(notes)s"
""" % {"staged": staged, "value": value, "notes": self.notes}, 0o755)
        put, commit = "set mobiletrunk.main.house_menu=%d", "commit mobiletrunk"
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            for i in range(30):
                self.write(self.notes, "")
                self.write(ready, "1\n", 0o644)
                words = ("on", "off") if i % 2 else ("off", "on")
                for r in pool.map(lambda w: self.cmd("admin", w), words):
                    self.assertEqual((r.returncode, r.stdout), (0, b""))
                did = [l for l in self.noted() if l != "init reload"]
                self.assertIn(did, ([put % 1, commit, put % 0, commit], [put % 0, commit, put % 1, commit]))
                self.assertEqual(self.read(value).decode().strip(), did[2][4:])
                self.assertIsNone(self.read(ready))

    def test_reload_after_each_change(self):
        def reloads(n):
            self.assertEqual([l for l in self.noted() if l.startswith("init")], ["init reload"] * n)
        a = self.add()
        reloads(1)
        self.ok("set", stdin=self.lines(id=a, restart="0"))
        reloads(2)
        self.tries("%s 5 %d\n" % (a, UP + 100))
        self.ok("unlock", a)
        reloads(3)
        self.ok("del", a)
        reloads(4)
        self.ok("on")
        reloads(5)
        self.ok("off")
        reloads(6)
        self.get()
        self.refused("del", a, says="There is no such person.")
        reloads(6)
        self.write(self.path("init.fail"), "reload")
        self.assertEqual(subprocess.run([self.path("init"), "reload"], capture_output=True).returncode, 1)
        reloads(7)
        self.ok("set", stdin=self.lines())      # that the reload fails changes nothing
        reloads(8)
        os.unlink(self.path("init"))
        self.ok("set", stdin=self.lines(name="Ben", phones="204"))

    def test_waits_for_the_lock(self):
        a = self.add()
        before = self.read(self.people)
        with open(os.path.join(self.run_dir, "admin.lock"), "r+") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            for args in (("set",), ("del", a), ("unlock", a), ("on",), ("off",)):
                p = subprocess.Popen([HOUSECALL, "admin", *args], env=self.env,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE)
                self.addCleanup(p.kill)
                p.stdin.write(self.lines(id=a, restart="0").encode())
                p.stdin.close()
                with self.assertRaises(subprocess.TimeoutExpired, msg=args):
                    p.wait(0.5)
                self.assertEqual(self.read(self.people), before)
                self.assertNotIn("uci", " ".join(self.noted()))
                p.kill()
                p.wait()
                p.stdout.close()

    def test_two_changes_at_once(self):
        ids = [self.add(name="P%d" % i, phones="20%d" % i) for i in range(4)]
        edits = [self.lines(id=id, name="P%d" % i, phones="20%d,30%d" % (i, i), pin=new_pin())
                 for i, id in enumerate(ids)]
        adds = [self.lines(name="N%d" % i, phones="4%02d" % i, pin=new_pin()) for i in range(16)]
        with concurrent.futures.ThreadPoolExecutor(20) as pool:
            done = list(pool.map(lambda s: self.cmd("admin", "set", stdin=s), edits + adds))
        self.assertEqual([(r.returncode, r.stdout) for r in done[:4]], [(0, b"")] * 4)
        added = ["N%d" % i for i, r in enumerate(done[4:]) if r.returncode == 0]
        self.assertEqual(len(added), 4)
        for r in done[4:]:
            if r.returncode:
                self.assertEqual(r.stdout, b"There can be at most 8 people.\n")
        people = {p["name"]: p for p in self.get()["people"]}
        self.assertEqual(sorted(people), sorted(["P0", "P1", "P2", "P3"] + added))
        for i in range(4):
            self.assertEqual(people["P%d" % i]["phones"], ["20%d" % i, "30%d" % i])
            self.assertTrue(people["P%d" % i]["pin_set"])

    def test_history_in_get(self):
        rows = ["2026-12-24 10:%02d:00,%s,Anna,0700000001,status,heard\n" % (i, "unset" if i else "ok")
                for i in range(25)]
        self.write(self.history, "".join(rows))
        got = self.get()["history"]
        self.assertEqual([r["time"][14:16] for r in got], ["%02d" % i for i in range(24, 4, -1)])
        self.assertEqual(got[0], {"time": "2026-12-24 10:24:00", "clock": "unset", "person": "Anna",
                                  "phone": "0700000001", "what": "status", "result": "heard"})
        self.write(self.history, "2026-12-24 10:00:00,ok,A\\b,\\,status,heard\n")
        self.assertEqual(self.get()["history"][0]["person"], "A\\b")

    def test_no_pin_no_hash_anywhere(self):
        pins = [new_pin() for _ in range(6)]
        said = []
        p = subprocess.Popen([HOUSECALL, "admin", "set"], env=self.env, stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        said.append(self.read("/proc/%d/cmdline" % p.pid))
        said += p.communicate(self.lines(pin=pins[0]).encode(), 20)
        self.assertEqual(p.returncode, 0)
        a = self.person("Anna")["id"]
        for stdin in (self.lines(id=a, pin=pins[1]),
                      self.lines(pin=pins[2]),                     # name taken
                      self.lines(name=pins[3], phones="1", pin=pins[3]),
                      self.lines(id=pins[3], pin=pins[3]),
                      self.lines(restart=pins[3], pin=pins[3]),
                      "%s=1\n" % pins[4], "pin %s\n" % pins[4], "pin=%s" % pins[4],
                      self.lines(pin=pins[5] + "9")):
            r = self.cmd("admin", "set", stdin=stdin)
            said += [r.stdout, r.stderr]
        for args in (("del", pins[4]), ("unlock", pins[4]), (pins[4],), ("get",)):
            r = self.cmd("admin", *args)
            said += [r.stdout, r.stderr]
        said.append(self.read(self.notes))
        for root, _, files in os.walk(self.dir):
            said += [self.read(os.path.join(root, f)) for f in files]
        everything = b"\n".join(said)
        for pin in pins:
            self.assertNotIn(pin.encode(), everything)
        hashed = self.stored()[a][3].encode()
        self.assertEqual(everything.count(hashed), 1)      # the people file only


def ready_text(pid, age=0, places=2):
    """what the service writes: its number, the running time, places for calls"""
    return "%d %d %d\n" % (pid, time.clock_gettime(time.CLOCK_BOOTTIME) - age, places)


class Door(Base):
    SIM = "afffffff-ffff-ffff-ffff-ff0700000001\n"
    INSIDE = "bfffffff-ffff-ffff-ffff-fffffffff204\n"

    def setUp(self):
        super().setUp()
        os.mkdir(self.run_dir)
        self.ready = os.path.join(self.run_dir, "ready")

    def stand_in(self, name="housecall"):
        """a process that /proc calls by this name"""
        code = ("import sys, time\n"
                "open('/proc/self/comm', 'w').write(sys.argv[1])\n"
                "print('named', flush=True)\n"
                "time.sleep(60)\n")
        p = subprocess.Popen([sys.executable, "-I", "-c", code, name], stdout=subprocess.PIPE)
        self.addCleanup(p.stdout.close)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        self.assertEqual(p.stdout.readline(), b"named\n")
        self.assertIsNone(p.poll())
        self.assertEqual(self.read("/proc/%d/comm" % p.pid).decode(), name + "\n")
        return p

    def door(self, *args, says=""):
        r = self.cmd("door", *args)
        self.assertEqual((r.returncode, r.stdout.decode(), r.stderr), (0, says, b""), args)

    def open_door(self):
        p = self.stand_in()
        self.write(self.ready, ready_text(p.pid), 0o644)
        return p

    def ready_in_get(self):
        return json.loads(self.cmd("admin", "get").stdout)["ready"]

    def test_open(self):
        self.open_door()
        self.door("Local", "0700000001", says=self.SIM)
        self.assertEqual(len(self.SIM), 36 + 1)
        self.assertTrue(self.ready_in_get())

    def test_reads_no_file_of_roots(self):
        """the settings and the people file may be closed to user asterisk"""
        self.open_door()
        self.write(self.conf, "config trunk 'main'\n", 0)
        self.write(self.people, "rubbish", 0)
        self.door("Local", "0700000001", says=self.SIM)

    def test_menu_off(self):
        """the service keeps no ready file then"""
        self.stand_in()
        self.door("Local", "0700000001")
        self.door("PJSIP", "204")
        self.assertFalse(self.ready_in_get())

    def test_dead_process(self):
        p = self.open_door()
        p.kill()
        p.wait()
        self.door("Local", "0700000001")
        self.assertFalse(self.ready_in_get())

    def test_dead_but_not_reaped(self):
        p = self.open_door()
        p.kill()
        os.waitid(os.P_PID, p.pid, os.WEXITED | os.WNOWAIT)    # a zombie keeps its name
        self.assertEqual(self.read("/proc/%d/comm" % p.pid), b"housecall\n")
        self.door("Local", "0700000001")
        self.assertFalse(self.ready_in_get())

    def test_number_used_by_another_program(self):
        for name in ("housecalls", "asterisk"):
            p = self.stand_in(name)
            self.write(self.ready, ready_text(p.pid), 0o644)
            self.door("Local", "0700000001")
        self.assertFalse(self.ready_in_get())

    def test_own_number(self):
        """door itself is called housecall: a number left over is not the service"""
        r = subprocess.run(["sh", "-c", 'echo "$$ $3" > "$1"; exec "$2" door Local 0700000001', "sh",
                            self.ready, HOUSECALL, ready_text(0)[2:-1]], env=self.env, capture_output=True, timeout=20)
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, b"", b""))

    def test_no_longer_renewed(self):
        """a file older than 10 s: the service is there and does nothing any
        more. Without a time it is the file of an older version"""
        p = self.open_door()
        for age, open_ in ((0, True), (8, True), (12, False), (3600, False), (-5, False), (None, False)):
            with self.subTest(age=age):
                self.write(self.ready, "%d\n" % p.pid if age is None else ready_text(p.pid, age), 0o644)
                self.door("Local", "0700000001", says=self.SIM if open_ else "")
                self.assertEqual(self.ready_in_get(), open_)

    def test_no_free_place(self):
        """the house phone rings; for the web page the menu is well"""
        p = self.open_door()
        for places in (0, 1, 2):
            with self.subTest(places=places):
                self.write(self.ready, ready_text(p.pid, places=places), 0o644)
                self.door("Local", "0700000001", says=self.SIM if places else "")
                self.assertTrue(self.ready_in_get())

    def test_withheld_number(self):
        self.open_door()
        self.door("Local")
        self.door("Local", "")
        self.door("PJSIP", "")

    def test_plus_is_dropped(self):
        self.open_door()
        self.door("Local", "+0700000001", says=self.SIM)
        self.door("Local", "++0700000001")

    def test_inside_phone(self):
        self.open_door()
        for kind in ("PJSIP", "local", "Locall", ""):
            self.door(kind, "204", says=self.INSIDE)

    def test_odd_ready_file(self):
        p = self.open_door()
        good = ready_text(p.pid)
        pid, now, places = good.split()
        for text in ("", "\n", "abc\n", "-" + good, "0 %s 2\n" % now, " " + good, good[:-1], good + "\n", good + "x",
                     good + good, good.replace(" ", "  "), good.replace(" ", "\t"), good.replace(" ", "\n"),
                     "%s %s\n" % (pid, now), "%s %s \n" % (pid, now), "%s %s 2 2\n" % (pid, now),
                     "%s x 2\n" % pid, "%s -1 2\n" % pid, "%s %s -1\n" % (pid, now), "%s %s x\n" % (pid, now),
                     "%s %s\0002\n" % (pid, now), good + "\0", "%d %s 2\n" % (2 ** 32 + p.pid, now),
                     "%s %d 2\n" % (pid, 2 ** 32 + int(now)), "%s %d 2\n" % (pid, 2 ** 64 + int(now)),
                     "0" * 12 + good, "9" * 40 + good[len(pid):], "%s %s %s\n" % (pid, now, "9" * 60)):
            with self.subTest(text=text):
                self.write(self.ready, text, 0o644)
                self.door("Local", "0700000001")
        os.unlink(self.ready)
        self.write(self.path("elsewhere"), ready_text(p.pid))
        os.symlink(self.path("elsewhere"), self.ready)
        self.door("Local", "0700000001")
        os.unlink(self.ready)
        os.mkdir(self.ready)
        self.door("Local", "0700000001")
        os.rmdir(self.ready)
        os.mkfifo(self.ready)
        self.door("Local", "0700000001")
        with open(os.open(self.ready, os.O_RDWR), "w") as pipe:    # someone writes
            pipe.write(ready_text(p.pid))
            pipe.flush()
            self.door("Local", "0700000001")

    def test_silent_on_errors(self):
        self.open_door()
        for args in [(), ("Local", "0700000001", "x"), ("Local", "1"), ("Local", "07x0000001"),
                     ("Local", "7" * 25), ("Local", "7" * 500), ("Local", "+")]:
            with self.subTest(args=args):
                self.door(*args)
        self.env["HOUSECALL_RUN"] = self.path("x" * 3000)
        self.door("Local", "0700000001")

    def test_ends_itself(self):
        """Asterisk waits for door without a limit. Here its output goes into
        a pipe that is full; once with SIGALRM ignored and blocked by whoever
        started it"""
        self.open_door()

        def deaf():
            signal.signal(signal.SIGALRM, signal.SIG_IGN)
            signal.pthread_sigmask(signal.SIG_BLOCK, [signal.SIGALRM])
        for before in (None, deaf):
            r, w = os.pipe()
            os.set_blocking(w, False)
            full = 0
            try:
                while True:
                    full += os.write(w, b"." * 4096)
            except BlockingIOError:
                os.set_blocking(w, True)
            began = time.monotonic()
            p = subprocess.Popen([HOUSECALL, "door", "Local", "0700000001"], env=self.env, stdout=w,
                                 stderr=subprocess.DEVNULL, preexec_fn=before)
            os.close(w)
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
            took = time.monotonic() - began
            with os.fdopen(r, "rb") as f:
                self.assertEqual(f.read(), b"." * full)
            self.assertEqual(p.returncode, -signal.SIGALRM)
            self.assertTrue(1.5 < took < 3, took)



def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def until(true, what, timeout=5.0):
    end = time.monotonic() + timeout
    while not true():
        if time.monotonic() > end:
            raise AssertionError("not within %.1f s: %s" % (timeout, what() if callable(what) else what))
        time.sleep(0.005)


class Caller:
    """Asterisk's end of one call: sends the ID and the keys, and notes which
    clips are heard, and when. Every clip is made of one sample value.
    With sock, a connection that is already there, nothing is sent."""

    def __init__(self, port, clips, num="", inside=False, id=None, narrow=False, sock=None):
        self.names = {value: name for name, value in clips.items()}
        self.said = []          # [clip, when it began]
        self.at = []            # when each audio frame came
        self.playing = None     # the clip in the newest frame, None = silence
        self.wrong = []         # what must not be in the stream
        self.hangup = self.closed = None
        self.seen = 0
        self.reading = threading.Event()
        self.reading.set()
        self.s = sock or socket.socket()
        if narrow:              # little room, so that the other side finds it full
            self.s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
        self.s.settimeout(10)
        if not sock:
            self.s.connect(("127.0.0.1", port))
        self.began = time.monotonic()
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()
        if id is None and not sock:
            id = bytes.fromhex(("b" if inside else "a") + num.rjust(31, "f"))
        if id:
            self.frame(1, id)

    def frame(self, kind, data=b""):
        self.s.sendall(bytes([kind]) + len(data).to_bytes(2, "big") + data)

    def keys(self, keys):
        """all in one packet"""
        self.s.sendall(b"".join(b"\3\0\1" + k.encode() for k in keys))

    def _read(self):
        data, last = b"", 0
        while True:
            self.reading.wait()
            try:
                more = self.s.recv(4096)
            except OSError:
                more = b""
            now = time.monotonic()
            if not more:
                if data:
                    self.wrong.append("cut off in a frame")
                self.closed = now
                return
            data += more
            while len(data) >= 3 and len(data) >= 3 + int.from_bytes(data[1:3], "big"):
                kind, size = data[0], int.from_bytes(data[1:3], "big")
                sound, data = data[3:3 + size], data[3 + size:]
                if self.hangup:
                    self.wrong.append("something after the hang-up")
                if (kind, size) == (0, 0):
                    self.hangup = now
                elif (kind, size) == (0x10, 320):
                    self.at.append(now)
                    for value, _ in itertools.groupby(array.array("h", sound)):
                        if value and value != last:
                            self.said.append([self.names.get(value, "?%d" % value), now])
                        last = value
                    self.playing = self.names.get(last) if last else None
                else:
                    self.wrong.append("a frame of kind %d with %d bytes" % (kind, size))
                    return

    def heard(self):
        return [name for name, _ in list(self.said)]

    def wait_for(self, clip, timeout=5.0):
        """until this clip begins, after the one waited for before"""
        until(lambda: clip in self.heard()[self.seen:],
              lambda: "%s; heard so far: %s" % (clip, self.heard()), timeout)
        self.seen = self.heard().index(clip, self.seen) + 1
        return self.said[self.seen - 1][1]

    def longest_gap(self):
        """up to now, if the call goes on: sound that never came back is one too"""
        at = self.at + [self.hangup or self.closed or time.monotonic()]
        return max(b - a for a, b in zip(at, at[1:]))

    def hang_up(self):
        try:
            self.s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.reading.set()
        self.thread.join(5)
        self.s.close()

    def wait_end(self, timeout=5.0):
        """the service hangs up, then this side does, as Asterisk"""
        until(lambda: self.hangup, lambda: "hang-up; heard: %s" % self.heard(), timeout)
        self.hang_up()


class Service(Base):
    """a house with voice clips, and the running service"""
    STATUS = ["fibre_up", "for", "n15", "minutes", "lte_ready",
              "router_started", "n16", "minutes", "ago"]
    ANNA, BEN = "0700000001", "0700000002"

    def setUp(self):
        super().setUp()
        with open(os.path.join(SRC, "voice", "clips.txt")) as f:
            names = [line.split("|")[0] for line in f if line.strip()]
        self.clips = {name: 100 + i for i, name in enumerate(names)}
        for name in names:
            self.clip(name, 0.03)
        self.write(self.conf, "config trunk 'main'\n\toption house_menu '1'\n")
        self.write(self.path("mr.rc"), "0\n")
        # like the real one: the service gets a SIGHUP
        self.write(self.path("init"), '#!/bin/sh\necho "init $*" >> "%s"\nkill -HUP "$(cat "%s")" 2>/dev/null\n'
                   % (self.notes, self.path("pid")), 0o755)
        self.house()
        self.pins, self.callers, self.procs = [], [], []
        self.proc = None
        self.log = self.path("stderr.txt")
        self.addCleanup(self.kill_all)
        self.addCleanup(self.check_and_stop)

    def kill_all(self):
        for p in self.procs:
            p.kill()
            p.wait()

    def check_and_stop(self):
        for c in self.callers:
            c.hang_up()
            self.assertEqual(c.wrong, [])
        if self.proc and self.proc.poll() is None:
            self.assertEqual(self.stop(), 0, self.logged())
        self.assertNotRegex(self.logged(), r"Sanitizer|runtime error|[0-9]{7}")
        files = [os.path.join(root, f) for root, _, files in os.walk(self.dir) for f in files]
        files = [f for f in files if os.path.isfile(f)]         # a pipe would never end
        self.assertGreater(len(files), 10)
        for path in files:
            for pin in self.pins:
                self.assertNotIn(pin.encode(), self.read(path), path)

    # --- the house ---

    def clip(self, name, seconds):
        # 30 ms: not a whole number of frames
        with open(self.path("voice", name + ".sln"), "wb") as f:
            f.write(array.array("h", [self.clips[name]] * int(8000 * seconds)).tobytes())

    def uptime(self, seconds):
        self.write(self.path("uptime.new"), "%d.25 7.00\n" % seconds)
        os.rename(self.path("uptime.new"), self.path("uptime"))

    def house(self, up=UP, **state):
        state = dict({"fibre": "up", "internet": "up", "lte": "ok", "sms": "ok"}, **state)
        for key, word in state.items():
            self.write(self.path("state", key + ".cur"), "%s 1700000000\n" % word)
        self.write(self.path("state", "fibre.up"), "%s 100 boot-a\n" % state["fibre"])
        self.write(self.path("state", "tick.up"), "%d boot-a fibre internet lte sms\n" % (up - 10))

    def result(self, res, lte="ok (ping 40 ms)", sms="ok", rc=None):
        """what the fake modem-restart does from now on"""
        self.write(self.path("mr.result"), "%s|%s|%s\n" % (res, lte, sms))
        self.write(self.path("mr.rc"), "%d\n" % (rc if rc is not None else res != "ok"))

    def pin(self):
        """a new PIN; it must never turn up in any file"""
        self.pins.append(new_pin())
        return self.pins[-1]

    def anna(self, **kw):
        pin = self.pin()
        self.anna_id = self.add(name="Anna", phones=self.ANNA, pin=pin, **kw)
        return pin

    def ben(self, **kw):
        pin = self.pin()
        self.ben_id = self.add(name="Ben", phones=self.BEN, pin=pin, **kw)
        return pin

    # --- the service ---

    def serve(self, fast=False, wait=True):
        for _ in range(5):
            self.port = free_port()
            env = dict(self.env, HOUSECALL_PORT=str(self.port), HOUSECALL_STDERR="1")
            if fast:
                env["HOUSECALL_TEST_FAST"] = "1"
            lines = self.logged().count("\n")
            with open(self.log, "ab") as log:
                self.proc = subprocess.Popen([HOUSECALL], env=env, stdin=subprocess.DEVNULL,
                                             stdout=log, stderr=log)
            self.procs.append(self.proc)
            self.write(self.path("pid"), "%d\n" % self.proc.pid)
            if not wait:
                return
            until(lambda: self.proc.poll() is not None or
                  "the menu is" in "".join(self.logged().splitlines()[lines:]), self.logged)
            if self.proc.poll() is None:
                return
            if "listen" not in self.logged():       # else somebody else took the port
                break
        raise AssertionError("the service ended by itself: " + self.logged())

    def stop(self, sig=signal.SIGTERM):
        self.proc.send_signal(sig)
        return self.proc.wait(5)

    def hold(self):
        """SIGSTOP; what comes from now on is found all at once after SIGCONT"""
        self.proc.send_signal(signal.SIGSTOP)
        until(lambda: self.read("/proc/%d/stat" % self.proc.pid).split()[2] == b"T", "the program held still")

    def logged(self):
        return (self.read(self.log) or b"").decode()

    def ready(self):
        return self.read(os.path.join(self.run_dir, "ready"))

    def call(self, num=ANNA, **kw):
        c = Caller(self.port, self.clips, num, **kw)
        self.callers.append(c)
        return c

    def ask_restart(self, pin, num=ANNA):
        """from the first ring to "I'll restart it": the call is still up"""
        c = self.call(num)
        c.wait_for("greet")
        c.keys(pin + "#1" + pin + "#")
        c.wait_for("will_restart")
        return c

    # --- what came of it ---

    def rows(self):
        """the history without the times: person, phone, what, result"""
        rows = (self.read(self.history) or b"").decode().splitlines()
        return [tuple(r.split(",")[2:]) for r in rows]

    def wait_rows(self, *rows):
        until(lambda: len(self.rows()) >= len(rows), lambda: "%s, not %s" % (rows, self.rows()))
        self.assertEqual(self.rows(), list(rows))

    def ran(self, name):
        """the arguments of every run of this decoy"""
        return [tuple(l.split("\t")[1:]) for l in self.noted() if l.startswith(name + "\t")]

    def mails(self):
        return [a for a in self.ran("house-notify") if a[0] == "notice"]

    def texts(self):
        return [a[1] for a in self.ran("house-notify") if a[0] == "offline-text"]

    def restarts(self):
        for args in self.ran("modem-restart"):
            self.assertRegex(args[2], r"\Aasked by phone: (Anna|Ben)\Z")
            self.assertEqual(args[:2] + args[3:], ("restart", "--reason"))
        return len(self.ran("modem-restart"))

    def restart_rows(self, name, phone, result):
        return [(name, phone, "status", "heard"), (name, phone, "restart", "asked"),
                (name, phone, "restart", "confirmed"), (name, phone, "restart", result)]


class Calls(Service):
    # --- the menu ---

    def test_full_journey(self):
        pin = self.anna()
        self.serve()
        self.result("ok")
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#")
        c.wait_for("menu_restart")
        self.wait_rows(("Anna", self.ANNA, "status", "heard"))
        c.keys("1")
        c.wait_for("warn")
        c.keys(pin + "#")
        c.wait_for("bye")
        c.wait_end()
        self.assertEqual(c.heard(), ["greet"] + self.STATUS + ["menu_restart", "warn", "will_restart", "bye"])
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "ok"))
        until(self.texts, "a text")
        self.assertEqual([l for l in self.noted() if l.startswith("modem-restart\t")],
                         ["modem-restart\trestart\t--reason\tasked by phone: Anna"])
        self.assertEqual(self.mails(), [])          # modem-restart sends its own
        # and whoever rings again hears it
        self.uptime(UP + 120)
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#")
        c.wait_for("menu_restart")
        heard = c.heard()
        self.assertEqual(heard[heard.index("restart"):][:5], ["restart", "n2", "minutes", "ago", "worked"])

    def test_restart_waits_for_the_hangup(self):
        """it would cut the very call that asked for it"""
        pin = self.anna()
        self.clip("bye", 1.0)
        self.serve()
        c = self.ask_restart(pin)
        c.wait_for("bye")
        time.sleep(0.8)
        self.assertEqual(self.restarts(), 0)
        self.assertIsNone(c.hangup)
        c.wait_end()
        until(self.restarts, "the restart")

    def test_right_pin_wrong_phone(self):
        anna, ben = self.anna(), self.ben()
        self.serve()
        c = self.call(self.BEN)
        c.wait_for("greet")
        c.keys(anna + "#")
        c.wait_for("pin_wrong")
        self.wait_rows(("Ben", self.BEN, "pin", "wrong"))
        self.assertEqual(self.read(os.path.join(self.run_dir, "tries")).decode(), "%s 1 0\n" % self.ben_id)
        c.keys(ben + "#")
        c.wait_for("menu_restart")
        self.assertEqual(self.read(os.path.join(self.run_dir, "tries")), b"")    # five in a row, not in all
        c.keys("1")
        c.wait_for("warn")
        c.keys(anna + "#")
        c.wait_for("confirm_wrong")
        c.wait_for("menu_restart")
        c.hang_up()
        self.wait_rows(("Ben", self.BEN, "pin", "wrong"), ("Ben", self.BEN, "status", "heard"),
                       ("Ben", self.BEN, "restart", "asked"), ("Ben", self.BEN, "pin", "wrong"))
        time.sleep(0.2)
        self.assertEqual(self.restarts(), 0)

    def test_inside_phone(self):
        """204 inside is Anna's; the same number over the SIM is nobody's"""
        pin = self.pin()
        self.add(name="Anna", phones="0700000001,204", pin=pin)
        self.serve()
        c = self.call("204", inside=True)
        c.wait_for("greet")
        c.keys(pin + "#")
        c.wait_for("menu_restart")
        c.hang_up()
        self.wait_rows(("Anna", "204", "status", "heard"))
        for num, inside in ("204", False), (self.ANNA, True):
            c = self.call(num, inside=inside)
            c.wait_for("not_set_up")
            c.wait_end()

    def test_unknown_phone(self):
        self.anna()
        self.serve()
        c = self.call("0700000009")
        c.keys(self.pins[0] + "#1" + self.pins[0] + "#")
        c.wait_end()
        self.assertEqual(c.heard(), ["not_set_up", "bye"])
        self.wait_rows(("", "0700000009", "call", "unknown-phone"))
        self.assertRegex(self.logged(), r"\*{7}009")

    def test_damaged_list_in_a_call(self):
        """nobody gets in, and the history doesn't blame the phone or the person"""
        pin = self.anna()
        self.serve()
        good = self.read(self.people).decode()
        damaged = "is damaged or not safe to use: nobody gets in"
        self.write(self.people, "rubbish\n")
        c = self.call()
        c.wait_end()
        self.assertEqual(c.heard(), ["not_set_up", "bye"])
        self.assertEqual(self.logged().count(damaged), 1)
        self.assertNotIn("a phone of nobody", self.logged())
        self.write(self.people, good)
        c = self.call()
        c.wait_for("greet")
        self.write(self.people, "rubbish\n")
        c.keys(pin + "#")
        c.wait_for("not_set_up")
        c.wait_end()
        self.assertEqual(self.logged().count(damaged), 2)
        self.assertNotIn("may no longer", self.logged())
        self.assertEqual(self.rows(), [])
        os.unlink(self.people)                      # no list is no damage: nobody is set up
        self.call().wait_end()
        self.wait_rows(("", self.ANNA, "call", "unknown-phone"))
        self.assertEqual(self.logged().count(damaged), 2)

    def test_person_without_a_pin(self):
        """they can't get in, so they aren't asked for a PIN either"""
        pin = self.anna()
        self.ben_id = self.add(name="Ben", phones=self.BEN)
        self.serve()
        self.write(os.path.join(self.run_dir, "tries"), "%s 5 %d\n" % (self.ben_id, UP + LOCK_S))
        c = self.call(self.BEN)
        c.keys(self.pin() + "#")
        c.wait_end()
        self.assertEqual(c.heard(), ["not_set_up", "bye"])
        self.assertIn("call from *******002, Ben, who has no PIN\n", self.logged())
        # and if it is taken away in the middle of a call
        c = self.call()
        c.wait_for("greet")
        people = self.read(self.people).decode()
        self.assertIn("$5$", people)
        self.write(self.people, re.sub(r"\$5\$\S+", "", people))
        self.assertEqual(self.person("Anna")["pin_set"], False)
        c.keys(pin + "#")
        c.wait_for("not_set_up")
        c.wait_end()
        self.assertIn("Anna may no longer do this from this phone", self.logged())
        self.assertEqual(self.rows(), [])

    def test_no_tick(self):
        pin = self.anna(restart="0")
        self.serve()
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#")
        c.wait_for("menu_plain")
        c.keys("1" + pin + "#")
        c.wait_for("not_allowed")
        c.wait_for("menu_plain")
        c.hang_up()
        time.sleep(0.2)
        self.assertEqual(self.restarts(), 0)
        self.assertEqual(self.rows(), [("Anna", self.ANNA, "status", "heard")])

    def test_burst_of_keys(self):
        """seven key frames in one packet"""
        pin = self.anna()
        self.serve()
        c = self.call()
        c.wait_for("greet")
        self.assertEqual(len(pin[:6]), 6)
        c.keys(pin[:7])
        c.keys(pin[7:] + "#")
        c.wait_for("menu_restart")
        c.s.sendall(b"\3\0\1")      # and one frame in two pieces
        time.sleep(0.1)
        c.s.sendall(b"1")
        c.wait_for("warn")

    def test_odd_frames(self):
        """what isn't one key of the twelve changes nothing"""
        pin = self.anna()
        self.serve()
        c = self.call()
        c.wait_for("greet")
        c.keys(pin[:4])
        c.frame(3, b"A")
        c.frame(3, b"")
        c.frame(3, b"99")
        c.frame(3, b"9" * 5000)
        c.frame(0x10, bytes(320) * 3)
        c.frame(1, bytes.fromhex("b" + "204".rjust(31, "f")))        # nobody becomes another caller
        c.frame(0x42, b"9")
        c.keys(pin[4:] + "#")
        c.wait_for("menu_restart")
        c.frame(0)
        until(lambda: c.closed, "the end after a hang-up")

    def test_speech_is_replaced_and_stopped(self):
        pin = self.anna()
        for name in ("greet", "menu_restart", "warn"):
            self.clip(name, 3)
        self.serve()
        c = self.call()
        c.wait_for("greet")
        self.assertEqual(c.playing, "greet")
        c.keys(pin[0])
        time.sleep(0.2)
        self.assertIsNone(c.playing)
        c.keys(pin[1:] + "#")
        c.wait_for("menu_restart", 1.5)
        c.keys("1")
        c.wait_for("warn", 0.5)

    # --- the PIN check ---

    def test_person_removed_mid_call(self):
        pin = self.anna()
        self.serve()
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#1")
        c.wait_for("warn")
        self.ok("del", self.anna_id)
        c.keys(pin + "#")
        c.wait_for("not_set_up")
        c.wait_end()
        time.sleep(0.2)
        self.assertEqual(self.restarts(), 0)
        self.assertNotIn("will_restart", c.heard())
        # the history has no true word for this, so it says nothing
        self.assertEqual(self.rows(), self.restart_rows("Anna", self.ANNA, "")[:2])
        self.assertIn("Anna may no longer do this from this phone", self.logged())

    def test_phone_taken_away_mid_call(self):
        pin, ben = self.anna(), self.ben()
        self.serve()
        for typed, change in [
                ("", dict(phones="204")),                       # no longer theirs
                (pin + "#1", dict(phones="204")),
                (pin + "#1", dict(restart="0"))]:               # may no longer restart
            c = self.call()
            c.wait_for("greet")
            c.keys(typed)
            if typed:
                c.wait_for("warn")
            self.ok("set", stdin=self.lines(id=self.anna_id, **change))
            c.keys(pin + "#")
            c.wait_for("not_set_up")
            c.wait_end()
            self.assertNotIn("will_restart", c.heard())
            self.ok("set", stdin=self.lines(id=self.anna_id))
        # the phone is now Ben's: his PIN doesn't count in the call Anna began
        c = self.call()
        c.wait_for("greet")
        self.ok("set", stdin=self.lines(id=self.anna_id, phones="204"))
        self.ok("set", stdin=self.lines(id=self.ben_id, name="Ben", phones=self.ANNA))
        c.keys(ben + "#")
        c.wait_for("not_set_up")
        c.wait_end()
        time.sleep(0.2)
        self.assertEqual(self.restarts(), 0)

    def test_changes_that_keep_the_call(self):
        """without the tick the status is still theirs; a new name counts at once"""
        pin = self.anna()
        self.serve()
        c = self.call()
        c.wait_for("greet")
        self.ok("set", stdin=self.lines(id=self.anna_id, name="Anne", restart="0"))
        c.keys(pin + "#")
        c.wait_for("router_started")
        self.wait_rows(("Anne", self.ANNA, "status", "heard"))

    def test_new_pin_counts_at_once(self):
        old = self.anna()
        self.serve()
        c = self.call()
        c.wait_for("greet")
        new = self.pin()
        self.ok("set", stdin=self.lines(id=self.anna_id, pin=new))
        c.keys(old + "#")
        c.wait_for("pin_wrong")
        c.keys(new + "#")
        c.wait_for("menu_restart")

    def lock_anna(self):
        """five wrong tries over two calls"""
        c = self.call()
        c.wait_for("greet")
        c.keys(self.pin() + "#" + self.pin() + "#" + self.pin() + "#")
        c.wait_for("pin_wrong_last")
        c.wait_end()
        c = self.call()
        c.wait_for("greet")
        c.keys(self.pin() + "#")
        c.wait_for("pin_wrong")
        self.assertEqual(self.mails(), [])
        c.keys(self.pin() + "#")
        c.wait_for("locked")
        c.wait_end()

    def test_lock_survives_crash(self):
        pin = self.anna()
        self.serve()
        self.write(os.path.join(self.run_dir, "clock-set"), "")
        self.write(self.path("hn.rc"), "4\n")
        self.lock_anna()
        until(self.mails, "the mail")
        until(lambda: "ended with 4" in self.logged(), self.logged)
        self.stop(signal.SIGKILL)
        self.serve()
        c = self.call()
        c.keys(pin + "#")
        c.wait_end()
        self.assertEqual(c.heard(), ["locked", "bye"])
        wrong, locked = ("Anna", self.ANNA, "pin", "wrong"), ("Anna", self.ANNA, "pin", "now-locked")
        self.wait_rows(wrong, wrong, wrong, wrong, locked, ("Anna", self.ANNA, "call", "locked"))
        self.assertIn("a mail could not be queued: house-notify ended with 4", self.logged())
        (args,) = self.mails()
        self.assertEqual(args[:4], ("notice", "housecall-lock", "0", "Phone menu locked for Anna"))
        self.assertRegex(args[4], r"\*{7}001")
        self.assertIn(time.strftime("%Y-%m-%d "), args[4])
        # an hour later, in running time
        self.uptime(UP + LOCK_S - 1)
        c = self.call()
        c.wait_end()
        self.assertEqual(c.heard(), ["locked", "bye"])
        self.uptime(UP + LOCK_S)
        self.call().wait_for("greet")

    def test_locked_beats_the_right_pin(self):
        """locked by a second call: the right PIN doesn't count, nor is it looked at"""
        pin = self.anna()
        self.serve()
        first = self.call()
        first.wait_for("greet")
        first.keys(pin + "#1")
        first.wait_for("warn")
        self.lock_anna()
        first.keys(pin + "#")
        first.wait_for("locked")
        first.wait_end()
        time.sleep(0.2)
        self.assertEqual(self.restarts(), 0)
        self.assertEqual(self.rows()[-1], ("Anna", self.ANNA, "pin", "now-locked"))
        self.assertEqual(len(self.mails()), 1)
        self.assertEqual(self.read(os.path.join(self.run_dir, "tries")).decode(),
                         "%s 5 %d\n" % (self.anna_id, UP + LOCK_S))

    def test_what_cannot_be_counted_locks(self):
        pin = self.anna()
        self.serve()

        def locked(name, text):
            c = self.call()
            c.wait_for("greet")
            before = self.read(name)
            self.write(self.path("new"), text)
            os.rename(self.path("new"), name)
            c.keys(pin + "#")
            c.wait_for("locked")
            c.wait_end()
            c = self.call()                     # and from the first moment
            c.wait_end()
            self.assertEqual(c.heard(), ["locked", "bye"])
            self.write(self.path("new"), before.decode())
            os.rename(self.path("new"), name)
        locked(os.path.join(self.run_dir, "tries"), "rubbish\n")
        locked(self.path("uptime"), "soon\n")
        self.assertEqual((self.mails(), self.restarts()), ([], 0))

    def test_unlock_from_luci(self):
        pin = self.anna()
        self.serve()
        self.lock_anna()
        self.ok("unlock", self.anna_id)
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#")
        c.wait_for("menu_restart")

    # --- more than one call ---

    def test_two_callers(self):
        anna, ben = self.anna(), self.ben()
        self.write(self.path("mr.hold"), "")
        self.serve()
        a = self.call()
        b = self.call(self.BEN)
        a.wait_for("greet")
        b.wait_for("greet")
        # both are asked to confirm; Anna is first
        a.keys(anna + "#1")
        b.keys(ben + "#1")
        a.wait_for("warn")
        b.wait_for("warn")
        a.keys(anna + "#")
        a.wait_for("will_restart")
        b.keys(ben + "#")
        b.wait_for("waiting")
        b.wait_for("menu_restart")
        # Anna's call ends, Ben's doesn't: the restart runs
        a.hang_up()
        until(self.restarts, "the restart")
        b.keys("1")
        b.wait_for("waiting")
        os.unlink(self.path("mr.hold"))
        until(lambda: self.rows()[-1][3] == "ok", "the result")
        b.wait_for("menu_restart")
        b.keys("1")
        b.wait_for("too_soon")
        self.assertEqual(self.restarts(), 1)
        self.assertNotIn("will_restart", b.heard())

    def test_second_caller_asks(self):
        """the restart waits for the end of the call that asked, not of the other"""
        self.anna()
        ben = self.ben()
        self.clip("bye", 5)
        self.serve()
        a = self.call()
        a.wait_for("greet")
        b = self.ask_restart(ben, self.BEN)
        a.hang_up()
        until(lambda: "call over" in self.logged(), "the end of Anna's call")
        time.sleep(0.2)
        self.assertEqual(self.restarts(), 0)
        a = self.call()
        a.wait_for("greet")
        b.hang_up()
        until(self.restarts, "the restart")
        self.assertIsNone(a.closed)

    def test_asked_in_the_same_moment(self):
        """two right PINs in one turn of the loop: only one may hear the promise"""
        anna, ben = self.anna(), self.ben()
        self.serve()
        calls = [self.call(), self.call(self.BEN)]
        for c, pin in zip(calls, (anna, ben)):
            c.wait_for("greet")
            c.keys(pin + "#1")
            c.wait_for("warn")
        self.hold()
        for c, pin in zip(calls, (anna, ben)):
            c.keys(pin + "#")
        self.proc.send_signal(signal.SIGCONT)
        until(lambda: sum("will_restart" in c.heard() for c in calls) == 1 and
              sum("waiting" in c.heard() for c in calls) == 1, lambda: [c.heard() for c in calls])

    def test_third_caller(self):
        self.anna(), self.ben()
        self.serve()
        a, b = self.call(), self.call(self.BEN)
        a.wait_for("greet")
        b.wait_for("greet")
        c = self.call(id=b"")
        until(lambda: c.closed, "the third call closed", 1)
        self.assertEqual(c.at, [])
        # but Asterisk doesn't even try: the house phone rings
        self.assertFalse(self.door())
        self.assertTrue(json.loads(self.cmd("admin", "get").stdout)["ready"])
        a.hang_up()
        until(self.door, "Anna's place free", 1)
        self.call(self.BEN).wait_for("greet")
        self.assertIsNone(b.closed)

    def test_program_dies_mid_call(self):
        self.anna()
        self.serve()
        c = self.call()
        c.wait_for("greet")
        self.assertRegex(self.cmd("door", "Local", self.ANNA).stdout, rb"\Aa[f0-9-]{35}\n\Z")
        self.stop(signal.SIGKILL)
        until(lambda: c.closed, "the end of the call")
        r = self.cmd("door", "Local", self.ANNA)
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, b"", b""))

    # --- the sound ---

    def test_sound_never_stops(self):
        """also while PINs are checked and programs run that take their time"""
        pin = self.anna()
        self.write(self.path("hn.sleep"), "1\n")
        self.write(self.path("mr.hold"), "")
        self.serve()
        c = self.call()
        c.wait_for("greet")
        c.keys(self.pin() + "#" + self.pin() + "#")
        c.wait_for("pin_wrong")
        c.keys(pin + "#")
        c.wait_for("menu_restart")
        c.keys("*")
        c.wait_for("menu_restart")
        time.sleep(0.5)                 # nothing is said
        c.keys("1" + pin + "#")
        c.wait_end()
        self.assertLess(c.longest_gap(), 0.5)
        # 50 frames a second, from the first moment to the last
        long = c.hangup - c.began
        self.assertLess(c.at[0] - c.began, 0.1)
        self.assertLess(c.hangup - c.at[-1], 0.1)
        self.assertAlmostEqual(len(c.at), long * 50, delta=max(5, long * 5))

    def test_never_blocks(self):
        """one types PINs, another listens; the lock mail and a restart run"""
        pin, ben = self.anna(), self.ben()
        self.write(self.path("hn.sleep"), "1\n")
        self.write(self.path("mr.hold"), "")
        self.clip("greet", 4)
        self.serve()
        self.ask_restart(pin).hang_up()
        until(self.restarts, "the restart")
        b = self.call(self.BEN)
        b.wait_for("greet")
        self.lock_anna()
        until(self.mails, "the mail")
        until(lambda: time.monotonic() - b.began > 2.5, "2.5 seconds: the mail has gone out")
        self.assertLess(b.longest_gap(), 0.5)
        self.assertTrue(all(c.longest_gap() < 0.5 for c in self.callers))
        os.unlink(self.path("mr.hold"))
        until(lambda: self.texts(), "the text")
        self.assertIsNone(b.closed)

    def test_flood_of_long_frames(self):
        """one peer sends rubbish as fast as it can: the other call goes on"""
        pin, ben = self.anna(), self.ben()
        self.serve()
        a, b = self.call(), self.call(self.BEN)
        a.wait_for("greet")
        b.wait_for("greet")
        # All 0xff: the kind, the length and what follows. A loaded PC may be too
        # slow for this to matter; test_reader.c counts the bytes.
        with open(self.path("rubbish"), "wb") as f:
            f.write(b"\xff" * (3 + 0xffff) * 32)
        b.s.setblocking(True)       # cat can't wait for room by itself
        flood = subprocess.Popen(["sh", "-c", 'while [ -e "$0" ]; do cat "$0"; done', self.path("rubbish")],
                                 stdout=b.s, stderr=subprocess.DEVNULL)
        self.procs.append(flood)
        time.sleep(0.2)
        a.keys(pin + "#")
        a.wait_for("menu_restart")
        time.sleep(1.2)
        self.assertLess(max(a.longest_gap(), b.longest_gap()), 0.5)
        os.unlink(self.path("rubbish"))
        flood.wait(5)
        b.keys(ben + "#")           # after it the frames are found again
        b.wait_for("menu_restart")

    def test_after_a_stall_ten_frames(self):
        self.anna()
        self.serve()
        c = self.call()
        c.wait_for("greet")
        self.hold()
        time.sleep(0.1)
        n = len(c.at)
        time.sleep(0.9)
        self.proc.send_signal(signal.SIGCONT)
        began = time.monotonic()
        time.sleep(0.4)
        came = [t for t in c.at[n:] if t < began + 0.4]
        self.assertLessEqual(len(came), 10 + 20 + 2)
        self.assertGreaterEqual(len([t for t in came if t < came[0] + 0.1]), 10)

    def test_stalled_reader(self):
        """Asterisk stops reading for 2 s: what no longer fits is left out,
        and what arrives is whole frames"""
        pin = self.anna()
        self.serve()
        c = self.call(narrow=True)
        c.wait_for("greet")
        c.reading.clear()
        time.sleep(2)
        c.reading.set()
        time.sleep(0.3)
        self.assertEqual(c.wrong, [])
        came, due = len(c.at), (time.monotonic() - c.began) * 50
        self.assertLess(came, due - 20)         # or the socket was never full
        c.keys(pin + "#")
        c.wait_for("menu_restart")
        self.assertEqual(c.heard(), ["greet"] + self.STATUS + ["menu_restart"])

    def test_missing_clip(self):
        pin = self.anna()
        os.unlink(self.path("voice", "lte_ready.sln"))
        self.serve()
        c = self.call()
        c.wait_for("greet")
        for _ in range(2):
            c.keys(pin + "#" if _ == 0 else "*")
            c.wait_for("menu_restart")
        without = [n for n in self.STATUS if n != "lte_ready"] + ["menu_restart"]
        self.assertEqual(c.heard(), ["greet"] + without * 2)
        self.assertEqual(self.logged().count("voice clip lte_ready"), 1)

    # --- the restart and what is said about it ---

    def test_hangup_at_every_step(self):
        """only the confirmed restart runs, also if the PIN, its # and the
        hang-up come in one moment"""
        pin = self.anna()
        self.serve()
        for keys, clip, more in [("", None, ""), (pin[:7], None, ""), (pin + "#", "menu_restart", ""),
                                 (pin + "#1", "warn", ""), (pin + "#1", "warn", pin),
                                 (pin + "#1", "warn", "*")]:
            c = self.call()
            c.wait_for("greet")
            c.keys(keys)
            if clip:
                c.wait_for(clip)
            c.keys(more)
            c.hang_up()
            until(lambda: self.logged().count("call over") == len(self.callers), "the end of the call")
        self.uptime(UP + 20)
        time.sleep(0.2)
        self.assertEqual(self.restarts(), 0)
        c = self.call()
        c.wait_for("greet")
        self.hold()
        c.keys(pin + "#1" + pin + "#")
        c.hang_up()
        self.proc.send_signal(signal.SIGCONT)
        until(self.restarts, "the restart")
        self.wait_rows(*([("Anna", self.ANNA, "status", "heard")]
                         + [("Anna", self.ANNA, "status", "heard"), ("Anna", self.ANNA, "restart", "asked")] * 3
                         + self.restart_rows("Anna", self.ANNA, "ok")))

    def test_every_result(self):
        """the history, the text and the mail say what is known, and no more"""
        pin = self.anna()
        self.serve()
        gone, reason = "The house is still offline.", "the modem is missing or another restart was running"
        didnt = "House modem restart at HH:MM, asked by Anna, didn't work."
        for i, (rc, saved, row, text) in enumerate([
                (0, ("ok", "ok (ping 40 ms)", "ok"), "ok", "House modem restarted at HH:MM, as Anna asked. " + gone),
                (0, ("ok", "off on purpose", "ok"), "ok", "House modem restarted at HH:MM, as Anna asked. " + gone),
                (0, ("ok", "not back", "ok"), "ok-no-4g",
                 "House modem restarted at HH:MM, as Anna asked. 4G is still not back."),
                (0, ("ok", "ok (ping 40 ms)", "not back"), "ok-no-texts",
                 "House modem restarted at HH:MM, as Anna asked. " + gone),
                (0, ("ok", "not back", "not back"), "ok-neither",
                 "House modem restarted at HH:MM, as Anna asked. 4G is still not back."),
                # the file says something else than the exit code: how it ended isn't known
                (0, ("failed:vanish", "not checked", "not checked"), "ok",
                 "House modem restarted at HH:MM, as Anna asked. " + gone),
                (1, ("failed:vanish", "not checked", "not checked"), "failed", didnt + " The modem is still running."),
                (1, ("failed:proof", "ok (ping 40 ms)", "ok"), "failed", didnt + " The modem is still running."),
                (1, ("ok", "ok (ping 40 ms)", "ok"), "failed", didnt),
                (2, None, "refused", "House modem not restarted at HH:MM (asked by Anna): " + reason + "."),
                # codes that modem-restart doesn't have
                (77, None, "failed", didnt)]):
            with self.subTest(rc=rc, saved=saved):
                self.uptime(UP + (i + 1) * 1000)
                self.write(os.path.join(self.run_dir, "clock-set"), "")
                if saved:
                    self.result(*saved, rc=rc)
                else:
                    if os.path.exists(self.path("mr.result")):
                        os.unlink(self.path("mr.result"))
                    self.write(self.path("mr.rc"), "%d\n" % rc)
                self.write(self.notes, "")
                self.write(self.history, "")
                self.ask_restart(pin).hang_up()
                until(self.texts, "the text")
                self.wait_rows(*self.restart_rows("Anna", self.ANNA, row))
                (said,) = self.texts()
                self.assertEqual(re.sub(r"\d\d:\d\d", "HH:MM", said), text)
                self.assertIn(said[said.index(" at ") + 4:][:5],
                              [time.strftime("%H:%M", time.localtime(time.time() - s)) for s in (0, 30)])
                note = {2: "refused", 77: "failed"}.get(rc, "done")
                if (rc, (saved or ("",))[0]) in ((0, "failed:vanish"), (1, "ok")):
                    note = "failed" if rc else "no-details"
                if note in ("refused", "failed"):
                    until(self.mails, "the mail")
                self.assertEqual(len(self.mails()), note in ("refused", "failed"))
                own = self.read(os.path.join(self.run_dir, "last-restart")).decode()
                self.assertEqual(own, "up=%d\nboot=boot-a\nres=%s\n" % (UP + (i + 1) * 1000, note))
        self.assertEqual(os.stat(os.path.join(self.run_dir, "last-restart")).st_mode & 0o7777, 0o600)

    def test_no_text_when_modem_is_gone(self):
        pin = self.anna()
        self.result("failed:back", "not checked", "not checked")
        self.serve()
        self.ask_restart(pin).hang_up()
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "failed"))
        time.sleep(0.3)
        self.assertEqual((self.texts(), self.mails()), ([], []))

    def test_result_file_too_old(self):
        """exit 0 without a new last-result: 4G didn't come back in an earlier
        restart, and that isn't told as this one's"""
        pin = self.anna()
        old = "up=%d\nboot=%s\nkind=auto\nwho=lte-standby\nres=%s\nlte=not back\nsms=not back\n"
        self.serve()
        for i, (up, boot, res, rc) in enumerate([
                (-1, "boot-a", "ok", 0), (0, "boot-b", "ok", 0), (-1, "boot-a", "failed:back", 1)]):
            now = UP + (i + 1) * 1000
            self.uptime(now)
            self.write(self.path("last-result"), old % (now + up, boot, res))
            self.write(self.path("mr.rc"), "%d\n" % rc)
            self.write(self.notes, "")
            self.write(self.history, "")
            self.ask_restart(pin).hang_up()
            until(self.texts, "the text")
            self.wait_rows(*self.restart_rows("Anna", self.ANNA, "failed" if rc else "ok"))
            self.assertEqual(self.texts(), ["House modem restart, asked by Anna, didn't work." if rc else
                                            "House modem restarted, as Anna asked. The house is still offline."])

    NO_RESULT = ("notice", "housecall-restart", "0", "Modem restart, asked by Anna: result not known")
    CHECK_IT = (" Check the modem: run \"modem-restart status\" on the router. If calls and 4G stay dead, "
                "switch the router's power off and on.")

    def older_success(self):
        """an earlier restart, that worked"""
        self.write(self.path("last-result"), "up=%d\nboot=boot-a\nkind=auto\nwho=lte-standby\nres=ok\n"
                                             "lte=ok (ping 40 ms)\nsms=ok\n" % (UP - 700))

    def news(self, pin):
        """what the voice says about the last restart, [] = nothing"""
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#")
        c.wait_for("menu_restart")
        c.hang_up()
        heard = c.heard()
        return heard[heard.index("restart"):heard.index("router_started")] if "restart" in heard else []

    def test_killed_restart(self):
        """no result and no mail of its own: the service says so, once, and the
        voice doesn't tell an older restart as this one"""
        pin = self.anna()
        self.uptime(UP)
        self.older_success()
        self.serve()
        # the second is what its own trap makes of a SIGTERM
        for i, end in enumerate(("kill -9 $$", "trap 'exit 1' TERM; kill $$; sleep 9")):
            with self.subTest(end=end):
                now = UP + i * 5000
                self.uptime(now)
                self.write(self.notes, "")
                self.write(self.history, "")
                self.write(self.path("modem-restart"), "#!/bin/sh\n%s\n" % end, 0o755)
                self.ask_restart(pin).hang_up()
                until(lambda: self.texts() and self.mails(), "text and mail")
                self.wait_rows(*self.restart_rows("Anna", self.ANNA, "failed"))
                self.assertEqual(self.texts(), ["House modem restart, asked by Anna, didn't work."])
                time.sleep(0.2)
                self.assertEqual(self.mails(), [self.NO_RESULT + (
                    "Anna asked for it by phone. It was started and ended without a known result." + self.CHECK_IT,)])
                self.assertEqual(self.own(), "up=%d\nboot=boot-a\nres=failed\n" % now)
                self.uptime(now + 120)
                self.assertEqual(self.news(pin), ["restart", "n2", "minutes", "ago", "failed"])
                self.assertEqual(self.ask_waiting(pin), "too_soon")
                self.stop()                             # nor does a new start forget it
                self.serve()
                self.uptime(now + 899)
                self.assertEqual(self.ask_waiting(pin), "too_soon")
                self.uptime(now + 900)
                self.assertEqual(self.ask_waiting(pin), "warn")

    def test_result_not_written(self):
        """last-result can't be written, and an older one is still there. With
        exit 0 modem-restart has sent its mail all the same (result_write_fails in
        scripts/modemrecovery/test.sh). After exit 1 that isn't sure: its end by
        a signal has the same code."""
        pin = self.anna()
        self.older_success()
        self.serve()
        for i, (rc, row, note, said) in enumerate([
                (0, "ok", "no-details", []), (1, "failed", "failed", ["restart", "n2", "minutes", "ago", "failed"])]):
            with self.subTest(rc=rc):
                now = UP + i * 5000
                self.uptime(now)
                self.write(self.notes, "")
                self.write(self.history, "")
                self.write(self.path("mr.rc"), "%d\n" % rc)
                self.ask_restart(pin).hang_up()
                until(self.texts, "the text")
                self.wait_rows(*self.restart_rows("Anna", self.ANNA, row))
                time.sleep(0.2)
                self.assertEqual([m[:4] for m in self.mails()], [self.NO_RESULT] * rc)
                self.assertEqual(self.own(), "up=%d\nboot=boot-a\nres=%s\n" % (now, note))
                self.uptime(now + 120)
                self.assertEqual(self.news(pin), said)
                self.uptime(now + 899)
                self.assertEqual(self.ask_waiting(pin), "too_soon")

    def test_restart_cannot_be_started(self):
        pin = self.anna()
        os.unlink(self.path("modem-restart"))
        self.serve()
        self.ask_restart(pin).hang_up()
        until(lambda: self.texts() and self.mails(), "text and mail")
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "refused"))
        why = "the program that restarts it could not be started."
        self.assertEqual(self.texts(), ["House modem not restarted (asked by Anna): " + why])
        self.assertIn(why, self.mails()[0][4])
        self.uptime(UP + 1)
        self.ask_restart(pin)       # nothing was done: no 15 minutes, nothing waits

    @unittest.skipIf(os.geteuid() == 0, "root has no limit")
    def test_no_new_process(self):
        """the router has no memory left for a process: said where it can be"""
        pin = self.anna()
        self.serve()
        c = self.ask_restart(pin)
        soft, hard = resource.prlimit(self.proc.pid, resource.RLIMIT_NPROC)
        resource.prlimit(self.proc.pid, resource.RLIMIT_NPROC, (0, hard))
        c.hang_up()
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "refused"))
        until(lambda: "no mail, house-notify can't be started" in self.logged(), self.logged)
        self.assertIn("no text, house-notify can't be started", self.logged())
        resource.prlimit(self.proc.pid, resource.RLIMIT_NPROC, (soft, hard))
        self.uptime(UP + 1)
        self.ask_restart(pin).hang_up()
        until(self.restarts, "the restart")

    def test_text_only_when_offline(self):
        """offline-text decides; whatever it answers, it is asked once"""
        pin = self.anna()
        self.serve()
        for i, (rc, says) in enumerate([(0, "a text is on its way"), (1, "nobody could be texted"),
                                        (3, "the house is online"), (9, "no text: house-notify ended with 9")]):
            self.uptime(UP + (i + 1) * 1000)
            self.write(self.path("hn.rc"), "%d\n" % rc)
            self.ask_restart(pin).hang_up()
            until(lambda: says in self.logged(), self.logged)
            self.assertEqual(len(self.texts()), i + 1)

    def test_tries_again_while_a_call_is_up(self):
        """every 15 s of running time, and then it works"""
        pin = self.anna()
        self.write(self.path("mr.rc"), "3\n3\n0\n")
        self.serve(fast=True)
        self.ask_restart(pin).hang_up()
        until(lambda: self.restarts() == 1, "the first try")
        until(lambda: "a call is up" in self.logged(), "its end")
        self.uptime(UP + 14)
        time.sleep(0.3)
        self.assertEqual(self.restarts(), 1)
        self.assertEqual(self.ask_waiting(pin), "waiting")
        self.uptime(UP + 15)
        until(lambda: self.restarts() == 2, "the second try")
        until(lambda: self.logged().count("a call is up") == 2, "its end")
        self.uptime(UP + 30)
        until(lambda: self.restarts() == 3, "the third try")
        until(lambda: self.rows()[-1][3] == "ok", self.rows)
        self.assertEqual([r[3] for r in self.rows()], ["heard", "asked", "confirmed", "heard", "ok"])

    def ask_waiting(self, pin):
        """what the answer to 1 is, now. On a slow machine the news starts
        before 1 cuts it off"""
        def answer():
            return [x for x in c.heard()[1:] if x not in self.STATUS + ["stale"]]
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#1")
        until(answer, "an answer")
        c.hang_up()
        return answer()[0]

    def test_mail_when_nothing_restarted(self):
        pin = self.anna()
        self.write(self.path("mr.rc"), "2\n")
        self.serve(fast=True)
        self.ask_restart(pin).hang_up()
        until(lambda: self.mails() and self.texts(), "mail and text")
        time.sleep(0.2)
        (mail,), (text,) = self.mails(), self.texts()
        self.assertEqual(mail[:4], ("notice", "housecall-restart", "0", "Modem not restarted, as Anna asked"))
        self.assertIn("the modem is missing or another restart was running", mail[4])
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "refused"))
        # and a call that never ends
        self.write(self.notes, "")
        self.write(self.path("mr.rc"), "3\n")
        self.write(self.history, "")
        self.ask_restart(pin).hang_up()
        for t in range(0, 300, 15):
            self.uptime(UP + t)
            until(lambda: self.restarts() == t // 15 + 1, lambda: "try %d" % (t // 15 + 1))
            until(lambda: self.logged().count("a call is up") == t // 15 + 1, "its end")
        self.assertEqual(self.mails() + self.texts(), [])
        self.uptime(UP + 300)
        until(lambda: self.mails() and self.texts(), "mail and text")
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "gave-up"))
        time.sleep(0.2)
        (mail,), (text,) = self.mails(), self.texts()
        self.assertEqual(mail[:4], ("notice", "housecall-restart", "0", "Modem not restarted, as Anna asked"))
        self.assertIn("calls kept the line busy", mail[4])
        self.assertEqual(text, "House modem not restarted (asked by Anna): calls kept the line busy.")
        self.assertEqual(self.restarts(), 20)
        self.assertEqual(self.read(os.path.join(self.run_dir, "last-restart")).decode(),
                         "up=%d\nboot=boot-a\nres=gave-up\n" % (UP + 300))

    def test_limit_survives_crash(self):
        pin = self.anna()
        self.serve()
        self.ask_restart(pin).hang_up()
        self.wait_rows(*self.restart_rows("Anna", self.ANNA, "ok"))
        until(self.texts, "the text")
        self.stop(signal.SIGKILL)
        self.serve()
        for up, answer in (UP + 1, "too_soon"), (UP + 899, "too_soon"), (UP + 900, "warn"):
            self.uptime(up)
            c = self.call()
            c.wait_for("greet")
            c.keys(pin + "#1")
            c.wait_for(answer)
            c.hang_up()
        # what doesn't count: another start of the router, the future, nothing done
        for text, answer in [("up=990\nboot=boot-a\nres=done\n", "too_soon"),
                             ("up=990\nboot=boot-b\nres=done\n", "warn"),
                             ("up=1001\nboot=boot-a\nres=done\n", "warn"),
                             ("up=990\nboot=boot-a\nres=refused\n", "warn")]:
            self.stop()
            self.uptime(UP)
            self.write(os.path.join(self.run_dir, "last-restart"), text)
            self.serve()
            c = self.call()
            c.wait_for("greet")
            c.keys(pin + "#1")
            c.wait_for(answer)
            c.hang_up()

    def test_children_are_clean(self):
        """no blocked signal, no socket of ours: a script that waits for its own
        children would hang, and Asterisk would think the call goes on"""
        pin = self.anna()
        self.ben()
        # BusyBox, as on the router: the PC's own sh empties the mask by itself
        self.write(self.path("modem-restart"), """#!%s sh
{
	# its own, inherited: the shell's are all blocked for a moment in fork()
	grep -E '^(SigBlk|SigIgn)' /proc/self/status
	ls -l /proc/$$/fd
	cut -d ' ' -f 5,6 /proc/$$/stat; echo "me $$"
	sleep 30 & kill $!; wait $!; echo "waited $?"
} > "%s" 2>&1
echo noise; echo noise >&2
mv "%s" "%s"
""" % (shutil.which("busybox"), self.path("child.new"), self.path("child.new"), self.path("child")), 0o755)
        self.serve()
        self.call(self.BEN).wait_for("greet")       # so a call's socket is open
        self.ask_restart(pin).hang_up()
        until(lambda: self.read(self.path("child")), "the child")
        told = self.read(self.path("child")).decode()
        self.assertRegex(told, r"SigBlk:\s0{16}\n")
        ignored = int(re.search(r"SigIgn:\s([0-9a-f]+)", told).group(1), 16)
        self.assertFalse(ignored & (1 << signal.SIGPIPE - 1 | 1 << signal.SIGCHLD - 1), told)
        self.assertNotIn("socket", told)
        self.assertNotIn("signalfd", told)
        self.assertIn("waited 143", told)
        me = re.search(r"me (\d+)", told).group(1)
        self.assertIn("%s %s\n" % (me, me), told)           # a session of its own
        self.assertNotIn("noise", self.logged())

    def own(self):
        """last-restart: the service's own note about the last one"""
        return (self.read(os.path.join(self.run_dir, "last-restart")) or b"").decode()

    def test_restart_survives_stop(self):
        """it runs to its end, and counts for the 15 minutes, also after a crash"""
        pin = self.anna()
        self.result("ok")
        lost = "a restart is running: its result will not be recorded"
        for i, sig in enumerate((signal.SIGTERM, signal.SIGKILL)):
            with self.subTest(sig=sig):
                now = UP + i * 5000
                self.uptime(now)
                self.write(self.notes, "")
                self.write(self.history, "")
                self.write(self.path("mr.hold"), "")
                self.serve()
                self.ask_restart(pin).hang_up()
                until(self.restarts, "the restart")
                self.assertEqual(self.own(), "up=%d\nboot=boot-a\nres=started\n" % now)
                self.assertEqual(self.stop(sig), 0 if sig == signal.SIGTERM else -sig)
                self.assertEqual(self.logged().count(lost), 1)      # only a clean stop can say it
                self.serve()
                self.uptime(now + 899)
                self.assertEqual(self.ask_waiting(pin), "too_soon")
                self.uptime(now + 900)
                self.assertEqual(self.ask_waiting(pin), "warn")
                os.unlink(self.path("mr.hold"))
                until(lambda: "modem-restart ended 0" in self.noted(), "the end of the restart")
                self.assertIn("res=ok", self.read(self.path("last-result")).decode())
                self.assertEqual(self.restarts(), 1)
                self.assertEqual((self.texts(), self.mails()), ([], []))
                self.assertEqual({r[3] for r in self.rows()}, {"heard", "asked", "confirmed"})
                self.stop()

    def test_stop_while_a_restart_waits(self):
        """the voice has promised a mail or a text, so a stop sends them"""
        pin = self.anna()
        self.serve()
        self.write(os.path.join(self.run_dir, "clock-set"), "")
        self.ask_restart(pin).hang_up()             # an earlier one, with a time
        until(self.texts, "its text")
        for i, late in enumerate((False, True)):
            with self.subTest(hang_up_in_the_same_moment=late):
                self.uptime(UP + 1000 * (i + 1))
                self.write(self.notes, "")
                self.write(self.history, "")
                c = self.ask_restart(pin)
                if late:
                    self.hold()
                    c.hang_up()
                    self.proc.send_signal(signal.SIGTERM)
                    self.proc.send_signal(signal.SIGCONT)
                    self.assertEqual(self.proc.wait(5), 0)
                else:
                    self.assertEqual(self.stop(), 0)
                until(lambda: self.mails() and self.texts(), "mail and text")
                time.sleep(0.2)
                self.assertEqual(self.rows(), self.restart_rows("Anna", self.ANNA, "gave-up"))
                (mail,), (text,) = self.mails(), self.texts()
                self.assertEqual(mail[:4], ("notice", "housecall-restart", "0",
                                            "Modem not restarted, as Anna asked"))
                self.assertEqual(mail[4], "Anna asked for it by phone. It was not done: the phone menu was stopped.")
                self.assertEqual(text, "House modem not restarted (asked by Anna): the phone menu was stopped.")
                self.assertEqual(self.restarts(), 0)
                self.assertIn("res=gave-up\n", self.own())
                self.serve()                        # nothing was done: no 15 minutes
                self.assertEqual(self.ask_waiting(pin), "warn")

    def test_a_put_off_restart_leaves_no_limit(self):
        """exit 3, a call was up: nothing happened, so last-restart is as before"""
        pin = self.anna()
        self.write(self.path("mr.rc"), "3\n")
        before = "up=%d\nboot=boot-a\nres=refused\n" % (UP - 50)
        for i, (sig, old) in enumerate(((signal.SIGKILL, ""), (signal.SIGKILL, before), (signal.SIGTERM, before))):
            with self.subTest(sig=sig, old=old):
                last = os.path.join(self.run_dir, "last-restart")
                if old:
                    self.write(last, old)
                elif os.path.exists(last):
                    os.unlink(last)
                self.write(self.path("mr.hold"), "")
                self.serve()
                self.ask_restart(pin).hang_up()
                until(lambda: self.restarts() == i + 1, "the restart")
                self.assertIn("res=started\n", self.own())
                os.unlink(self.path("mr.hold"))
                until(lambda: self.logged().count("a call is up") == i + 1, "its end")
                self.assertEqual(self.own(), old)
                self.assertEqual(os.path.exists(last), bool(old))
                if old:
                    self.assertEqual(os.stat(last).st_mode & 0o7777, 0o600)
                self.stop(sig)
                self.assertEqual(self.logged().count("will not be recorded"), 0)
                self.serve()
                self.assertEqual(self.ask_waiting(pin), "warn")
                self.stop()

    def test_restart_without_an_end(self):
        """after 30 minutes nobody waits for it any more, and it isn't killed"""
        pin = self.anna()
        self.write(self.path("mr.hold"), "")
        self.write(os.path.join(self.run_dir, "clock-set"), "")
        self.serve(fast=True)
        self.ask_restart(pin).hang_up()
        until(self.restarts, "the restart")
        # what it has written until now says nothing about how it ends
        self.write(self.path("last-result"),
                   "up=%d\nboot=boot-a\nkind=manual\nwho=manual\nres=failed:vanish\nlte=x\nsms=x\n" % (UP + 5))
        self.uptime(UP + 1799)
        time.sleep(0.3)
        self.assertEqual(self.ask_waiting(pin), "waiting")
        self.assertEqual((self.rows()[3:], self.texts()), ([("Anna", self.ANNA, "status", "heard")], []))
        self.assertEqual(self.mails(), [])
        self.uptime(UP + 1800)
        until(lambda: self.texts() and self.mails(), "text and mail")
        hhmm = lambda text: re.sub(r"\d\d:\d\d", "HH:MM", text)
        self.assertEqual([hhmm(t) for t in self.texts()], ["House modem restart at HH:MM, asked by Anna, didn't work."])
        (mail,) = self.mails()
        self.assertEqual(mail[:4], self.NO_RESULT)
        self.assertEqual(hhmm(mail[4]), "Anna asked for it by phone. It was started at HH:MM and has not ended after "
                                        "30 minutes." + self.CHECK_IT)
        self.assertEqual(self.rows()[4:], [("Anna", self.ANNA, "restart", "failed")])
        self.assertIn("has not ended after 30 minutes", self.logged())
        self.assertEqual(self.own(), "up=%d\nboot=boot-a\nres=failed\n" % (UP + 1800))
        self.uptime(UP + 1800 + 899)
        self.assertEqual(self.ask_waiting(pin), "too_soon")
        os.unlink(self.path("mr.hold"))
        until(lambda: "modem-restart ended 0" in self.noted(), "its late end")
        time.sleep(0.2)
        self.assertEqual((len(self.texts()), len(self.mails())), (1, 1))
        self.assertEqual([r[3] for r in self.rows()], ["heard", "asked", "confirmed", "heard", "failed", "heard"])
        self.uptime(UP + 1800 + 900)
        self.assertEqual(self.ask_waiting(pin), "warn")

    def test_history_unwritable(self):
        pin = self.anna()
        shutil.rmtree(self.path("log"))
        self.serve()
        self.call("0700000009").wait_end()
        self.ask_restart(pin).hang_up()
        until(self.restarts, "the restart")
        until(lambda: self.logged().count("not in the history") == 5, self.logged)
        lines = [l for l in self.logged().splitlines() if "history" in l]
        self.assertEqual(len(lines), 5, lines)
        for line in lines:
            self.assertNotRegex(line, r"\*|\d")
        self.assertIn("Anna", lines[1])
        self.assertFalse(os.path.exists(self.path("log")))

    def test_history_says_if_the_clock_is_set(self):
        self.anna()
        self.serve()
        for i, clock in enumerate(("unset", "ok")):
            self.call("0700000009").wait_end()
            until(lambda: len(self.rows()) == i + 1, "a row")
            time_, said = self.read(self.history).decode().splitlines()[i].split(",")[:2]
            self.assertEqual(said, clock)
            self.assertLess(abs(time.time() - time.mktime(time.strptime(time_, "%Y-%m-%d %H:%M:%S"))), 5)
            self.write(os.path.join(self.run_dir, "clock-set"), "")

    # --- the limits of time; all waits are divided by 20 ---

    def took(self, want, seconds):
        """not much earlier (a frame or two); later only as a busy PC explains"""
        self.assertGreater(seconds, want - 0.05)
        self.assertLess(seconds, want + 0.19)

    def test_no_id_in_time(self):
        pin = self.anna()
        self.serve(fast=True)
        c = self.call(id=b"")
        c.keys(pin + "#")           # keys don't count without an ID
        until(lambda: c.closed, "the end")
        self.took(0.25, c.closed - c.began)
        self.assertGreater(len(c.at), 5)            # sound from the first moment
        self.assertEqual(c.heard(), [])
        for id in (bytes(16), b"\xff" * 16, b"\xaf" * 15, bytes.fromhex("c" + "f" * 21 + self.ANNA)):
            c = self.call(id=id)
            until(lambda: c.closed, "the end")
            self.assertEqual(c.heard(), [])
        self.assertEqual(self.rows(), [])

    def test_silence(self):
        """10 s from the end of the speech: once more, then goodbye"""
        pin = self.anna()
        self.clip("greet", 0.8)
        self.serve(fast=True)
        c = self.call()
        first, second = c.wait_for("greet"), c.wait_for("greet")
        self.took(0.8 + 0.5, second - first)
        self.took(0.8 + 0.5, c.wait_for("bye") - second)
        c.wait_end()
        # a key starts the 10 s anew, and the repeat too
        c = self.call()
        c.wait_for("greet")
        for i in range(4):
            time.sleep(0.3)
            c.keys("9")
        last = time.monotonic()
        self.took(0.5, c.wait_for("greet") - last)
        c.keys(pin + "#")
        c.wait_for("menu_restart")
        c.keys("1")
        c.wait_for("warn")
        c.wait_for("warn")
        c.wait_for("bye")
        c.wait_end()

    def test_silence_without_any_clip(self):
        pin = self.anna()
        for name in self.clips:
            os.unlink(self.path("voice", name + ".sln"))
        self.serve(fast=True)
        c = self.call()
        c.wait_end()
        self.took(0.5 + 0.5, c.hangup - c.began)
        c = self.call()
        c.keys(pin + "#1" + pin + "#")
        c.wait_end()
        until(self.restarts, "the restart")

    def test_three_minutes_in_all(self):
        pin = self.anna()
        self.serve(fast=True)
        c = self.call()
        c.wait_for("greet")
        c.keys(pin + "#")
        while "bye" not in c.heard():
            self.assertLess(time.monotonic() - c.began, 10)
            time.sleep(0.2)
            c.keys("*")
        self.took(9.0, c.said[-1][1] - c.began)
        c.wait_end()

    def test_caller_never_hangs_up(self):
        """the program ends the call, and the restart runs"""
        pin = self.anna()
        self.serve(fast=True)
        c = self.ask_restart(pin)
        until(lambda: c.hangup, "the hang-up")
        until(lambda: c.closed, "the end")
        self.took(0.1, c.closed - c.hangup)
        self.assertEqual(c.heard()[-1], "bye")
        until(self.restarts, "the restart")

    def test_stuck_peer_never_holds_the_restart(self):
        """it asks for a restart, then neither reads nor closes"""
        pin = self.anna()
        self.serve(fast=True)
        c = self.call(narrow=True)
        c.wait_for("greet")
        c.reading.clear()
        time.sleep(1)               # until nothing fits any more
        c.keys(pin + "#1" + pin + "#")
        until(self.restarts, "the restart")
        c.hang_up()
        c.wrong = []                # the last frame can't have come whole

    def test_speech_without_an_end(self):
        """30 s after the goodbye began the call is over, whatever is still said"""
        pin = self.anna()
        self.clip("will_restart", 5)
        self.serve(fast=True)
        c = self.ask_restart(pin)
        began = c.said[-1][1]
        until(lambda: c.closed, "the end")
        self.took(1.5, c.closed - began)
        until(self.restarts, "the restart")

    # --- the service ---

    def door(self):
        r = self.cmd("door", "Local", self.ANNA)
        self.assertEqual((r.returncode, r.stderr), (0, b""))
        return r.stdout != b""

    def test_door_closed(self):
        """the menu off; nobody with a PIN; the ready file of a dead process,
        its number used by another program"""
        ready = os.path.join(self.run_dir, "ready")
        self.write(self.conf, "config trunk 'main'\n\toption house_menu '0'\n")
        self.anna()
        self.serve()
        self.assertEqual((self.ready(), self.door()), (None, False))
        self.stop()
        self.write(self.conf, "config trunk 'main'\n\toption house_menu '1'\n")
        self.ok("del", self.anna_id)
        self.add(name="Ben", phones=self.BEN)
        self.serve()
        self.assertEqual((self.ready(), self.door()), (None, False))
        self.stop()
        self.ok("set", stdin=self.lines(id=self.person("Ben")["id"], name="Ben", pin=self.pin()))
        self.serve()
        self.assertTrue(self.door())
        self.assertRegex(self.read(ready).decode(), r"\A%d [0-9]+ 2\n\Z" % self.proc.pid)
        self.assertEqual(os.stat(ready).st_mode & 0o7777, 0o644)
        self.stop(signal.SIGKILL)
        self.assertIsNotNone(self.ready())
        self.assertFalse(self.door())
        self.write(ready, ready_text(os.getpid()), 0o644)
        self.assertFalse(self.door())
        # what a dead one left goes when the next one starts with the menu off
        self.write(self.conf, "")
        self.serve()
        self.assertIsNone(self.ready())

    def test_hup_changes_ready(self):
        """and the calls that are up go on"""
        pin = self.anna()
        ready = os.path.join(self.run_dir, "ready")
        self.serve()
        c = self.call()
        c.wait_for("greet")

        def after_hup(there):
            self.proc.send_signal(signal.SIGHUP)
            until(lambda: (self.ready() is not None) == there, "ready: %s" % there)
        people = self.read(self.people).decode()
        for text in "config trunk 'main'\n\toption house_menu '0'\n", None:
            if text:
                self.write(self.conf, text)
            else:
                os.unlink(self.conf)
            after_hup(False)
            self.write(self.conf, "config trunk 'main'\n\toption house_menu '1'\n")
            after_hup(True)
        self.write(self.people, "rubbish\n")
        after_hup(False)
        self.write(self.people, people)
        after_hup(True)
        os.unlink(ready)                    # `admin off`, then on again
        after_hup(True)
        self.ok("set", stdin=self.lines(id=self.anna_id))       # through the reload of admin
        self.ok("del", self.anna_id)
        until(lambda: self.ready() is None, "nobody has a PIN")
        self.write(self.people, people)
        c.keys(pin + "#")
        c.wait_for("menu_restart")

    def beat(self):
        """when the service last wrote its ready file: running time in s"""
        return int(self.ready().split()[1])

    def wakes(self):
        """how often the service has slept"""
        return int(re.search(r"\nvoluntary_ctxt_switches:\s*(\d+)", self.read(
            "/proc/%d/status" % self.proc.pid).decode()).group(1))

    def test_ready_is_renewed(self):
        """while nobody calls, and no more often than needed"""
        self.anna()
        self.serve()
        first, log, before = self.beat(), self.logged(), self.wakes()
        ready, end = os.path.join(self.run_dir, "ready"), time.monotonic() + 11
        while self.beat() <= first + 7 and time.monotonic() < end:
            for _ in range(1000):               # never half of it
                with open(ready, "rb") as f:
                    text = f.read()
                self.assertRegex(text, rb"\A[0-9]+ [0-9]+ 2\n\Z")
        self.assertGreater(self.beat(), first + 7)
        self.assertLessEqual(self.wakes() - before, 4)
        self.assertEqual(self.logged(), log)
        self.assertTrue(self.door())
        self.assertEqual(os.listdir(self.run_dir).count("ready"), 1)
        self.assertEqual([f for f in os.listdir(self.run_dir) if f.startswith("ready.")], [])

    def test_menu_off_sleeps(self):
        self.write(self.conf, "")
        self.anna()
        self.serve()
        time.sleep(0.2)
        before = self.wakes()
        time.sleep(5)
        self.assertEqual(self.wakes(), before)

    def test_held_still(self):
        """the kernel goes on taking calls for a service that does nothing"""
        self.anna()
        self.serve()
        self.hold()
        self.assertTrue(self.door())
        until(lambda: not self.door(), "the door shut", 13)
        self.assertFalse(json.loads(self.cmd("admin", "get").stdout)["ready"])
        self.proc.send_signal(signal.SIGCONT)
        until(self.door, "the door open again with the next beat", 5)

    def test_busy_is_not_stuck(self):
        """with everything a call can bring: wrong PINs, a mail, a restart, and
        a history that somebody else keeps locked for as long as 4 s"""
        pin = self.anna()
        self.ben()
        self.serve()
        said, over = [], threading.Event()

        def ask():
            while not over.is_set():
                said.append((self.door(), time.clock_gettime(time.CLOCK_BOOTTIME) - self.beat()))
        with concurrent.futures.ThreadPoolExecutor(1) as pool:
            asking = pool.submit(ask)
            try:
                c = self.call(self.BEN)
                c.wait_for("greet")
                c.keys(self.pin() + "#" + self.pin() + "#" + self.pin() + "#")
                c.wait_end()
                self.ask_restart(pin).hang_up()
                until(self.restarts, "the restart")
                c = self.call()                  # one place less: written at once
                c.wait_for("greet")
                time.sleep(3.5)                  # the next beat is nearly due
                with open(self.history, "rb") as f:
                    fcntl.flock(f, fcntl.LOCK_EX)
                    before = len(said)
                    c.keys(pin + "#")
                    time.sleep(4)
                    late = said[before:]
                c.wait_for("menu_restart")
            finally:
                over.set()
            asking.result()
        self.assertGreater(max(age for _, age in late), 7)      # it did wait
        self.assertEqual([s for s in said if not s[0]], [])
        self.assertGreater(len(said), 100)

    def test_off_stays_off(self):
        """`admin off` removes the file; also if the reload gets lost, nobody
        puts it back"""
        self.anna()
        self.serve()
        self.write(self.path("init"), "#!/bin/sh\n", 0o755)
        self.ok("off")
        for _ in range(25):
            self.assertIsNone(self.ready())
            time.sleep(0.2)

    def test_ready_cannot_be_renewed(self):
        """said once, not every time; and it goes on when it can"""
        self.anna()
        self.serve()
        os.chmod(self.run_dir, 0o500)
        self.addCleanup(os.chmod, self.run_dir, 0o700)
        until(lambda: "can't renew" in self.logged(), self.logged, 6)
        old = self.beat()
        time.sleep(5)
        self.assertEqual(self.beat(), old)
        self.assertEqual(self.logged().count("can't renew"), 1)
        os.chmod(self.run_dir, 0o700)
        until(lambda: self.beat() > old, "a beat", 6)

    def test_ready_cannot_be_written(self):
        """then the log doesn't say that the menu is open"""
        self.anna()
        shutil.rmtree(self.run_dir)
        self.write(self.run_dir, "a file in its place")
        self.serve(wait=False)
        until(lambda: "can't write" in self.logged(), self.logged)
        self.proc.send_signal(signal.SIGHUP)
        until(lambda: self.logged().count("can't write") == 2, self.logged)
        self.assertEqual(self.stop(), 0)
        self.assertNotIn("the menu is open", self.logged())
        # nor that it is closed, if the file can't be removed
        os.unlink(self.run_dir)
        os.makedirs(os.path.join(self.run_dir, "ready"))
        self.write(self.conf, "")
        self.serve(wait=False)
        until(lambda: "can't remove" in self.logged(), self.logged)
        self.assertEqual(self.stop(), 0)
        self.assertNotIn("the menu is closed", self.logged())

    def test_hup_during_the_start(self):
        """`admin off` stores the setting, removes the ready file and sends the
        reload while the service is still reading the old setting"""
        self.anna()
        os.unlink(self.conf)
        os.mkfifo(self.conf)
        self.serve(wait=False)
        pipe = []

        def reads():
            try:
                pipe.append(os.open(self.conf, os.O_WRONLY | os.O_NONBLOCK))
            except OSError:         # nobody reads yet
                pass
            return pipe
        until(reads, "the first look at the settings")
        self.proc.send_signal(signal.SIGHUP)
        self.write(self.path("conf.new"), "config trunk 'main'\n\toption house_menu '0'\n")
        os.rename(self.path("conf.new"), self.conf)
        os.write(pipe[0], b"config trunk 'main'\n\toption house_menu '1'\n")
        os.close(pipe[0])
        until(lambda: "started" in self.logged(), self.logged)
        until(lambda: self.logged().count("menu") >= 2, self.logged)
        until(lambda: self.ready() is None, "no ready file")
        time.sleep(0.2)
        self.assertIsNone(self.proc.poll())
        self.assertIsNone(self.ready())

    def test_port_taken(self):
        self.anna()
        self.serve()
        before = self.ready().split()[0]
        r = subprocess.run([HOUSECALL], env=dict(self.env, HOUSECALL_PORT=str(self.port), HOUSECALL_STDERR="1"),
                           capture_output=True, timeout=5)
        self.assertEqual((r.returncode, r.stdout), (1, b""))
        self.assertRegex(r.stderr.decode(), r"\Ahousecall: can't listen on 127\.0\.0\.1:%d: [^\n]*\n\Z" % self.port)
        self.assertEqual(self.ready().split()[0], before)
        self.assertTrue(self.door())

    def test_only_this_machine(self):
        self.anna()
        self.serve()
        with open("/proc/net/tcp") as f:
            at = [l.split()[1] for l in f if l.split()[1].endswith(":%04X" % self.port) and l.split()[3] == "0A"]
        self.assertEqual(at, ["0100007F:%04X" % self.port])

    def test_stop(self):
        self.anna()
        for sig in (signal.SIGTERM, signal.SIGINT):
            self.serve()
            c = self.call()
            c.wait_for("greet")
            self.assertEqual(self.stop(sig), 0)
            self.assertIsNone(self.ready())
            until(lambda: c.closed, "the end of the call")

    def test_run_folder(self):
        old = os.umask(0o077)
        self.addCleanup(os.umask, old)
        self.anna()
        shutil.rmtree(self.run_dir)
        self.serve()
        self.assertEqual(os.stat(self.run_dir).st_mode & 0o7777, 0o755)
        self.assertEqual(os.stat(os.path.join(self.run_dir, "ready")).st_mode & 0o7777, 0o644)

    def test_no_pin_anywhere(self):
        """not in a file, a log line, an argument or, once the call is over, in
        the memory of the service"""
        pin = self.anna()
        self.serve()
        cmdlines = []

        def memory(what):
            for name in self.pins:
                self.assertFalse(self.in_memory(name[:7]), what)
            cmdlines.append(self.read("/proc/%d/cmdline" % self.proc.pid))
        c = self.call()
        c.wait_for("greet")
        c.keys(pin[:7])
        time.sleep(0.1)
        self.assertTrue(self.in_memory(pin[:7]))        # so the search works
        c.keys(pin[7:] + "#")
        c.wait_for("menu_restart")
        memory("after a right PIN, in the call")
        c.keys("1")
        c.wait_for("warn")
        c.keys(self.pin() + "#")
        c.wait_for("confirm_wrong")
        memory("after a wrong PIN, in the call")
        c.keys("1")
        c.wait_for("warn")
        c.keys(pin[:7])
        time.sleep(0.1)
        self.assertTrue(self.in_memory(pin[:7]))
        c.hang_up()
        until(lambda: "call over" in self.logged(), "the end")
        memory("typed in part, then hung up")
        self.ask_restart(pin).hang_up()
        until(self.restarts, "the restart")
        self.lock_anna()
        until(self.mails, "the mail")
        memory("after everything")
        for text in cmdlines + [l.encode() for l in self.noted()]:
            for p in self.pins:
                self.assertNotIn(p.encode(), text)

    def in_memory(self, text):
        found = False
        with open("/proc/%d/maps" % self.proc.pid) as maps, \
                open("/proc/%d/mem" % self.proc.pid, "rb", 0) as mem:
            for line in maps:
                start, end = (int(x, 16) for x in line.split()[0].split("-"))
                # the sanitizer's own maps are huge, and hold no text
                if line.split()[1].startswith("rw") and end - start < 1 << 28:
                    try:
                        mem.seek(start)
                        found = found or text.encode() in mem.read(end - start)
                    except (OSError, OverflowError):
                        pass
        return found


class Files(Base):
    """the init script and the clock hook, with every path in a scratch folder"""
    def script(self, name):
        text = self.read(os.path.join(HERE, "..", "files", name)).decode()
        for path in ("/etc/mobiletrunk.applied", "/var/run/housecall", "/var/state/dnsmasqsec"):
            text = text.replace(path, self.path("root" + path))
        body = "\n".join(l for l in text.splitlines()[1:] if not l.startswith("#"))
        self.assertNotRegex(body.replace(self.dir, ""), r"(?<!root)/(etc|var|tmp)/")
        return text

    # `chmod` that changes nothing: a file system that is mounted read-only
    TROUBLE = [("the folder can't be made", ""), ("a file in its place", ""),
               ("the folder can't be written", "chmod() { :; }\n"), ("the mark is a dead link", "")]

    def trouble(self, what):
        """the run folder in a state that the scripts can do nothing about"""
        shutil.rmtree(self.path("root"), ignore_errors=True)
        for d in "etc", "var/run", "var/state":
            os.makedirs(self.path("root", d))
        self.write(self.path("root/etc/mobiletrunk.applied"), "")
        self.write(self.path("root/var/state/dnsmasqsec"), "")
        run = self.path("root/var/run/housecall")
        if what == "a file in its place":
            self.write(run, "")
        elif what != "the folder can't be made":
            os.mkdir(run)
        if what == "the mark is a dead link":
            os.symlink(self.path("nowhere", "x"), run + "/clock-set")
        shut = {"the folder can't be made": self.path("root/var/run"), "the folder can't be written": run}.get(what)
        if shut:
            os.chmod(shut, 0o555)
            self.addCleanup(lambda: os.path.exists(shut) and os.chmod(shut, 0o755))
        return shut

    def test_nothing_stops_the_start(self):
        """a run folder that can't be used: the service starts all the same, and
        the clock hook ends well and says nothing"""
        started = ["procd_open_instance ", "procd_set_param command /usr/sbin/housecall",
                   "procd_set_param respawn", "procd_close_instance "]
        for what, stub in self.TROUBLE:
            with self.subTest(what):
                shut = self.trouble(what)
                self.assertEqual(self.init(stub + "start_service", complains=True), started)
                self.write(self.path("hook"), stub + self.script("housecall.ntp"))
                self.ntp("stratum")
                if shut:
                    os.chmod(shut, 0o755)

    def init(self, *commands, complains=False):
        stubs = "".join('%s() { echo "%s $*"; }\n' % (n, n) for n in
                        ("procd_open_instance", "procd_set_param", "procd_close_instance",
                         "procd_send_signal", "logger"))
        r = subprocess.run(["busybox", "sh", "-c", "umask 077\n" + stubs + self.script("housecall.init") + "\n"
                            + "\n".join(commands)], capture_output=True, timeout=10)
        self.assertEqual(r.returncode, 0, r.stderr)
        if not complains:
            self.assertEqual(r.stderr, b"")
        return r.stdout.decode().splitlines()

    def mode(self, path):
        return os.stat(self.path("root" + path)).st_mode & 0o7777

    def test_init(self):
        os.makedirs(self.path("root/etc"))
        os.makedirs(self.path("root/var/run"))
        os.makedirs(self.path("root/var/state"))
        out = self.init("start_service")
        self.assertEqual(len(out), 1)
        self.assertRegex(out[0], r"\Alogger .*trunk-setup apply")
        self.assertFalse(os.path.exists(self.path("root/var/run/housecall")))
        self.write(self.path("root/etc/mobiletrunk.applied"), "")
        started = ["procd_open_instance ", "procd_set_param command /usr/sbin/housecall",
                   "procd_set_param respawn", "procd_close_instance "]
        self.assertEqual(self.init("start_service"), started)
        self.assertEqual(self.mode("/var/run/housecall"), 0o755)
        self.assertFalse(os.path.exists(self.path("root/var/run/housecall/clock-set")))
        self.write(self.path("root/var/state/dnsmasqsec"), "")
        self.assertEqual(self.init("start_service"), started)
        self.assertEqual(self.mode("/var/run/housecall/clock-set"), 0o644)
        self.assertEqual(self.init("reload_service"), ["procd_send_signal housecall"])
        self.assertEqual(self.init('echo "$START $USE_PROCD"'), ["98 1"])

    def ntp(self, action):
        # hotplug-call reads the file into a shell of its own
        r = subprocess.run(["busybox", "sh", "-c", "umask 077; ( . \"$0\" ); echo \"rc=$?\"", self.path("hook")],
                           env=dict(os.environ, ACTION=action), capture_output=True, timeout=10)
        self.assertEqual((r.stdout, r.stderr), (b"rc=0\n", b""))

    def test_clock_hook(self):
        self.write(self.path("hook"), self.script("housecall.ntp"))
        self.write(self.path("root"), "")
        self.ntp("stratum")         # the folder can't be made: no word about it
        os.unlink(self.path("root"))
        os.makedirs(self.path("root/var/run"))
        for action in ("step", "periodic", "unsync", ""):
            self.ntp(action)
            self.assertEqual(os.listdir(self.path("root/var/run")), [])
        for _ in range(2):
            self.ntp("stratum")
            self.assertEqual(self.mode("/var/run/housecall"), 0o755)
            self.assertEqual(self.mode("/var/run/housecall/clock-set"), 0o644)


if __name__ == "__main__":
    unittest.main()
