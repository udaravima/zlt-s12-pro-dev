# Labs, Capstone Mini-Project & Assessments

This guide contains the **4 graded hands-on laboratories**, the **Capstone Mini-Project**, and the **Sample Written Exam & Oral Viva Question Bank** for *CS 442: Applied Embedded Systems, Networking & Real-Time Telephony*.

> [!IMPORTANT]
> **Global Engineering Requirements:** All C code must compile cleanly with `-std=gnu11 -Wall -Wextra -Werror`. All host unit and integration tests must pass with `-fsanitize=address,undefined -fno-sanitize-recover=undefined`. Never include real phone numbers, real credentials, or personal IPs in submissions.

---

## Lab 1: Cross-Compilation ABI Forensic Audit & Binary Portability (10%)

**Aligned Module:** Module 1 (Weeks 1–3)  
**Estimated Time:** 4–6 hours

### Objectives
- Cross-compile a standalone C utility for `armv7l` with static linking.
- Empirically demonstrate the 32-bit vs. 64-bit `time_t` (`_TIME_BITS`) `ioctl` struct-size mismatch.
- Analyze flash/overlay filesystem layouts and design a safe extroot fallback guard.

### Prerequisites & Setup
- Linux x86_64 workstation with `gcc`, `arm-linux-gnueabihf-gcc`, `file`, `readelf`, and `qemu-arm` (optional for local execution).

### Tasks
1. **ABI Struct-Size Probe (`abi_probe.c`):** Write a C program that prints `sizeof(time_t)`, `sizeof(struct timespec)`, `sizeof(off_t)`, and the computed `_IOWR('A', 0x20, struct timespec)` ioctl request number in hexadecimal.
2. **Dual Cross-Build:** Compile `abi_probe.c` twice with `arm-linux-gnueabihf-gcc -static`:
   - Build A (default modern ABI): `-D_TIME_BITS=64 -D_FILE_OFFSET_BITS=64`
   - Build B (legacy Linux 4.4 ABI): `-U_TIME_BITS -U_FILE_OFFSET_BITS`
3. **Binary Inspection:** Use `file` and `readelf -h -l` to verify both binaries are statically linked ARM EABI5 executables with zero dynamic interpreter (`PT_INTERP`). Run both under `qemu-arm` and record the exact `ioctl` number divergence.
4. **Extroot Guard Script (`check_storage.sh`):** Write an idempotent POSIX `sh` script (BusyBox `ash` compatible) that inspects a simulated `/proc/mounts` and `df` output, detects whether `/overlay` is mounted on `ext4` (USB extroot) or `jffs2` (internal flash), and enforces a 1 MiB log cap if running on fallback flash.

### Verification Criteria
- `readelf -l abi_probe_legacy | grep INTERP` produces empty output.
- Running both ARM binaries shows different hex values for the computed `ioctl` request ID.
- `check_storage.sh` passes `shellcheck` and handles both extroot-present and extroot-missing test fixtures.

### Grading Rubric (100 pts)
| Criterion | Points |
|---|---|
| `abi_probe.c` compiles cleanly under both ABIs with zero warnings | 25 |
| Correct `readelf`/`file` forensic analysis & explanation of why Linux 4.4 rejects Build A | 30 |
| `check_storage.sh` POSIX compliance, idempotency, and fallback log-cap logic | 30 |
| Concise engineering report (<= 2 pages) | 15 |

---

## Lab 2: Network Isolation, Toll-Fraud Defense & Local Trust Boundaries (15%)

**Aligned Module:** Module 2 (Weeks 4–6)  
**Estimated Time:** 5–7 hours

### Objectives
- Audit a zone-based firewall policy for isolation violations.
- Implement a dual-layer dial-number classifier in C with strict toll-fraud isolation.
- Remediate a `/tmp` symlink/TOCTOU vulnerability and a `strcmp()` timing side channel.

### Prerequisites & Setup
- Linux workstation with `gcc`, Python 3, and `nft` (optional, or text-based policy fixture).

