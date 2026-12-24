#!/usr/bin/env python3
"""trunkd integration test: `websockets` plays Asterisk, an asyncio TCP server
plays mobiled.

Needs the venv (trunk/.venv, websockets 17.4); the Makefile runs it with that
python. Every path comes from this file's location, never the cwd. Each case
runs a fresh trunkd (sanitizer build tests/bin/trunkd, or TRUNKD_BIN) with
every TRUNKD_* variable pointed at a temp file or a test port. Numbers are fake.

trunkd's ids are mt<seq>-… with seq = time(NULL) at start, so the fixtures'
ids are patched to the ones trunkd put in its own requests.
"""
import asyncio
import base64
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import tempfile
import time
import unittest

from websockets.asyncio.client import connect
from websockets.exceptions import ConnectionClosed, InvalidStatus

HERE = os.path.dirname(os.path.abspath(__file__))
TRUNKD = os.environ.get("TRUNKD_BIN", os.path.join(HERE, "bin", "trunkd"))
FIX = os.path.join(HERE, "fixtures", "ari")
TIMEOUT = 5.0
QUIET = 0.5   # "nothing else arrives" window

WSCONF = """[general]

; another client first: its credentials must not count
[otherclient]
type = websocket_client
username = nobody
password = wrong

[mobiletrunk]
type = websocket_client
uri = ws://127.0.0.1:4582/
username = mobiletrunk
password = secret

; and one after it: the section must end at the next header
[laterclient]
username = late
password = wrong
"""


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def fixture(name):
    with open(os.path.join(FIX, name + ".json")) as f:
        return json.load(f)


def query(req):
    return {q["name"]: q["value"] for q in req.get("query_strings", [])}


