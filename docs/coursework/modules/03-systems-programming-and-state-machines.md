# Module 3: Systems Programming & Deterministic State Machines (Weeks 7–9)

## Learning Outcomes

By the end of Module 3, students will be able to:
1. **Design** single-threaded, zero-polling event loops in C using `poll()`, `signalfd()`, and `CLOCK_MONOTONIC` deadlines (`Create`).
2. **Architect** systems daemons using the **Pure Functional Core / Imperative I/O Shell** separation (`trunkd` / `mobiled`), isolating complex protocol logic from OS side effects (`Create`).
3. **Analyze** asynchronous concurrency hazards in network daemons—including output reordering, stale failure callbacks, and non-blocking write backpressure—and eliminate them using FIFO queues and monotonic sequence fencing (`Analyze`).
4. **Implement** defensive wire-protocol parsers and framers (line-delimited text protocols and RFC 6455 WebSocket frames) immune to partial reads, buffer overflows, and slow-loris attacks (`Apply`).
5. **Construct** automated verification pipelines combining AddressSanitizer (ASan), UndefinedBehaviorSanitizer (UBSan), pure unit tests, and deterministic PTY/WebSocket integration harnesses (`Apply` / `Evaluate`).

---

## 1. Why Single-Threaded Event Loops Beat Multi-Threading for Embedded Control Planes

In a resource-constrained embedded router (<1 MB RSS budget per daemon), spawning a thread per connection or per call introduces mutexes, lock-order deadlocks, condition-variable races, and unpredictable stack overhead (default 8 MB per thread on glibc, or 128 KB on musl).

Instead, both `trunkd` and `mobiled` are **single-threaded, event-driven C daemons** built around a single `poll()` loop:

```mermaid
flowchart TD
    POLL["poll(fds, nfds, next_deadline_ms)<br/>Sleeps with 0% CPU when idle"]
    SIG["signalfd (SIGTERM / SIGINT)<br/>Graceful drain & shutdown"]
    WS["Asterisk ARI WebSocket<br/>(HTTP Upgrade + WS Frames)"]
    EDGE["Edge TCP Socket (mobiled <-> trunkd)<br/>Line-delimited state messages"]
    TMR["Monotonic Timer Deadlines<br/>(CLOCK_MONOTONIC, ms)"]
    CORE["Pure Functional State Machine<br/>(trunk_on_ari / trunk_on_edge / trunk_on_timer)"]
    FIFO["Single Ordered Output FIFO<br/>(TO_REST, TO_EDGE, TO_TIMER, TO_SYSLOG)"]

    POLL --> SIG
    POLL --> WS
    POLL --> EDGE
    POLL --> TMR
    SIG --> CORE
    WS --> CORE
    EDGE --> CORE
    TMR --> CORE
    CORE -->|"struct touts (<= 16 outputs)"| FIFO
    FIFO -->|"1 REST req in-flight at a time"| WS
    FIFO -->|"Non-blocking write"| EDGE
    FIFO -->|"Arm/Cancel deadline"| TMR
```

### Key POSIX Primitives Used
1. **`signalfd()`:** Converts asynchronous UNIX signals (`SIGTERM`, `SIGINT`) into synchronous readable events on a file descriptor. No async-signal-unsafe functions (`syslog`, `malloc`, `snprintf`) are ever called from a signal handler.
2. **`CLOCK_MONOTONIC` Deadlines:** Never use `time()` or `CLOCK_REALTIME` for timers—on an embedded router without a battery-backed RTC, NTP jumps the wall clock forward by decades at boot (from `1970-01-01` to the current year), which would instantly expire or freeze wall-clock timers.
3. **Zero Idle Polling:** When no call is active and no timer is armed, `poll()` is called with timeout `-1`, consuming **0.0% CPU** until a kernel event wakes it.

---

## 2. The "Pure Functional Core / Imperative Shell" Pattern in C

Testing a network daemon that calls `socket()`, `send()`, `clock_gettime()`, and `syslog()` directly inside its business logic is notoriously brittle. The reference architecture (`trunk/trunkd/trunk.h` and `trunk.c`) solves this with a strict architectural boundary:

- **The Pure Core (`trunk.c`):** Contains **zero** syscalls, **zero** sockets, **zero** clock reads, and **zero** `syslog()` calls. Every entry point has the signature:
  ```c
  void trunk_on_ari(struct trunk *t, const struct ari_event *e,
                    const struct mt_conf *c, struct touts *o);
  void trunk_on_edge(struct trunk *t, const struct edge_msg *m,
                     const struct mt_conf *c, struct touts *o);
  void trunk_on_timer(struct trunk *t, int timer, uint64_t seq,
                      struct touts *o);
  void trunk_on_rest_failed(struct trunk *t, enum req_tag tag, uint64_t seq,
                            struct touts *o);
  ```
  Each function inspects the current `struct trunk` state and the incoming event, mutates `struct trunk` deterministically, and appends up to `TRUNK_OUTS_MAX` (16) declarative output commands (`TO_REST`, `TO_EDGE`, `TO_TIMER`, `TO_TIMER_CANCEL`, `TO_SYSLOG`) into `struct touts *o`.