### Tasks
1. **Firewall Audit Engine (`fw_audit.py` or `fw_audit.sh`):** Given a provided UCI/nftables configuration fixture containing `lan`, `iot`, `guest`, and `wan` zones, detect and report:
   - Any `wan`, `iot`, or `guest` zone whose `input` or `forward` policy is not `REJECT`/`DROP`.
   - Any enabled forwarding from `iot -> lan`, `guest -> lan`, or `guest -> iot`.
   - Any listener bound to `0.0.0.0` without an explicit local restriction rule.
2. **Toll-Fraud Dial Classifier (`dial_rules.c`):** Implement `enum dial_class classify_dial(const char *raw, const struct mt_conf *cfg, char *normalized, size_t cap)` that:
   - Normalizes `+94XXXXXXXXX` and `0094XXXXXXXXX` to `0XXXXXXXXX` (using fictional test numbers like `+94700000101`).
   - Allows configured emergency numbers (e.g., `119`, `112`) even during `WAN_LTE` or `paused` state.
   - Rejects international prefixes (`00…`), short codes not in the emergency list, and malformed/non-digit inputs.
   - Masks any 7+ digit number to its last 3 digits in log output (`mask_digits()`).
3. **Local Security Hardening (`safe_io.c`):**
   - Replace an insecure `fopen("/tmp/app.flag", "w")` with a safe `open(..., O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)` + `fstat()` regular-file check, and write a unit test proving a pre-planted symlink is rejected with `ELOOP`.
   - Implement `ct_memeq()` for bearer-token verification and write a unit test covering equal, unequal, prefix-matching, and zero-length inputs.

### Verification Criteria
- `dial_rules` unit test suite passes under ASan + UBSan with 100% branch coverage on refusal and normalization paths.
- Symlink attack test fails closed (`ELOOP`) and does not modify the symlink target.

### Grading Rubric (100 pts)
| Criterion | Points |
|---|---|
| Firewall audit script catches all injected misconfigurations (0 false negatives) | 25 |
| `dial_rules.c` normalization, emergency exemption, toll-fraud blocking & digit masking | 35 |
| `O_NOFOLLOW` + `fstat` TOCTOU defense & symlink attack verification test | 20 |
| Constant-time `ct_memeq()` implementation & security justification | 20 |

---

## Lab 3: Deterministic Pure-Core State Machine & Event-Loop Shell (20%)

**Aligned Module:** Module 3 (Weeks 7–9)  
**Estimated Time:** 8–10 hours

### Objectives
- Design and implement a pure functional call state machine in C with zero OS syscalls.
- Enforce unified FIFO output ordering and monotonic `seq` fencing.
- Build a single-threaded `poll()` + `signalfd()` I/O shell with non-blocking line framing.

### Prerequisites & Setup
- Linux workstation with `gcc` (ASan/UBSan support) and Python 3.

### Tasks
1. **Pure Core (`call_fsm.h` / `call_fsm.c`):** Implement a 6-state call FSM (`IDLE`, `RINGING`, `ANSWERED`, `DIALLING`, `BRIDGED`, `ENDING`) with pure entry points `fsm_on_event()`, `fsm_on_timer()`, and `fsm_on_req_failed()`.
   - Every emitted output (`OUT_REQ`, `OUT_EDGE`, `OUT_TIMER`, `OUT_LOG`) is stamped with `t->seq`.
   - Stale `fsm_on_timer()` or `fsm_on_req_failed()` calls whose `seq != t->seq` must produce zero outputs and zero state mutations.
   - If the output list fills (`MAX_OUTS = 16`), reserve the final slot for an `OUT_LOG` overflow warning rather than silently truncating.
2. **Unit Test Suite (`test_fsm.c`):** Write at least 12 deterministic unit tests covering:
   - Normal incoming and outgoing call lifecycles.
   - Stale timer firing immediately after a call ends and a new call begins.
   - Prerequisite request failure dropping queued `DIAL` so the modem is never dialed.
   - Graceful reset on peer reconnect.
