# CS 442: Applied Embedded Systems, Networking & Real-Time Telephony

**Course Level:** 3rd / 4th Year Undergraduate Computer Science Elective (12 Weeks, 4 Credits)  
**Prerequisites:** Operating Systems (POSIX processes, virtual memory, file descriptors), Computer Networks (TCP/IP, routing, NAT), Systems Programming in C  
**Reference Platform:** Dual-SoC Embedded LTE Router & Home PBX Architecture (MediaTek MT7621 MIPS + UNISOC ARM LTE Modem, OpenWrt Linux, Asterisk PBX, Custom C Daemons)

---

## 1. Course Overview & Philosophy

Most undergraduate curricula teach operating systems, computer networks, cybersecurity, and digital signal processing as isolated silos. In real-world systems engineering, however, the hardest bugs—and the most rewarding designs—live at the **boundaries between layers**: where a 64-bit `time_t` ABI clashes with a 32-bit kernel `ioctl`, where a single-threaded `poll()` loop must survive a stalled TCP peer without dropping a cellular voice call, or where an unguarded local loopback service becomes a toll-fraud vector.

**CS 442** bridges these silos by studying a complete, production-grade embedded systems platform from silicon to voice packets. Over 12 weeks, students dissect and build components of a dual-SoC embedded Linux router that simultaneously acts as a multi-WAN gateway, a segmented firewall, an analog/SIP private branch exchange (PBX), and a real-time cellular voice bridge.

> [!NOTE]
> All IP addresses, phone numbers, credentials, and hostnames in this coursework use generic documentation placeholders (RFC 5737 `192.0.2.0/24`, generic RFC 1918 `192.168.1.0/24`, and fictional `555` / `0XX-XXX-XXXX` numbering).

---

## 2. Course Learning Outcomes (Bloom's Taxonomy)

Upon successful completion of this course, students will be able to:

1. **Analyze** heterogeneous multi-SoC embedded architectures, flash/UBI storage hierarchies, and USB/SPI/PCM hardware interconnects (`Analyze`).
2. **Construct** cross-compiled C binaries and kernel-compatible userspace drivers across disparate ABIs (`mipsel` musl vs. `armv7l` glibc, 32-bit vs. 64-bit `time_t` / `off_t`) (`Apply` / `Create`).
3. **Design** defense-in-depth network topologies using VLANs, stateful zone-based firewalls, multi-WAN failover, and strict local trust boundaries (`Create` / `Evaluate`).
4. **Evaluate** embedded threat models, including carrier-grade NAT (CGNAT) neighbor threats, toll-fraud isolation, TOCTOU/symlink races in shared temp directories, and timing side channels (`Evaluate`).
5. **Architect** deterministic, single-threaded, event-driven C daemons using the "pure functional core / imperative I/O shell" pattern, validated under AddressSanitizer, UndefinedBehaviorSanitizer, and PTY/WebSocket harnesses (`Create`).
6. **Diagnose** real-time audio and telephony faults—including clock-domain drift, ALSA underruns (XRUNs), DSP shared-memory ring exhaustion, and asynchronous SIP/ARI lifecycle races (`Analyze` / `Evaluate`).

---

## 3. System Architecture Map

The entire 12-week curriculum traces data and control flow across the following dual-SoC architecture:

```mermaid
flowchart LR
    subgraph LAN["Home Network (VLANs & Wi-Fi)"]
        SIP["SIP Softphones & Desk Phones"]
        RJ11["Analog Handset (RJ11 FXS)"]
        IOT["IoT & Guest Clients (Isolated Zones)"]
    end

    subgraph Router["Router SoC: MediaTek MT7621 (MIPS, OpenWrt, Kernel 6.12)"]
        SLIC["Le9641 SLIC (SPI + PCM kmods)"]
        FW["nftables / firewall4 + SQM"]
        AST["Asterisk PBX (PJSIP + ARI + AudioSocket)"]
        TRUNKD["trunkd (Pure FSM + ARI WS Shell)"]
        MOBILED["mobiled (AT Control + ADB + WAN Watch)"]
    end

    subgraph Modem["Modem SoC: UNISOC ARMv7l (Vendor Linux, Kernel 4.4)"]
        USB["USB Gadget (CDC-NCM + 3x AT + ADB)"]
        MA["modemaudio (TinyALSA + Goertzel DTMF)"]
        SIPC["SIPC sblock Shared-Memory Rings"]
        DSP["Baseband DSP & Cellular Radio"]
    end

    RJ11 <-->|"Analog Loop / Ring / Audio"| SLIC
    SLIC <-->|"Userspace FXS Daemon"| AST
    SIP <-->|"SIP / RTP (LAN only)"| AST
    IOT -->|"Restricted WAN-only"| FW
    AST <-->|"Outbound ARI WebSocket (127.0.0.1)"| TRUNKD
    TRUNKD <-->|"Line-delimited Edge Protocol (127.0.0.1)"| MOBILED
    AST <-->|"AudioSocket TCP PCM (via adb forward)"| MA
    MOBILED <-->|"ttyUSB AT + ADB Control"| USB
    USB <-->|"ALSA Card 2 (saudiolte)"| MA
    MA <-->|"Shared-Memory IPC"| SIPC
    SIPC <-->|"Voice Frames"| DSP
```