- **The Imperative Shell (`main.c`):** Owns all file descriptors, TCP buffers, timers, and `syslog`. It parses bytes off the wire into structs, invokes `trunk_on_*()`, enqueues the resulting `struct touts` into a single FIFO, and executes them.

### Call Lifecycle State Machine (`trunkd`)

```mermaid
stateDiagram-v2
    [*] --> TS_NONE
    TS_NONE --> TS_IN_DIRECT : RING (allow-listed caller)
    TS_NONE --> TS_IN_RINGING : RING (standard caller)
    TS_NONE --> TS_OUT_DIALLING : StasisStart (allowed outbound)
    TS_NONE --> TS_REFUSING : StasisStart (rule/outage/paused)

    TS_IN_DIRECT --> TS_IN_RINGING : Valid ext digit or timeout
    TS_IN_RINGING --> TS_IN_ANSWERED : House phone answers
    TS_IN_ANSWERED --> TS_IN_BRIDGED : Edge ACTIVE + bridge up

    TS_OUT_DIALLING --> TS_OUT_BRIDGED : Edge ACTIVE + bridge up
    TS_OUT_DIALLING --> TS_ENDING : Edge END / busy

    TS_IN_BRIDGED --> TS_NONE : Hangup / END
    TS_OUT_BRIDGED --> TS_NONE : Hangup / END
    TS_REFUSING --> TS_NONE : Prompt finished / Hangup
    TS_ENDING --> TS_NONE : Busy tone timeout / Hangup
```

---

## 3. Ordering Invariants & Sequence-Number Fencing

Even in a single-threaded daemon, **asynchronous I/O creates logical concurrency**. Consider two real hazards solved in `trunkd`:

### Hazard 1: Command Reordering Across Transports
Suppose a user dials out (`TS_OUT_DIALLING`). The state machine emits:
1. `TO_REST`: `POST /channels/{id}/answer`
2. `TO_EDGE`: `DIAL 0700000101 100`

If the user hangs up 10 ms later while the `POST .../answer` REST call is still in-flight, the state machine emits `TO_EDGE: HANGUP`. If the shell sent `TO_EDGE` immediately while queueing `TO_REST`, `HANGUP` would **overtake** `DIAL`! `mobiled` would ignore the `HANGUP` (idle) and then execute `DIAL`—placing a cellular call with nobody on the line and burning SIM credit.

**Invariant (Unified Output FIFO):** All outputs (`TO_REST`, `TO_EDGE`, `TO_TIMER`, `TO_SYSLOG`) enter **one strict FIFO**. A `TO_EDGE` waits behind every `TO_REST` emitted before it. Furthermore, if a prerequisite `TO_REST` fails (e.g., `RQ_ANSWER` fails), the shell **drops** all remaining outputs from that same batch (so `DIAL` is never sent) before invoking `trunk_on_rest_failed()`.

### Hazard 2: Stale Callbacks from Ended Calls (`seq` Fencing)
Suppose Call #41 ends, and Call #42 starts immediately. One millisecond later, a 10-second REST timeout or a `TT_SAFETY` timer that was armed for Call #41 fires. Without fencing, Call #41's stale failure would tear down Call #42!

**Invariant (Monotonic `seq` Stamping):** `struct trunk` maintains a monotonically increasing `uint64_t seq` incremented every time a call ends. Every `TO_REST` and `TO_TIMER` output is stamped with `v->seq = t->seq`. When a REST request fails or a timer fires, the shell passes that saved `seq` back into `trunk_on_rest_failed(t, tag, seq, o)` or `trunk_on_timer(t, timer, seq, o)`. If `seq != t->seq`, the state machine **immediately ignores it**.

### Hazard 3: Deterministic ID Generation
Instead of waiting for Asterisk to return newly created channel or bridge IDs in JSON responses (which creates complex async callback chains), `trunkd` **picks every ID itself** using `seq` (e.g., `mt42-em` for external media, `mt42-br` for bridge, `mt42-pb` for playback). No REST response body ever needs to be parsed for an ID, and any stale `StasisStart` event whose ID carries an older `seq` is immediately recognized and deleted.

---

## 4. Non-Blocking I/O, Wire Protocols & Backpressure

### 4.1 Line-Delimited Protocols & Partial Reads
TCP is a **byte stream**, not a message stream. A single `recv()` on the edge socket (`mobiled ↔ trunkd`) might return half a line (`"RING 070"`), or three lines concatenated (`"STATE idle\nWAN fibre\nRING 0700000101\n"`).
- **Solution:** A bounded `linebuf` accumulates incoming bytes up to a fixed maximum (e.g., 512 bytes), scanning for `\n`. Lines exceeding the buffer cap are flagged as framing errors and the peer is disconnected—preventing unbounded memory growth.
- **Strict Parsing (`edge_parse`):** Every field is length-bounded (`char a[33]`, `char b[33]`, `char c[16]`), rejects unexpected arguments, and returns `E_UNKNOWN` on any malformed token.