3. **Imperative `poll()` Shell (`fsm_shell.c`):** Wrap the pure core in a single-threaded `poll()` loop over:
   - `signalfd()` (`SIGTERM`, `SIGINT`)
   - A loopback TCP listener accepting line-delimited commands (using a bounded 512-byte `linebuf` that disconnects oversized lines)
   - `CLOCK_MONOTONIC` timer deadlines (sleeping with timeout `-1` when idle).

### Verification Criteria
- `make test` compiles with `-Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined` and passes all C unit tests and a Python TCP test client that injects partial reads (`"RI"` + `"NG 0700000101\n"`), concatenated lines, and oversized frames.

### Grading Rubric (100 pts)
| Criterion | Points |
|---|---|
| Pure core purity (zero syscalls/sockets/clocks in `call_fsm.c`) & state accuracy | 30 |
| Sequence-number fencing & FIFO failure-drop invariants | 25 |
| Single-threaded `poll()` + `signalfd()` shell & bounded `linebuf` framing | 25 |
| Comprehensive ASan/UBSan unit & Python integration tests | 20 |

---

## Lab 4: Real-Time AudioSocket PCM Bridge & Goertzel DTMF Detector (20%)

**Aligned Module:** Module 4 (Weeks 10–12)  
**Estimated Time:** 8–10 hours

### Objectives
- Implement an AudioSocket TCP TLV framer/parser free of alignment undefined behavior.
- Build a bounded circular PCM ring buffer with high/low watermark drift control.
- Implement and validate a Goertzel DTMF detector against synthetic tones, twist, and speech/noise.

### Prerequisites & Setup
- Linux workstation with `gcc`, `-lm`, and Python 3 (for generating synthetic WAV/PCM test signals).

### Tasks
1. **Goertzel DTMF Detector (`dtmf.c`):** Implement `dtmf_init()` and `dtmf_feed()` using $N = 102$ samples at $f_s = 8000\text{ Hz}$ with all five guards (minimum amplitude, 8 dB twist, 6 dB group dominance, 55% spectral purity, 2-block debounce & 2-block re-arm).
2. **Synthetic Signal Validation (`test_dtmf.py` / `test_dtmf.c`):** Generate 8 kHz `S16_LE` PCM test vectors and verify:
   - All 16 DTMF keys (`0`–`9`, `*`, `#`, `A`–`D`) at 40 ms tone / 40 ms gap are decoded with 100% accuracy.
   - Repeated digits (`2`, 40 ms silence, `2`) produce `"22"`; a single held 300 ms tone produces `"2"`.
   - A 425 Hz dial tone, white noise, a 12 dB excessive-twist tone, and a two-key chord (`1`+`2`) produce **zero** detections.
3. **AudioSocket Server & Ring Buffer (`audio_bridge.c`):** Implement a loopback TCP server speaking AudioSocket (`0x01` UUID, `0x10` 320-byte `S16_LE` frames, `0x00` hangup) in `fake` mode (emitting a real-time-paced 1 kHz `-12 dBFS` sine wave every 20 ms while receiving inbound `0x10` frames into a 1-second circular ring buffer with `QHIGH=160 ms` / `QLOW=80 ms` drop control).
   - Use `memcpy()` (never misaligned `short *` casts) when unpacking `0x10` payloads.
   - Install `SIGTERM` without `SA_RESTART` and verify clean exit even when the peer stops reading.

### Verification Criteria
- Zero ASan/UBSan errors (specifically verifying alignment safety on odd-offset TLV payloads).
- Ring-buffer stress test proves bounded latency under a +5% simulated clock-drift burst.

### Grading Rubric (100 pts)
| Criterion | Points |
|---|---|
| Goertzel recurrence accuracy & all 5 talk-off/debounce guards | 35 |
| Synthetic PCM test suite (all 16 keys, hold vs. repeat, negative noise/chord tests) | 20 |
| Alignment-safe AudioSocket TLV parser/framer & `SIGTERM` non-blocking teardown | 25 |
| Ring buffer watermark drift control & underrun silence padding | 20 |

---

## Capstone Mini-Project: End-to-End Simulated Cellular Telephony Trunk (15%)

**Weeks 11–12 Integration Deliverable**

