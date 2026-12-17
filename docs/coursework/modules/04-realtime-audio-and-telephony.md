# Module 4: Real-Time Audio, DSP & Telephony Systems (Weeks 10–12)

## Learning Outcomes

By the end of Module 4, students will be able to:
1. **Calculate** PCM digital audio bitrates, frame sizes, ring-buffer latencies, and clock-domain drift bounds for narrowband telephony (`Apply`).
2. **Analyze** Linux ALSA / TinyALSA streaming pipelines, asymmetric capture/playback hardware constraints, prefill strategies, and XRUN (underrun/overrun) recovery (`Analyze`).
3. **Explain** Application-Processor-to-Baseband-DSP shared-memory IPC (`SIPC` / `sblock` rings) and diagnose ring-exhaustion deadlocks (`Understand` / `Analyze`).
4. **Derive** and **implement** a Goertzel-algorithm DTMF detector with twist, dominance, spectral-purity, and temporal-debounce guards (`Apply` / `Create`).
5. **Evaluate** real-world SIP, Asterisk ARI, and AudioSocket protocol interactions—including PJSIP module-slot exhaustion, ARI `StasisStart` lifecycle races, and binary framing alignment bugs (`Evaluate`).

---

## 1. Digital Telephony Audio: PCM, Framing & Clock Domains

Narrowband PSTN and cellular voice operate at **8,000 Hz** (Nyquist limit 4 kHz, capturing human speech formants at 300–3,400 Hz) with **16-bit signed linear little-endian PCM (`S16_LE` / `slin`)**:
- **Sample rate:** $f_s = 8000\text{ samples/s}$
- **Bytes per sample:** 2 bytes (mono) $\rightarrow$ $16,000\text{ bytes/s} = 128\text{ kbps}$
- **AudioSocket / RTP Frame (`FR = 160` samples):** $160 / 8000 = 20\text{ ms} = 320\text{ bytes}$
- **Modem ALSA Hardware Period (`PER = 320` samples):** $320 / 8000 = 40\text{ ms}$ (4 periods in ring buffer = 160 ms total hardware ring).

Because each hardware capture period (320 samples) equals **two** AudioSocket frames (2 × 160 samples), `modemaudio` reads one 40 ms period from ALSA and transmits two consecutive 20 ms AudioSocket frames over TCP.

### The Two-Clock Problem (Clock-Domain Drift)
In any distributed audio bridge, there are **two independent crystal oscillators**:
1. The **Modem Baseband DSP clock** (driving ALSA card 2 `saudiolte`).
2. The **Router Asterisk clock** (driving RTP/AudioSocket packet pacing).

Even a 50 parts-per-million (ppm) crystal mismatch means one clock drifts by 1 sample every 2.5 seconds (~1.44 seconds per 8 hours). Without drift absorption:
- If Asterisk sends faster than the modem consumes, playback latency grows without bound.
- If Asterisk sends slower, the playback DMA buffer starves, causing an audible click (**underrun / XRUN**).