class Rig:
    """One trunkd with its fake mobiled (edge server) and temp dir."""

    async def start(self, second=None, wsconf=True, direct=None):
        self.dir = tempfile.mkdtemp(prefix="trunkd-test-")
        self.conf = os.path.join(self.dir, "mobiletrunk")
        with open(self.conf, "w") as f:
            f.write("config trunk 'main'\n\toption enabled '1'\n")
            if second is not None:
                f.write("\toption second '%s'\n" % second)
            if direct is not None:
                f.write("\tlist direct_allow '%s'\n" % direct)
        self.wsconf = os.path.join(self.dir, "websocket_client.conf")
        if wsconf:   # else the path is missing
            with open(self.wsconf, "w") as f:
                f.write(WSCONF)
        self.dump = os.path.join(self.dir, "dump.txt")
        self.stderr_path = os.path.join(self.dir, "stderr.txt")
        self.sent = 0                       # ARI text messages sent to trunkd
        self.edge_lines = asyncio.Queue()
        self.edge_conns = asyncio.Queue()
        self.edge_w = None
        self.server = await asyncio.start_server(self._on_edge, "127.0.0.1", 0)
        edge_port = self.server.sockets[0].getsockname()[1]
        self.port = free_port()
        self.clients = []
        self.raws = []
        env = dict(os.environ)
        env.update({
            "TRUNKD_PORT": str(self.port),
            "TRUNKD_EDGE": "127.0.0.1:%d" % edge_port,
            "TRUNKD_CONF": self.conf,
            "TRUNKD_WSCONF": self.wsconf,
            "TRUNKD_DUMP": self.dump,
            "TRUNKD_STDERR": "1",
        })
        self.err = open(self.stderr_path, "w")
        self.proc = subprocess.Popen([TRUNKD], env=env, stdin=subprocess.DEVNULL,
                                     stdout=self.err, stderr=self.err,
                                     start_new_session=True)

    # ---- fake mobiled ----
    async def _on_edge(self, reader, writer):
        self.edge_w = writer
        await self.edge_conns.put(time.monotonic())
        while True:
            line = await reader.readline()
            if not line:
                break
            await self.edge_lines.put(line.decode().strip())

    async def edge_up(self):
        """Wait for trunkd's edge connection and greet it like mobiled does."""
        # trunkd tries again 5 s after a loss (RETRY_MS), so TIMEOUT alone is a race
        await asyncio.wait_for(self.edge_conns.get(), TIMEOUT + 5)
        self.edge("HELLO 1", "STATE idle", "WAN fibre")

    def edge(self, *lines):
        self.edge_w.write(b"".join(l.encode() + b"\n" for l in lines))

    async def edge_line(self, timeout=TIMEOUT):
        try:
            return await asyncio.wait_for(self.edge_lines.get(), timeout)
        except asyncio.TimeoutError:
            raise AssertionError("no edge line within %.1fs" % timeout) from None

    async def no_edge_line(self, wait=QUIET):
        try:
            line = await asyncio.wait_for(self.edge_lines.get(), wait)
        except asyncio.TimeoutError:
            return
        raise AssertionError("unexpected edge line %r" % line)

    # ---- fake Asterisk ----
    async def ari(self, password="secret", auth=None):
        """Connect like Asterisk's outbound websocket (retrying until trunkd
        listens). auth: the raw base64 credentials, instead of the password."""
        if auth is None:
            auth = base64.b64encode(("mobiletrunk:" + password).encode()).decode()
        end = time.monotonic() + TIMEOUT
        while True:
            try:
                ws = await connect("ws://127.0.0.1:%d/" % self.port, subprotocols=["ari"],
                                   additional_headers={"Authorization": "Basic " + auth},
                                   ping_interval=None, open_timeout=TIMEOUT)
                break
            except OSError:
                if time.monotonic() > end:
                    raise
                await asyncio.sleep(0.05)
        self.clients.append(ws)
        ws.inbox = asyncio.Queue()
        ws.reader = asyncio.ensure_future(self._ws_reader(ws))
        return ws

    async def _ws_reader(self, ws):
        try:
            async for msg in ws:
                await ws.inbox.put(json.loads(msg))
        except ConnectionClosed:
            pass
        await ws.inbox.put(None)   # closed

    async def send(self, ws, obj):
        await ws.send(json.dumps(obj))
        self.sent += 1

    async def register(self, ws):
        n = self.stderr().count("ARI app registered")
        await self.send(ws, fixture("application_registered"))
        await self.wait_log("ARI app registered", n + 1)

    async def request(self, ws, method, uri, timeout=TIMEOUT):
        """Next RESTRequest; checks method and uri (a regex)."""
        try:
            req = await asyncio.wait_for(ws.inbox.get(), timeout)
        except asyncio.TimeoutError:
            raise AssertionError("no %s %s within %.1fs" % (method, uri, timeout)) from None
        assert req is not None, "websocket closed while waiting for %s %s" % (method, uri)
        assert req["type"] == "RESTRequest", req
        assert re.fullmatch(r"r\d+", req["request_id"]), req
        assert (req["method"], bool(re.fullmatch(uri, req["uri"]))) == (method, True), \
            "want %s %s, got %s %s" % (method, uri, req["method"], req["uri"])
        return req

    async def no_request(self, ws, wait=QUIET):
        try:
            req = await asyncio.wait_for(ws.inbox.get(), wait)
        except asyncio.TimeoutError:
            return
        raise AssertionError("unexpected message %r" % req)

    async def reply(self, ws, req, status=200):
        r = fixture("rest_response_200")
        r.update(request_id=req["request_id"], status_code=status, uri=req["uri"],
                 reason_phrase="OK" if status < 300 else "Not Found")
        await self.send(ws, r)

    # ---- trunkd ----
    def stderr(self):
        with open(self.stderr_path) as f:
            return f.read()

    async def wait_log(self, text, count=1, timeout=TIMEOUT):
        end = time.monotonic() + timeout
        while self.stderr().count(text) < count:
            if time.monotonic() > end:
                raise AssertionError("%r not logged %d times; stderr:\n%s" % (text, count, self.stderr()))
            await asyncio.sleep(0.02)

    async def raw(self, data=b""):
        """A plain TCP client (sends data, if any, and stays open)."""
        reader, writer = await asyncio.open_connection("127.0.0.1", self.port)
        if data:
            writer.write(data)
        self.raws.append(writer)
        return reader, writer

    async def incoming_to_active(self, ws):
        """RING, originate, StasisStart, ANSWER 100, ACTIVE: returns
        (chan, seq, externalMedia request), that request left unanswered."""
        self.edge("RING 0700000001")
        req = await self.request(ws, "POST", "channels")
        chan = query(req)["channelId"]
        seq = re.fullmatch(r"mt(\d+)-in", chan).group(1)
        await self.reply(ws, req)
        ev = fixture("stasis_start_in")
        ev["channel"]["id"] = chan
        await self.send(ws, ev)
        assert await self.edge_line() == "ANSWER 100"
        self.edge("ACTIVE")
        em = await self.request(ws, "POST", "channels/externalMedia")
        return chan, seq, em

    async def ready(self):
        """Edge up, Asterisk connected and registered: the idle state."""
        await self.edge_up()
        ws = await self.ari()
        await self.register(ws)
        return ws

    async def close(self):
        """SIGTERM, then clean up. Returns (exit status, stderr)."""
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
        for ws in self.clients:
            ws.reader.cancel()
            await ws.close()
        for w in self.raws:
            w.close()
        if self.edge_w:
            self.edge_w.close()
        self.server.close()
        self.err.close()
        err = self.stderr()
        shutil.rmtree(self.dir, ignore_errors=True)
        return rc, err