### Scenario
Combine the components built in Labs 2, 3, and 4 into a working, fully simulated **two-daemon + audio-bridge telephony trunk** running locally on a Linux workstation:
1. **`sim_mobiled`:** Connects to a Python **PTY fake modem** (accepting `ATD`, `ATA`, `ATH`, `AT+CHLD=0`, emitting `RING`, `+CLIP`, `+CLCC`), enforces toll-fraud rules, writes masked call records to `calls.csv`, and speaks the line-delimited Edge protocol on `127.0.0.1:4581`.
2. **`sim_trunkd`:** Connects to `sim_mobiled` and accepts a mock Asterisk ARI WebSocket connection on `127.0.0.1:4582`, driving the pure-core call state machine with `StasisStart`-gated prompts.
3. **`sim_modemaudio`:** Spawned on demand per call, streaming real-time AudioSocket PCM and emitting `INDTMF <digit>` events to allow direct-dial extension routing (`100`, `201`–`299`) without hairpinning to external numbers.

### Required End-to-End Demo Scenarios (Automated Test Script)
1. **Standard Incoming Call:** PTY emits `RING` + `+CLIP` $\rightarrow$ `sim_trunkd` originates house ring $\rightarrow$ house answers $\rightarrow$ `sim_modemaudio` streams audio $\rightarrow$ hangup writes masked `calls.csv` row.
2. **Allow-Listed Direct-Dial:** Allow-listed caller rings $\rightarrow$ answered with prompt after `StasisStart` $\rightarrow$ caller sends DTMF `201` via AudioSocket $\rightarrow$ bridged to extension `201`.
3. **Toll-Fraud Attempt:** Outbound dial to `+44-20-7946-0958` (international) is rejected with `REFUSED rule` and never reaches `ATD` on the PTY.
4. **Fibre Outage Protection:** `WAN lte` blocks regular outbound calls (`REFUSED outage`), while emergency `119` still reaches the PTY.

### Capstone Rubric (100 pts)
- End-to-end automated integration suite passing under ASan/UBSan: **40 pts**
- Clean architectural separation (pure core, safe IPC, log masking, zero warnings): **30 pts**
- Failure-mode resilience (peer disconnect, SIGTERM drain, malformed frames): **20 pts**
- Architecture diagram & concise operational runbook: **10 pts**

---

## Sample Written Exam & Oral Viva Questions (20%)

### Part A: Written Systems Analysis Questions

#### Question 1 (ABI & Embedded Kernels)
A cross-compiled static ARM binary built with a modern GCC toolchain fails on a Linux 4.4 embedded modem with `ENOTTY` on every ALSA `SNDRV_PCM_IOCTL_STATUS` call, even though `/dev/snd/pcmC2D0c` opens successfully.
1. Explain the exact mechanism causing `ENOTTY`.
2. What two compiler preprocessor flags resolve this, and what trade-off do they introduce regarding dates after January 19, 2038?

> **Model Answer Sketch:**
> 1. Linux encodes `sizeof(struct snd_pcm_status)` into the 32-bit `ioctl` command number via `_IOWR(...)`. Modern 32-bit ARM toolchains default to `_TIME_BITS=64` (16-byte `struct timespec`), whereas Linux 4.4 expects 32-bit `struct timespec` (8 bytes). The resulting `ioctl` request integer does not match any `case` in the 4.4 kernel's ALSA `ioctl` switch table, returning `ENOTTY`.
> 2. `-U_TIME_BITS -U_FILE_OFFSET_BITS`. Trade-off: the binary uses 32-bit `time_t` (wrapping in 2038) and 32-bit `off_t` (2 GiB file limit), which is acceptable only when targeting a legacy 32-bit kernel that lacks 64-bit time syscalls/ioctls.

---

#### Question 2 (Networking & Security)
A home router sits behind ISP Carrier-Grade NAT (`100.64.0.0/10`) and runs Asterisk ARI behind an `nginx` reverse proxy on port 443. The administrator argues: *"We are behind CGNAT and our WAN firewall is set to REJECT, so we don't need `restrict_locally` in nginx or `PasswordAuth off` on SSH."*
Identify **three distinct flaws** in this reasoning.