**Solution in `modemaudio.c` (Single-Clock Pacing + Watermark Ring Buffer):**
- **Capture clocks both directions:** The main loop blocks on `pcm_wait(cap, 200)` (the modem's hardware clock). Every time a 40 ms capture period arrives, it drains TCP non-blockingly (`recv(..., MSG_DONTWAIT)`) into a 1-second circular ring buffer (`QCAP = 8000` samples) and writes exactly 320 samples to playback.
- **High-Watermark Drop (`QHIGH = 4 * PER = 160 ms`):** If queued playback audio exceeds 160 ms (e.g., due to clock drift or a TCP burst), `modemaudio` drops the oldest samples down to `QLOW = 2 * PER = 80 ms`, keeping conversational latency strictly bounded.
- **Underrun Comfort Silence:** If fewer than 320 samples are queued, the remainder is zero-padded (silence) rather than stalling the hardware playback write.

```mermaid
flowchart LR
    subgraph ModemDSP["Modem Baseband & ALSA (Card 2: saudiolte)"]
        CAP["Capture PCM<br/>Mono 8 kHz, 40 ms period"]
        PB["Playback PCM<br/>Stereo 8 kHz, 40 ms period"]
    end

    subgraph MA["modemaudio (Single-Clock Loop on Modem)"]
        DTMF["Goertzel DTMF Detector<br/>(102-sample blocks)"]
        SPLIT["Frame Splitter<br/>(320 -> 2x 160 samples)"]
        RING["Playback Ring Buffer<br/>(QCAP=1s, QHIGH=160ms, QLOW=80ms)"]
        M2S["Mono -> Stereo Duplicator"]
    end

    subgraph Router["Router (Asterisk PBX)"]
        AS["AudioSocket TCP<br/>(127.0.0.1:4580 via adb forward)"]
    end

    CAP -->|"pcm_readi (40ms)"| DTMF
    DTMF -->|"INDTMF <digit> on stdout"| Router
    CAP --> SPLIT
    SPLIT -->|"2x 0x10 TLV frames (20ms)"| AS
    AS -->|"Non-blocking recv + TLV parse"| RING
    RING -->|"320 samples (or silence)"| M2S
    M2S -->|"pcm_writei (40ms)"| PB
```

---

## 2. ALSA, TinyALSA & Shared-Memory IPC (`SIPC` / `sblock`)

Desktop Linux uses `libasound` (ALSA userspace), which pulls in configuration parsers, software resamplers, and plugins. On constrained embedded Linux (Android/Yocto modems), **TinyALSA** provides a minimal, direct wrapper over `/dev/snd/pcmC*D*` and `/dev/snd/controlC*` ioctls.

### Hardware Quirks of Modem Voice Cards
On the UNISOC reference modem, ALSA card 2 (`saudiolte`) is **not a physical DAC/ADC**—it is a virtual ALSA driver backed by **SIPC `sblock`** (Shared-Memory Inter-Processor Communication rings between the ARM Application Processor and the Baseband DSP):
1. **Asymmetric Channel Geometry:** Capture is **mono** (1 channel, caller voice), whereas playback requires **stereo** (2 channels, duplicating each mono sample to L/R).
2. **Explicit Mixer Routing:** Before opening PCM streams, TinyALSA `mixer_ctl_set_value()` must configure the DSP voice-call mixer switches and digital gains (`16384` = unity gain), and tear them down (`0`) on exit so subsequent cellular calls aren't muted or distorted.
3. **Prefill Against Instant Underrun:** Immediately after `pcm_prepare(pb)`, `modemaudio` writes **two periods (80 ms) of silence** (`pcm_writei`) before entering the main loop so the DMA/SIPC consumer never immediately triggers an XRUN on tick 0.

---

## 3. Goertzel Algorithm for In-Band DTMF Detection

When an allow-listed mobile caller dials into the SIM and enters a 3-digit house extension, the keypad tones arrive as **in-band DTMF** audio inside the 8 kHz PCM stream. Running a full 128-point FFT on every block wastes CPU computing 120 frequency bins we don't care about.

Instead, `trunk/modemaudio/dtmf.c` uses the **Goertzel algorithm**—a 2nd-order IIR resonator that computes the exact DFT magnitude at only the **8 DTMF frequencies**:
- **Row group (low):** 697, 770, 852, 941 Hz
- **Column group (high):** 1209, 1336, 1477, 1633 Hz

### Mathematical Formulation
For each frequency $f_i$ at sample rate $f_s = 8000\text{ Hz}$ over a block of $N = 102$ samples ($12.75\text{ ms}$, giving a $78.4\text{ Hz}$ bin width):
1. Precompute the filter coefficient:
   $$c_i = 2 \cos\!\left(\frac{2\pi f_i}{f_s}\right)$$
2. For each incoming sample $x[n]$ ($n = 0 \dots N-1$), update the recurrence:
   $$q_0 = c_i \, q_1 - q_2 + x[n], \qquad q_2 \leftarrow q_1, \qquad q_1 \leftarrow q_0$$
3. At the end of the block, compute the squared magnitude (power) without any trigonometric calls:
   $$P_i = q_1^2 + q_2^2 - c_i \, q_1 \, q_2$$

### Why Raw Peak Picking Fails ("Talk-Off")
Human speech frequently contains formants near DTMF frequencies. To prevent speech from triggering false digits (**talk-off**), `dtmf.c` enforces **five simultaneous ITU-T Q.24-inspired criteria**:
1. **Minimum Amplitude:** Both strongest row tone $P_r$ and column tone $P_c$ must exceed `MIN_AMP` ($\approx -47\text{ dBFS}$).
2. **Twist Limit (8 dB):** The ratio between row and column power must satisfy $P_r \le 6.3\,P_c$ and $P_c \le 6.3\,P_r$.
3. **Group Dominance (6 dB):** Each winning tone must beat every other tone in its own 4-frequency group by at least $4\times$ in power (rejects chords and broadband noise).
4. **Spectral Purity (55%):** The two winning tones must account for at least 55% of total block energy $\sum x[n]^2$ (rejects speech/music).
5. **Temporal Debounce & Re-arming:** A digit is emitted only after **2 consecutive agreeing blocks** ($25.5\text{ ms}$, catching any standard $\ge 40\text{ ms}$ DTMF tone regardless of block alignment) and re-arms only after **2 quiet blocks** without that key, so holding a key emits one digit while pressing `2-2` emits two.

---

## 4. SIP, Asterisk ARI & AudioSocket Framing

### AudioSocket Binary Wire Protocol
Asterisk's `AudioSocket` protocol streams raw PCM over TCP using a minimalist 3-byte **Type-Length-Value (TLV)** header:
- Byte 0: **Kind** (`0x01` = 16-byte Call UUID, `0x10` = 16-bit `S16_LE` audio payload, `0x00` = Hangup, `0xff` = Error)
- Bytes 1–2: **Big-endian uint16 payload length** (for `0x10`, `320` bytes = 160 samples)
- Bytes `3..3+len-1`: **Payload bytes**

> [!CAUTION]
> **Undefined Behavior Trap in Binary Parsing:** Because the TLV header is **3 bytes** (an odd number), the audio payload `d = rb + p + 3` frequently begins at an **odd memory address**. Casting `(const short *)d` and dereferencing it violates strict aliasing and alignment rules (triggering UBSan on x86 and hardware `SIGBUS` faults on strict-alignment MIPS/ARM architectures). `modemaudio.c` safely copies bytes via `memcpy()` into an aligned `short` array before processing.

### Case Study 4.1: OpenWrt PJSIP 32-Slot Module Table Exhaustion
When enabling **HEP (Homer Encapsulation Protocol)** on Asterisk to mirror live SIP signaling to `sngrep`, Asterisk reported `res_pjsip_hep: Running`—yet zero packets were captured!

**Root Cause:** OpenWrt's compiled `pjproject` library had a hard compile-time limit of **32 PJSIP module slots** (`PJSIP_MAX_MODULE = 32`). Every slot was already occupied by stock PJSIP modules, so `res_pjsip_hep` loaded into Asterisk without registering its PJSIP callback hook. Disabling an unused module (`res_pjsip_history`) freed 1 slot, immediately restoring HEP capture.  
**Lesson:** "Module loaded" does not guarantee "callback registered"—always verify end-to-end telemetry with live probes.

---

## 5. Real-World Debugging Post-Mortems

### Post-Mortem 1: The ARI `StasisStart` Lifecycle Race
**Symptom:** When an allow-listed caller dialed the SIM (`TS_IN_DIRECT`), `trunkd` created an `externalMedia` channel (`mt<seq>-em`) to bridge the caller's audio and immediately issued `POST /channels/mt<seq>-em/play` to play `"extension, beep"`. Intermittently, Asterisk returned `404 Channel not in Stasis application`, leaving the caller in dead silence!

**Root Cause:** Asterisk's `POST /channels/externalMedia` HTTP call returns `200 OK` as soon as the channel object is allocated—**before** the channel asynchronously enters the Stasis application and emits its `StasisStart` WebSocket event. Issuing `play` before `StasisStart` raced with Asterisk's internal channel thread.

```mermaid
sequenceDiagram
    participant T as trunkd
    participant A as Asterisk ARI

    Note over T,A: BUGGY FLOW (Race Condition)
    T->>A: POST /channels/externalMedia (id=mt42-em)
    A-->>T: 200 OK (channel created, NOT yet in Stasis)
    T->>A: POST /channels/mt42-em/play (prompt)
    A-->>T: 404 Not in Stasis! (Prompt lost)
    A-->>T: WS Event: StasisStart (mt42-em) [Too late!]

    Note over T,A: FIXED FLOW (Event-Gated)
    T->>A: POST /channels/externalMedia (id=mt42-em)
    A-->>T: 200 OK
    A-->>T: WS Event: StasisStart (mt42-em)
    Note over T: Sets direct_em_up = true
    T->>A: POST /channels/mt42-em/play (prompt)
    A-->>T: 201 Created (Prompt plays reliably)
```

**Fix:** Track `bool direct_em_up` in `struct trunk`. Never emit `RQ_PLAY` on `mt<seq>-em` until the `StasisStart` event for `mt<seq>-em` arrives. Also, remember a subtle Asterisk ARI quirk: repeated `media=...&media=...` query parameters are overwritten (Asterisk keeps only the last one); multiple prompts must be passed as a single comma-separated `media=sound:extension,sound:beep` value.

---

### Post-Mortem 2: SIPC `sblock` Shared-Memory Pool Exhaustion & `pcm_close()` Deadlock
**Symptom:** During call teardown on the UNISOC modem, `modemaudio` occasionally hung permanently inside `pcm_close(cap)`, requiring `SIGKILL` and leaving the modem's voice audio broken until a full modem reboot.

**Root Cause:** Inside the vendor Linux 4.4 `saudio` kernel driver, capture and playback share a fixed pool of **SIPC `sblock` shared-memory descriptors** between the ARM CPU and the baseband DSP.
1. If userspace calls `pcm_close(cap)` while `pb` is still open (or while an in-flight `sblock` buffer has not been returned by the DSP), the kernel driver's `saudio_close()` blocks in an uninterruptible wait (`TASK_UNINTERRUPTIBLE`) waiting for the peer stream / DSP handshake to drain—causing a classic **cross-stream teardown deadlock**.
2. Similarly, if `modemaudio` blocks indefinitely in a TCP `send()` to a stalled Asterisk peer, it stops calling `pcm_readi()`, exhausting the DSP's capture `sblock` pool.

**Fixes in `modemaudio.c`:**
1. **Never call `pcm_close()` on teardown:** `finish()` resets the ALSA mixer routes to `0`, unlinks the PID file, and calls `_exit(rc)` directly—letting the Linux kernel tear down both open file descriptors atomically during process exit.
2. **Interruptible `send_all()` without `SA_RESTART`:** `SIGTERM` is installed *without* `SA_RESTART`, and `got_sig` is checked before every `send()` call (handling partial writes that don't return `EINTR`), ensuring `mobiled` can always terminate `modemaudio` cleanly even if Asterisk stops reading TCP.
3. **Bounded `pcm_wait(cap, 200)` watchdog:** If capture delivers no periods for 2 seconds mid-call (or 60 seconds at call start), `modemaudio` exits cleanly with status `2` instead of hanging forever.

---

## 6. Discussion Questions

1. **Latency vs. Jitter Trade-Off:** In `modemaudio.c`, `QHIGH` is 160 ms and `QLOW` is 80 ms. What happens to perceived call quality if you lower `QHIGH` to 40 ms? What happens if you raise it to 600 ms? (Consider ITU-T G.114 one-way conversational delay limits.)
2. **Goertzel Block Size:** Why did `dtmf.c` choose $N = 102$ samples instead of $N = 128$ or $N = 64$? Calculate the frequency resolution $\Delta f = f_s / N$ and explain how it separates 697 Hz from 770 Hz and rejects a 425 Hz dial tone.
3. **TCP vs. UDP for Voice:** Real-time VoIP normally uses UDP (RTP) rather than TCP because TCP retransmissions cause head-of-line blocking. Why is TCP (`AudioSocket` over `adb forward` on local USB) an acceptable—and even advantageous—choice between the modem and router, whereas it would be disastrous over the public internet?
4. **Signal Handling Subtlety:** In `send_all()`, why is checking `errno == EINTR` alone insufficient to guarantee prompt shutdown on `SIGTERM`?

---

## 7. Further Reading

- **ITU-T Recommendations:** *G.114* (One-way transmission time) and *Q.24* (Multifrequency push-button signal reception).
- **Digital Signal Processing:** Richard G. Lyons, *Understanding Digital Signal Processing* (3rd Ed.), Section 13.18 (The Goertzel Algorithm).
- **Asterisk Architecture:** Asterisk Documentation — *Asterisk REST Interface (ARI)*, *External Media & AudioSocket*, and *PJSIP Architecture*.
- **Linux Audio:** Takashi Iwai, *Writing an ALSA Driver* (`Documentation/sound/kernel-api/writing-an-alsa-driver.rst`), and TinyALSA source (`pcm.c` / `mixer.c`).