class Base(unittest.IsolatedAsyncioTestCase):
    second = None   # the UCI "second" option, None = unset
    wsconf = True   # False: TRUNKD_WSCONF names a missing file
    direct = None   # a direct_allow caller, None = no list

    async def asyncSetUp(self):
        self.r = Rig()
        await self.r.start(second=self.second, wsconf=self.wsconf, direct=self.direct)

    async def asyncTearDown(self):
        rc, err = await self.r.close()
        for bad in ("AddressSanitizer", "LeakSanitizer", "runtime error"):
            self.assertNotIn(bad, err, err)
        self.assertEqual(rc, 0, "trunkd exit status on SIGTERM; stderr:\n" + err)
        for l in err.splitlines():   # R15
            self.assertIsNone(re.search(r"\d{7}", l), "unmasked number in log: " + l)


class TrunkdWs(Base):

    async def test_bad_auth_401(self):
        r = self.r
        with self.assertRaises(InvalidStatus) as cm:
            await r.ari(password="nope")
        self.assertEqual(cm.exception.response.status_code, 401)

    async def test_bad_request_400(self):
        r = self.r
        end = time.monotonic() + TIMEOUT
        while True:
            try:
                reader, writer = await asyncio.open_connection("127.0.0.1", r.port)
                break
            except OSError:
                if time.monotonic() > end:
                    raise
                await asyncio.sleep(0.05)
        writer.write(b"GET / HTTP/1.1\r\nHost: x\r\n\r\n")   # no upgrade
        head = await asyncio.wait_for(reader.read(), TIMEOUT)   # until trunkd closes
        writer.close()
        self.assertTrue(head.startswith(b"HTTP/1.1 400 "), head)

    async def test_unregistered_closed(self):
        r = self.r
        ws = await r.ari()
        t0 = time.monotonic()
        self.assertIsNone(await asyncio.wait_for(ws.inbox.get(), 6.5))   # closed
        took = time.monotonic() - t0
        self.assertGreater(took, 4.0)
        self.assertLess(took, 6.0)

    async def test_incoming_flow(self):
        r = self.r
        await r.edge_up()
        ws = await r.ari()
        await r.register(ws)
        pong = await ws.ping()
        await asyncio.wait_for(pong, TIMEOUT)

        r.edge("RING 0700000001")
        req = await r.request(ws, "POST", "channels")
        q = query(req)
        self.assertEqual(q["endpoint"], "Local/s@mobile-ring/n")
        chan = q["channelId"]
        m = re.fullmatch(r"mt(\d+)-in", chan)
        self.assertIsNotNone(m, chan)
        seq = m.group(1)
        await r.reply(ws, req)
        ev = fixture("stasis_start_in")
        ev["channel"]["id"] = chan
        await r.send(ws, ev)

        self.assertEqual(await r.edge_line(), "ANSWER 100")
        r.edge("ACTIVE")
        em = await r.request(ws, "POST", "channels/externalMedia")
        self.assertEqual(query(em)["channelId"], "mt%s-em" % seq)
        await r.no_request(ws)   # one request at a time
        await r.reply(ws, em)
        br = await r.request(ws, "POST", "bridges")
        self.assertEqual(query(br)["bridgeId"], "mt%s-br" % seq)
        await r.reply(ws, br)
        add = await r.request(ws, "POST", "bridges/mt%s-br/addChannel" % seq)
        self.assertEqual(query(add)["channel"], "%s,mt%s-em" % (chan, seq))
        await r.reply(ws, add)

        # The far end hangs up. A DELETE answered 404 is not a failure.
        r.edge("END 16")
        d = await r.request(ws, "DELETE", "channels/" + chan)
        await r.reply(ws, d, 404)
        d = await r.request(ws, "DELETE", "channels/mt%s-em" % seq)
        await r.reply(ws, d)
        d = await r.request(ws, "DELETE", "bridges/mt%s-br" % seq)
        await r.reply(ws, d)
        await r.no_request(ws)
        await r.no_edge_line(0.1)
        self.assertNotIn("failed", r.stderr())

        # TRUNKD_DUMP: every message, one per line, numbers masked.
        with open(r.dump) as f:
            dump = f.read().splitlines()
        self.assertEqual(len(dump), r.sent, dump)
        self.assertIn('"StasisStart"', dump[2])
        self.assertIn("*******002", dump[2])
        for l in dump:
            self.assertIsNone(re.search(r"\d{7}", l), l)

    async def test_keys_stay_out_of_the_log(self):
        r = self.r
        ws = await r.ready()
        chan, seq, em = await r.incoming_to_active(ws)
        await r.reply(ws, em)
        for uri in ("bridges", "bridges/mt%s-br/addChannel" % seq):
            await r.reply(ws, await r.request(ws, "POST", uri))
        r.edge("INDTMF 8")
        req = await r.request(ws, "POST", "channels/%s/dtmf" % chan)
        self.assertEqual(query(req)["dtmf"], "8")          # Asterisk gets the real key
        await r.reply(ws, req)
        await r.send(ws, {"type": "ChannelDtmfReceived", "digit": "5", "duration_ms": 90,
                          "channel": {"id": chan}})
        self.assertEqual(await r.edge_line(), "DTMF 5")    # and so does mobiled
        await r.wait_log("edge > DTMF ?")
        with open(r.dump) as f:
            text = r.stderr() + f.read()
        self.assertIn("edge < INDTMF ?", text)
        self.assertIn('"ChannelDtmfReceived"', text)
        self.assertIsNone(re.search(r'DTMF [0-9*#]|dtmf=[0-9*#]|"digit": ?"[0-9*#]', text), text)

    async def test_stale_failure_ignored(self):
        """A failed ANSWER of an ended call: its DIAL is dropped (drop set),
        the HANGUP queued behind it still goes, and the next call, which now
        holds the line, is not touched (the failure carries its own seq)."""
        r = self.r
        ws = await r.ready()
        ev = fixture("stasis_start_dial_pjsip")
        ev["channel"]["id"] = "1765000000.11"
        ev["args"] = ["dial", "0700000003"]
        await r.send(ws, ev)
        ans1 = await r.request(ws, "POST", r"channels/1765000000\.11/answer")
        end = fixture("stasis_end")
        end["channel"]["id"] = "1765000000.11"
        await r.send(ws, end)
        ev["channel"]["id"] = "1765000000.12"
        ev["args"] = ["dial", "0700000004"]
        await r.send(ws, ev)
        await r.reply(ws, ans1, 404)

        self.assertEqual(await r.edge_line(), "HANGUP")
        ans2 = await r.request(ws, "POST", r"channels/1765000000\.12/answer")
        await r.no_edge_line()
        await r.reply(ws, ans2)
        play = await r.request(ws, "POST", r"channels/1765000000\.12/play")
        self.assertEqual(query(play)["media"], "tone:ring")
        await r.reply(ws, play)
        self.assertEqual(await r.edge_line(), "DIAL 0700000004 202")
        await r.no_edge_line()
        await r.no_request(ws)

    async def test_ws_lost_mid_call(self):
        """Asterisk goes away while an originate is in flight: the call ends
        at once (HANGUP to mobiled), and a new registration changes nothing."""
        r = self.r
        ws = await r.ready()
        r.edge("RING 0700000001")
        await r.request(ws, "POST", "channels")
        await ws.close()
        self.assertEqual(await r.edge_line(), "HANGUP")
        await r.wait_log("ARI connection renewed: call ended")
        ws2 = await r.ari()
        await r.register(ws2)
        await r.no_request(ws2)
        await r.no_edge_line()

    async def test_new_registration_replaces(self):
        """A second connection: the first stays in charge until the second
        registers; then the first is closed, its queued requests are dropped
        (never sent on the new one) and the call ends afresh."""
        r = self.r
        ws = await r.ready()
        r.edge("RING 0700000001")
        req = await r.request(ws, "POST", "channels")
        chan = query(req)["channelId"]
        seq = re.fullmatch(r"mt(\d+)-in", chan).group(1)
        await r.reply(ws, req)
        ev = fixture("stasis_start_in")
        ev["channel"]["id"] = chan
        await r.send(ws, ev)
        self.assertEqual(await r.edge_line(), "ANSWER 100")
        r.edge("ACTIVE")
        em = await r.request(ws, "POST", "channels/externalMedia")
        ws2 = await r.ari()                  # connected, not registered
        await r.reply(ws, em)                # the first one still serves
        await r.request(ws, "POST", "bridges")
        await r.register(ws2)
        self.assertIsNone(await asyncio.wait_for(ws.inbox.get(), TIMEOUT))   # closed
        self.assertEqual(await r.edge_line(), "HANGUP")
        for uri in ("channels/" + chan, "channels/mt%s-em" % seq, "bridges/mt%s-br" % seq):
            d = await r.request(ws2, "DELETE", uri)
            await r.reply(ws2, d)
        await r.no_request(ws2)

    async def test_rest_timeout(self):
        """A request unanswered for 10 s fails; its late reply is matched to
        nothing (it must not complete the request now in flight)."""
        r = self.r
        ws = await r.ready()
        r.edge("RING 0700000001")
        orig = await r.request(ws, "POST", "channels")
        chan = query(orig)["channelId"]
        seq = int(re.fullmatch(r"mt(\d+)-in", chan).group(1))
        t0 = time.monotonic()
        self.assertEqual(await r.edge_line(12), "HANGUP failed")
        took = time.monotonic() - t0
        self.assertGreater(took, 9.0)
        self.assertLess(took, 12.0)
        d = await r.request(ws, "DELETE", "channels/" + chan)
        r.edge("RING 0700000002")   # its originate waits behind the DELETE
        await r.reply(ws, orig)      # far too late
        await r.no_request(ws)
        await r.reply(ws, d)
        orig2 = await r.request(ws, "POST", "channels")
        self.assertEqual(query(orig2)["channelId"], "mt%d-in" % (seq + 1))

    async def test_ws_drop_keeps_queued_hangup(self):
        """P28c-b: Asterisk stops (StasisEnd, then the ws closes) while a
        bridge-up request is unanswered. The call's HANGUP was queued behind
        it; it must still reach mobiled, as nothing else would end the SIM
        call (the machine is idle again, the edge is up)."""
        r = self.r
        ws = await r.ready()
        chan, seq, em = await r.incoming_to_active(ws)
        end = fixture("stasis_end")
        end["channel"]["id"] = chan
        await r.send(ws, end)
        await ws.close()
        self.assertEqual(await r.edge_line(), "HANGUP")
        await r.no_edge_line()
        ws2 = await r.ari()
        await r.register(ws2)
        await r.no_request(ws2)

    async def test_ws_drop_drops_queued_dial(self):
        """P28c-b: a DIAL queued behind an unanswered request never reaches
        mobiled once the ws drops; the call ends with a spare HANGUP."""
        r = self.r
        ws = await r.ready()
        ev = fixture("stasis_start_dial_pjsip")
        ev["channel"]["id"] = "1765000000.31"
        ev["args"] = ["dial", "0700000006"]
        await r.send(ws, ev)
        await r.request(ws, "POST", r"channels/1765000000\.31/answer")
        await ws.close()
        self.assertEqual(await r.edge_line(), "HANGUP")
        await r.no_edge_line()

    async def test_ws_drop_drops_queued_answer(self):
        """P28c-b: an ANSWER queued behind an unanswered originate never
        reaches mobiled once the ws drops."""
        r = self.r
        ws = await r.ready()
        r.edge("RING 0700000001")
        req = await r.request(ws, "POST", "channels")
        ev = fixture("stasis_start_in")
        ev["channel"]["id"] = query(req)["channelId"]
        await r.send(ws, ev)   # before the originate's reply: ANSWER waits behind it
        await ws.close()
        self.assertEqual(await r.edge_line(), "HANGUP")
        await r.no_edge_line()

    async def test_upgraded_survives_connect_burst(self):
        """P37: an upgraded connection waiting to register is not evicted by
        a burst of more than 4 unauthenticated connects."""
        r = self.r
        await r.edge_up()
        ws = await r.ari()   # upgraded, not registered yet
        for _ in range(6):
            await r.raw()
        await r.wait_log("ARI: new connection", 7)
        await r.wait_log("the oldest goes", 2)
        await r.register(ws)
        r.edge("RING 0700000001")
        await r.request(ws, "POST", "channels")

    async def test_stuck_preauth_no_lockout(self):
        """P37: connections stuck before the upgrade (every slot taken) do
        not lock Asterisk out, and each is closed after its own 5 s."""
        r = self.r
        await r.edge_up()
        stuck = [await r.raw(b"GET / HTTP/1.1\r\n") for _ in range(4)]
        await r.wait_log("ARI: new connection", 4)
        t0 = time.monotonic()
        ws = await r.ari()
        await r.register(ws)
        self.assertLess(time.monotonic() - t0, 1.0)
        r.edge("RING 0700000001")
        await r.request(ws, "POST", "channels")
        for reader, _ in stuck:   # one evicted at once, the rest by their deadline
            self.assertEqual(await asyncio.wait_for(reader.read(), 6.5), b"")
        self.assertIn("no request head within 5 s", r.stderr())

    async def test_queue_overflow_keeps_hangup(self):
        """I4/P45: the output queue fills behind a stuck request, and the
        list that no longer fits holds a call's HANGUP. The list goes in
        whole (queued requests and edge lines but HANGUP are dropped
        instead), so mobiled still hangs up the SIM call."""
        r = self.r
        ws = await r.ready()
        r.edge("RING 0700000001")
        orig = await r.request(ws, "POST", "channels")   # stuck: no reply yet
        chan = query(orig)["channelId"]
        # queued: the safety TO_TIMER, then a log line and a DELETE per
        # foreign StasisStart: 1 + 2 * 63 = 127 of QMAX 128
        ev = fixture("stasis_start_in")
        ev["args"] = ["bogus"]
        for i in range(63):
            ev["channel"]["id"] = "foreign-%d" % i
            await r.send(ws, ev)
        gone = fixture("channel_destroyed")
        gone["channel"]["id"] = chan
        await r.send(ws, gone)   # the house side is gone: [cancel, HANGUP]
        await r.wait_log("output queue full")
        await r.reply(ws, orig)
        self.assertEqual(await r.edge_line(), "HANGUP")
        await r.no_request(ws)   # the queued DELETEs went (leaked channels, not credit)
        self.assertEqual(r.stderr().count("output queue full"), 1)

    async def test_stop_ends_held_call(self):
        """I3/P44: SIGTERM while a call rings the house (trunk-setup apply,
        a package upgrade): trunkd ends it first, HANGUP to mobiled and the
        house channel deleted, so no phone is left ringing to nothing."""
        r = self.r
        ws = await r.ready()
        r.edge("RING 0700000001")
        req = await r.request(ws, "POST", "channels")
        chan = query(req)["channelId"]
        await r.reply(ws, req)
        t0 = time.monotonic()
        r.proc.send_signal(signal.SIGTERM)
        self.assertEqual(await r.edge_line(), "HANGUP")
        d = await r.request(ws, "DELETE", "channels/" + chan)
        await r.reply(ws, d)
        rc = await asyncio.get_running_loop().run_in_executor(None, r.proc.wait, TIMEOUT)
        self.assertEqual(rc, 0)
        self.assertLess(time.monotonic() - t0, 1.5)

    async def test_stop_is_bounded(self):
        """I3/P44: the stop waits for an unanswered DELETE 2 s at most."""
        r = self.r
        ws = await r.ready()
        r.edge("RING 0700000001")
        req = await r.request(ws, "POST", "channels")
        await r.reply(ws, req)
        t0 = time.monotonic()
        r.proc.send_signal(signal.SIGTERM)
        self.assertEqual(await r.edge_line(), "HANGUP")
        await r.request(ws, "DELETE", "channels/" + query(req)["channelId"])   # never answered
        rc = await asyncio.get_running_loop().run_in_executor(None, r.proc.wait, TIMEOUT)
        took = time.monotonic() - t0
        self.assertEqual(rc, 0)
        self.assertGreater(took, 1.5)
        self.assertLess(took, 3.0)

    async def test_ring_without_asterisk(self):
        """No registered websocket: the originate fails at once, not after 10 s."""
        r = self.r
        await r.edge_up()
        await asyncio.sleep(0.2)
        r.edge("RING 0700000001")
        self.assertEqual(await r.edge_line(1.0), "HANGUP failed")

    async def test_edge_reconnect(self):
        """mobiled drops the edge: trunkd retries 5 s later, not in a loop."""
        r = self.r
        await r.edge_up()
        await asyncio.sleep(0.2)
        r.edge_w.close()
        t0 = time.monotonic()
        t1 = await asyncio.wait_for(r.edge_conns.get(), 7)
        self.assertGreater(t1 - t0, 4.0)

    async def test_edge_lost_drops_queued_lines(self):
        """The edge drops while a dial waits behind its answer request: the
        call ends, and its queued DIAL never reaches the next mobiled."""
        r = self.r
        ws = await r.ready()
        ev = fixture("stasis_start_dial_pjsip")
        ev["channel"]["id"] = "1765000000.21"
        ev["args"] = ["dial", "0700000005"]
        await r.send(ws, ev)
        ans = await r.request(ws, "POST", r"channels/1765000000\.21/answer")
        r.edge_w.close()
        await r.wait_log("edge: 1 queued lines dropped")
        await r.edge_up()   # trunkd is back 5 s later
        await r.reply(ws, ans)
        play = await r.request(ws, "POST", r"channels/1765000000\.21/play")
        await r.reply(ws, play)
        d = await r.request(ws, "DELETE", r"channels/1765000000\.21")
        await r.reply(ws, d)
        await r.no_edge_line()
        # the machine's own line waited its turn behind the requests
        self.assertIn("edge to mobiled lost: call ended", r.stderr())

    async def test_idle_no_wakeups(self):
        r = self.r
        await r.ready()
        await asyncio.sleep(0.5)

        def switches():
            with open("/proc/%d/status" % r.proc.pid) as f:
                for l in f:
                    if l.startswith("voluntary_ctxt_switches:"):
                        return int(l.split()[1])
            raise AssertionError("no voluntary_ctxt_switches")

        before = switches()
        await asyncio.sleep(3)
        after = switches()
        self.assertLessEqual(after - before, 2, "trunkd woke %d times while idle" % (after - before))