---

## 4. 12-Week Schedule & Curriculum Navigation

| Weeks | Module | Core Topics | Lab / Assessment |
|---|---|---|---|
| **Weeks 1–3** | [Module 1: Hardware & Embedded Linux](modules/01-hardware-and-embedded-linux.md) | Dual-SoC Router/Modem architecture (MT7621 MIPS + UNISOC ARM), MTD/SquashFS/OverlayFS/UBI, USB Gadget & CDC-NCM/AT multiplexing, Cross-compilation (`musl` vs `glibc`, `-U_TIME_BITS`), FXS/SLIC telephony hardware. | **Lab 1:** Cross-Compilation ABI Forensic Audit & Binary Portability |
| **Weeks 4–6** | [Module 2: Networking & Security Engineering](modules/02-networking-and-security.md) | Zone-based firewalls (`nftables`/`fw4`), IoT/Guest segmentation, SQM/CAKE, Dual-WAN PPPoE/LTE failover & conntrack flushing, Threat modeling, Toll-fraud isolation, Loopback vs. UNIX sockets, `/tmp` TOCTOU races, Constant-time auth. | **Lab 2:** Threat Modeling, Zone Hardening & TOCTOU Remediation |
| **Weeks 7–9** | [Module 3: Systems Programming & State Machines](modules/03-systems-programming-and-state-machines.md) | Single-threaded `poll()` event loops, `signalfd` & monotonic deadlines, Pure Functional Core vs. Imperative I/O Shell (`trunkd`/`mobiled`), FIFO output ordering & sequence-number fencing, Non-blocking I/O & backpressure, Wire framing, ASan/UBSan & deterministic PTY/WS testing. | **Lab 3:** Deterministic Pure-Core State Machine & Sanitizer Harness |
| **Weeks 10–12** | [Module 4: Real-Time Audio & Telephony](modules/04-realtime-audio-and-telephony.md) | Digital PCM audio, Framing (20 ms vs. 40 ms), Ring buffers & clock-domain drift, ALSA/TinyALSA & XRUN recovery, Shared-memory IPC (`sblock` AP↔DSP rings), Goertzel DTMF detection, SIP/Asterisk ARI & AudioSocket, Production post-mortems. | **Lab 4:** Real-Time AudioSocket PCM Bridge & Goertzel DTMF Detector |
| **Finals** | [Labs, Capstone & Assessments](labs/labs-and-assessments.md) | Capstone Mini-Project (End-to-End Simulated Telephony Trunk) + Written Exam / Oral Viva Question Bank with model answer sketches. | **Capstone + Final Exam / Viva** |

---

## 5. Assessment Breakdown

| Component | Weight | Description |
|---|---|---|
| **Lab 1** (Embedded ABI & Cross-Compilation) | 10% | Static ARM cross-build, `ioctl` struct-size verification, filesystem/storage analysis. |
| **Lab 2** (Network Isolation & Local Security) | 15% | Firewall policy audit, toll-fraud dialplan test, safe `O_NOFOLLOW` file handling, constant-time comparison. |
| **Lab 3** (Pure State Machine & Event Loop) | 20% | Implementing a deterministic C state machine with sequence fencing, zero-warning ASan/UBSan tests, and a `poll()` shell. |
| **Lab 4** (Real-Time Audio & Goertzel DSP) | 20% | Building a non-blocking AudioSocket client/server with ring-buffer jitter absorption and a Goertzel DTMF detector. |
| **Capstone Mini-Project** | 15% | Integrating the state machine, wire protocol, and audio bridge into a working end-to-end simulated trunk tested via PTY & loopback TCP. |
| **Final Exam & Oral Viva** | 20% | Written architecture & debugging analysis plus a 15-minute live oral defense of design trade-offs. |

---

## 6. Course Policies & Engineering Standards

- **Zero-Warning Discipline:** All C lab submissions must compile cleanly under `-std=gnu11 -Wall -Wextra -Werror`.
- **Sanitizer Gate:** Every userspace C binary must pass its test suite under `-fsanitize=address,undefined -fno-sanitize-recover=undefined`.
- **Reproducibility & Idempotency:** All shell provisioning and configuration scripts must support a read-only dry-run mode and converge cleanly when executed twice.
- **Privacy by Design:** Logs and telemetry emitted by student daemons must mask sensitive identifiers (e.g., phone numbers of 7+ digits masked to their last 3 digits) and never hardcode secrets in source control.