### 4.2 Slow-Loris & Pre-Upgrade Connection Caps
`trunkd` acts as a WebSocket server for Asterisk's outbound ARI connection. A misbehaving local client could open TCP sockets and never finish the HTTP Upgrade handshake.
- **Defenses in `trunkd/main.c`:**
  - `PRE_MAX = 4`: Maximum simultaneous unauthenticated/pre-upgrade sockets.
  - `HEAD_MAX = 4096`: Hard cap on HTTP upgrade header size.
  - `HEAD_MS = 5000` & `REG_MS = 5000`: Deadlines to complete HTTP upgrade and send `ApplicationRegistered`.
  - `SNDTIMEO_S = 2`: Socket write timeout so a stalled peer can never block the event loop indefinitely.
  - **Self-Contained RFC 6455 Implementation:** `ws.c` implements SHA-1 (for `Sec-WebSocket-Accept`), Base64, and frame masking in ~245 lines of dependency-free C, avoiding OpenSSL/libwebsockets bloat on a 16 MB flash router.

---

## 5. Verification: Sanitizers, Unit Tests & PTY Harnesses

In C systems programming, "it works on my machine" is not verification. The reference build (`trunk/Makefile`) enforces a three-tier automated gate before any cross-compilation can run:

```makefile
TESTFLAGS = -std=gnu11 -Wall -Wextra -Werror -O1 -g \
            -fsanitize=address,undefined -fno-sanitize-recover=undefined
```

1. **Tier 1 — Pure Core Unit Tests (`tests/test_*.c`):** Link every module *except* `main.c` with ASan + UBSan. Tests feed hundreds of synthetic event sequences (e.g., `RING` during refusal prompt, REST failure mid-bridge, timer firing with stale `seq`, output-list overflow at 16 entries) and assert exact state transitions and emitted outputs in milliseconds.
2. **Tier 2 — Deterministic PTY Integration Tests (`mobiled_pty_test.py`):** Compiles the real `mobiled` binary under ASan/UBSan and attaches it to a Linux **pseudo-terminal (`pty.openpty()`)** acting as a fake cellular modem! The Python harness injects real AT sequences (`RING`, `+CLIP`, `+CLCC`, `NO CARRIER`, unsolicited `+CREG`), tests ADB failure paths, and verifies `calls.csv` formatting—all without touching a real SIM card or spending carrier credit.
3. **Tier 3 — Fake ARI WebSocket Harness (`trunkd_ws_test.py`):** Runs the sanitizer-instrumented `trunkd` binary against a Python mock Asterisk WebSocket server, exercising HTTP upgrade validation, slow-loris timeouts, `StasisStart` races, and graceful `SIGTERM` queue draining.

> [!TIP]
> **Log Privacy by Construction:** Notice `tlog()` in `trunkd/main.c` passes every log string through `mask_digits()` before calling `syslog()`. Any run of 7+ digits is automatically masked to its last 3 digits, guaranteeing that phone numbers never leak into persistent logs regardless of which call site emitted the message.

---

## 6. Discussion Questions

1. **FIFO Overflow Policy:** In `trunkd/main.c`, the output FIFO has a fixed capacity (`QMAX = 128`). If Asterisk stops answering REST requests and events pile up until the FIFO overflows, `trunkd` treats it as a fatal connection desynchronization and invokes `trunk_on_ws_connected()` to reset the call cleanly. Why is resetting the call safer than silently dropping individual outputs from the middle of the FIFO?
2. **Pure Core Limits:** Which parts of a systems daemon *cannot* easily be moved into a pure functional core, and how do you test the remaining imperative shell thoroughly?
3. **Undefined Behavior in Wire Parsers:** Why does `TESTFLAGS` include `-fno-sanitize-recover=undefined`? Give two examples of C undefined behavior common in binary/network protocol parsers (e.g., signed integer overflow, misaligned pointer casts).
4. **Pseudo-Terminals (`pty`):** Why is testing an AT-command daemon against a Linux `pty` more faithful than testing it against a regular `pipe()` or `socketpair()`? (Hint: `termios` ioctls, `tcflush`, line discipline.)

---

## 7. Further Reading

- **Architecture Pattern:** Gary Bernhardt, *"Functional Core, Imperative Shell"* (Destroy All Software / Boundaries talk).
- **C Event Loops & POSIX:** Michael Kerrisk, *The Linux Programming Interface*, Chapters 63 (Alternative I/O Models — `poll`, `signalfd`) and 64 (Pseudoterminals).
- **RFC 6455:** *The WebSocket Protocol* (Sections 4–5: Opening Handshake & Data Framing).
- **Sanitizers:** Konstantin Serebryany et al., *"AddressSanitizer: A Fast Address Sanity Checker"* (USENIX ATC 2012).