class TrunkdDirect(Base):
    direct = "0700000001"

    async def test_early_keys_follow_the_extension(self):
        """880 and the PIN typed in one go: the keys pressed while 880 still
        connects reach Asterisk after it answers, in order, one request at a
        time, and none of them is logged."""
        r = self.r
        ws = await r.ready()

        async def step(method, uri, status=200):
            req = await r.request(ws, method, uri)
            await r.reply(ws, req, status)
            return req

        def stasis(chan, args):
            ev = fixture("stasis_start_in")
            ev["channel"]["id"] = chan
            ev["args"] = args
            return r.send(ws, ev)

        r.edge("RING 0700000001")
        self.assertEqual(await r.edge_line(), "ANSWER direct")
        r.edge("ACTIVE")
        em = await step("POST", "channels/externalMedia")
        em = query(em)["channelId"]
        seq = re.fullmatch(r"mt(\d+)-em", em).group(1)
        chan = "mt%s-in" % seq
        await stasis(em, [])
        for _ in ("dp", "dpb"):
            await step("POST", "channels/%s/play" % em)
        r.edge("INDTMF 8", "INDTMF 8", "INDTMF 0")
        for _ in ("dp", "dpb"):
            await step("DELETE", "playbacks/.*")
        for _ in ("try", "rb"):
            await step("POST", "channels/%s/play" % em)
        orig = await step("POST", "channels")
        self.assertEqual(query(orig)["endpoint"], "Local/880@house-local/n")

        pin = "31415926#"   # 9 keys, the most that are kept
        r.edge("INDTMF #", *("INDTMF " + k for k in pin))
        # two sockets: the keys must be in before the answer is
        await r.wait_log("edge < INDTMF ?", 3 + 1 + len(pin))
        await stasis(chan, ["in"])
        for _ in ("try", "rb"):
            await step("DELETE", "playbacks/.*")
        await step("POST", "bridges")
        await step("POST", "bridges/mt%s-br/addChannel" % seq)
        got = ""
        for i in range(len(pin)):
            req = await r.request(ws, "POST", "channels/%s/dtmf" % chan)
            got += query(req)["dtmf"]
            if i == 0:   # pressed after the answer: behind the kept ones
                r.edge("INDTMF 7")
                await r.wait_log("edge < INDTMF ?", 3 + 1 + len(pin) + 1)
            # a refused key is logged too; the others still go
            await r.reply(ws, req, 404 if i == 1 else 200)
        req = await step("POST", "channels/%s/dtmf" % chan)
        self.assertEqual((got, query(req)["dtmf"]), (pin, "7"))
        await r.no_request(ws)
        await r.wait_log("dtmf failed")

        with open(r.dump) as f:
            dump = f.read()
        for text in (r.stderr(), dump):
            self.assertIsNone(re.search(r'DTMF [0-9*#]|dtmf=[0-9*#]|"digit": ?"[0-9*#]', text), text)
            self.assertNotIn(pin[:-1], text)
        self.assertNotIn("output list full", r.stderr())