> **Model Answer Sketch:**
> 1. **CGNAT Neighbor Threat:** CGNAT does not isolate subscribers from other compromised hosts on the same carrier network (`100.64.0.0/10`), which routinely scan neighbor IPs (~1 pkt/s observed in production).
> 2. **Single-Layer Failure (Lack of Defense-in-Depth):** If any firewall mistake occurs (e.g., an uplink placed in the wrong zone or a stray port forward), `0.0.0.0` listeners are immediately exposed. Binding SSH to the LAN interface and enforcing `restrict_locally` in nginx provides a second independent wall.
> 3. **LAN/Wi-Fi Lateral Movement:** Leaving SSH password authentication enabled allows any compromised IoT or Wi-Fi device on the LAN to brute-force `root` without touching the WAN firewall at all.

---

#### Question 3 (State Machines & Asynchronous Concurrency)
In a single-threaded `poll()` daemon (`trunkd`), explain how a `HANGUP` command could overtake a `DIAL` command even without threads, and describe the two invariants used to prevent both command overtaking and stale failure callbacks from killing the next call.

> **Model Answer Sketch:**
> - **Overtaking mechanism:** If `DIAL` is queued behind an asynchronous `TO_REST` (`POST .../answer`) while `HANGUP` is written directly to the edge TCP socket, `HANGUP` arrives at `mobiled` first (ignored because idle), followed by `DIAL` (placing an orphaned cellular call).
> - **Invariant 1 (Unified Output FIFO):** All outputs (`TO_REST`, `TO_EDGE`, `TO_TIMER`) share one strict FIFO; `TO_EDGE` waits for prior `TO_REST` requests, and a failed prerequisite `TO_REST` drops remaining dependent outputs from that batch.
> - **Invariant 2 (Monotonic `seq` Fencing):** Every call has a unique `uint64_t seq` stamped on all outputs; any REST failure or timer callback whose `seq != t->seq` is ignored.

---

#### Question 4 (Real-Time Audio & DSP)
In `modemaudio.c`, why does `finish()` call `_exit(rc)` without calling `pcm_close()` on the open TinyALSA streams? Additionally, why must an AudioSocket `0x10` payload never be read via `(const short *)(buf + 3)`?

> **Model Answer Sketch:**
> 1. On the vendor Linux 4.4 `saudio` driver, closing one stream (`cap`) while the paired stream (`pb`) is still open can deadlock inside the kernel's SIPC `sblock` shared-memory teardown wait. Resetting mixer controls and calling `_exit(rc)` lets the kernel reclaim both file descriptors atomically without hanging.
> 2. The AudioSocket TLV header is 3 bytes long, placing `buf + 3` at an odd memory address. Casting to `const short *` and dereferencing is C Undefined Behavior (misaligned access + strict aliasing violation), causing UBSan aborts and hardware `SIGBUS` crashes on strict-alignment MIPS/ARM CPUs. `memcpy()` into an aligned buffer is required.

---

### Part B: Oral Viva Prompts (15-Minute Defense)

Students draw two prompts and defend their design decisions on a whiteboard:
1. **Design Trade-off:** *"Why did you choose a single-threaded `poll()` loop with a pure functional core instead of a thread-per-call architecture with `pthread_mutex_t`? Under what workload would your choice become a bottleneck?"*
2. **Debugging Walk-through:** *"Walk me through what happens if `modemaudio` receives a burst of 400 ms of audio from Asterisk over TCP due to a Wi-Fi/router scheduling hiccup. How does your ring buffer react, and what does the caller hear?"*
3. **Security Audit:** *"Suppose an attacker gains non-root shell access on the router as user `nobody`. Can they place a cellular call through `mobiled` on `127.0.0.1:4581`? How would you harden that local boundary?"*
4. **Protocol Race:** *"Trace what happens in Asterisk ARI if `trunkd` calls `POST /channels/{id}/play` immediately after `POST /channels/externalMedia` returns HTTP 200. How does your state machine eliminate this race?"*