class TrunkdSecond(Base):
    """An invalid second phone is logged once per call, though the settings
    are read at both the RING and the StasisStart."""
    second = "bad ext!"

    async def test_second_rejected_once_per_call(self):
        r = self.r
        ws = await r.ready()
        base = r.stderr().count("second phone setting invalid: ignored")
        r.edge("RING 0700000001")
        req = await r.request(ws, "POST", "channels")
        chan = query(req)["channelId"]
        self.assertEqual(json.loads(req["message_body"]), {"variables": {"__SECOND": ""}})
        await r.reply(ws, req)
        ev = fixture("stasis_start_in")
        ev["channel"]["id"] = chan
        await r.send(ws, ev)
        self.assertEqual(await r.edge_line(), "ANSWER 100")
        r.edge("END 16")
        d = await r.request(ws, "DELETE", "channels/" + chan)
        await r.reply(ws, d)
        self.assertEqual(r.stderr().count("second phone setting invalid: ignored"), base + 1)
        r.edge("RING 0700000001")   # the next call logs it again
        await r.request(ws, "POST", "channels")
        await r.wait_log("second phone setting invalid: ignored", base + 2)


class TrunkdNoCredentials(Base):
    """No readable [mobiletrunk] credentials: every client is refused, even
    one sending empty ones (base64 of ":")."""
    wsconf = False

    async def test_missing_credentials_401(self):
        r = self.r
        for auth in ("Og==", base64.b64encode(b"mobiletrunk:secret").decode()):
            with self.assertRaises(InvalidStatus) as cm:
                await r.ari(auth=auth)
            self.assertEqual(cm.exception.response.status_code, 401)


if __name__ == "__main__":
    if not os.access(TRUNKD, os.X_OK):
        raise SystemExit("FAIL: %s not built" % TRUNKD)
    unittest.main(verbosity=2)
