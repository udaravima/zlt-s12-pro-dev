# Module 2: Networking & Security Engineering (Weeks 4–6)

## Learning Outcomes

By the end of Module 2, students will be able to:
1. **Design** segmented home/embedded network architectures using VLANs, Linux bridges, zone-based `nftables` firewalls, and per-zone SQM traffic shaping (`Create`).
2. **Analyze** dual-WAN failover dynamics (route metrics, PPPoE LCP keepalives, connection-tracking table flushing, and asymmetric routing hazards) (`Analyze`).
3. **Construct** a formal threat model for a dual-SoC cellular router covering CGNAT neighbor threats, exposed vendor baseband services, and lateral movement from untrusted Wi-Fi clients (`Create`).
4. **Evaluate** toll-fraud attack surfaces in VoIP/cellular PBXs and design multi-layer defense-in-depth controls (`Evaluate`).
5. **Diagnose** and remediate subtle local privilege/trust-boundary vulnerabilities: loopback TCP vs. UNIX domain sockets, `umask` permission regressions, `/tmp` symlink/TOCTOU races, and timing side channels in authentication (`Analyze` / `Apply`).

---

## 1. Segmented Network Architecture & Zone-Based Firewalls

A flat home network where every smart bulb, guest phone, and workstation shares one broadcast domain violates the **Principle of Least Privilege**. In the reference architecture, the router enforces strict Layer-2 and Layer-3 isolation across four firewall zones (`nftables` via OpenWrt `firewall4`):

```mermaid
flowchart LR
    subgraph Zones["Internal Firewall Zones"]
        LAN["Zone: lan (192.168.1.0/24)<br/>Trusted Hosts, SIP Phones, Admin"]
        IOT["Zone: iot (192.168.20.0/24)<br/>Client Isolation, SQM 5/2 Mbps"]
        GUEST["Zone: guest (192.168.30.0/24)<br/>Client Isolation, SQM 30/10 Mbps"]
    end

    subgraph RouterServices["Router Control Plane"]
        DNS["dnsmasq + https-dns-proxy (DoH)"]
        PBX["Asterisk PBX (LAN-only SIP)"]
        ADMIN["SSH (Key-only) + LuCI (LAN-only)"]
    end

    subgraph WAN["Zone: wan (Input/Forward: REJECT)"]
        FIBRE["PPPoE Fibre (Metric 10)"]
        LTE["USB NCM LTE (Metric 20)"]
    end

    LAN -->|"Full Access"| RouterServices
    LAN -->|"One-Way Door (lan -> iot)"| IOT
    LAN -->|"Allowed"| WAN
    IOT -->|"DHCP / DNS Only"| DNS
    IOT -->|"Allowed (Kill-switch capable)"| WAN
    GUEST -->|"DHCP / DNS Only"| DNS
    GUEST -->|"Fibre Only (Blocked on LTE)"| FIBRE
```

### Key Architectural Controls
1. **Default-Deny Input & Forward:** Both `iot` and `guest` zones set `input REJECT` and `forward REJECT`. Only explicit rules allow DHCP (UDP 67) and DNS (TCP/UDP 53) to the router.
2. **One-Way Forwarding (`lan → iot`):** Stateful connection tracking (`ct state established,related`) allows a controller on `lan` (e.g., Home Assistant) to initiate connections to IoT devices, while IoT devices can never initiate connections to `lan` or to the router's SSH/LuCI/SIP ports.
3. **DNS Fencing & Privacy:** All port 53 traffic from `lan`, `iot`, and `guest` is transparently redirected (DNAT) to the router's `dnsmasq`, which forwards upstream exclusively via **DNS-over-HTTPS (`https-dns-proxy`)**. Outbound DNS-over-TLS (TCP 853) is blocked to prevent IoT devices from bypassing local DNS filtering.
4. **Fair Queuing with CAKE (SQM):** Active Queue Management prevents bufferbloat and caps guest/IoT bandwidth. Note a classic Linux ingress/egress inversion pitfall: on a LAN bridge interface, **egress** (`upload` in SQM config) is actually the **clients' download** direction.

---

## 2. Dual-WAN Failover: Fibre (PPPoE) + Cellular (LTE)

Providing seamless internet continuity without complex BGP requires carefully coordinated Layer-3 routing:

- **Primary Uplink (Fibre PPPoE):** Route metric `10`. Configured with aggressive LCP echo keepalives (5 missed echoes, 1 s apart). When the fibre drops, `pppd` tears down the interface and removes the metric-10 default route within ~5–8 seconds.
- **Backup Uplink (LTE CDC-NCM):** Route metric `20`, kept continuously registered (`defaultroute 1`). The moment the metric-10 route vanishes, the kernel immediately forwards packets over the metric-20 LTE route.
- **Conntrack Flushing on Failback:** When fibre returns, the metric-10 route is restored. However, long-lived UDP/TCP flows (like SIP registrations or WireGuard tunnels) remain pinned to the LTE interface's NAT translation in Linux's `nf_conntrack` table! A hotplug hook must explicitly flush stale conntrack entries on failback so traffic returns to fibre immediately.
- **Cost & Policy Awareness:** While on LTE backup, a firewall rule blocks the `guest` zone from forwarding out of `usb0` (preserving metered cellular data), and the telephony daemon (`mobiled` / `trunkd`) refuses non-emergency outgoing voice calls so a CSFB (Circuit-Switched Fallback) voice call doesn't tear down the backup LTE data session. (With VoLTE the call stays on LTE and the data session can survive it. Which of the two you get depends on the SIM, the modem and the network, so measure it before you fix the policy.)
- **Why Strict `rp_filter` Breaks Multi-WAN:** Strict Reverse Path Filtering (`net.ipv4.conf.all.rp_filter=1`) drops packets arriving on an interface that isn't the current best route back to the source. In dual-WAN setups (where LTE health checks or returning packets arrive on the secondary metric-20 link), strict `rp_filter` silently drops valid traffic; loose mode (`rp_filter=2`) is required.

### Case Study 2.3: The Watchdog That Exited Without a Word
A phone call on the SIM ended the modem's data session. The backup link stayed dead for **18 hours**, with a watchdog running every five minutes the whole time. Had the fibre failed in those hours, the site would have gone offline.

**Root Cause:** the parent interface (`wwan`) still reported `"up": true`. Only its child, the DHCP interface that carries the IPv4 address (`wwan_4`), was gone. The watchdog took the "link is up" branch, looked for the child's network device to ping through, found none, and ran `[ -n "$dev" ] || exit 0`. The author had written that line for a harmless start-up moment. It turned the exact failure the watchdog existed for into a **silent success**.

**Fix:** "up, but without an address" counts as a failure. Two in a row trigger a new dial, and twelve in a row (one hour) hand over to a stronger remedy: restarting the modem, with a daily limit so that a fault the restart can't cure doesn't cause an endless loop.

**Engineering Lessons:** in a health check, "I couldn't measure" must never share an exit path with "healthy". Test data flow, not interface flags. And give every automatic remedy a next step *and* a limit.

---

## 3. Threat Modeling a Dual-SoC Cellular Router

A rigorous threat model asks: *Who can reach which attack surfaces, and what happens if one layer fails?*

### Surface 1: The WAN & Carrier-Grade NAT (CGNAT) Myth
Many home administrators assume that being behind ISP CGNAT (`100.64.0.0/10`) makes a router "unreachable." In reality, **CGNAT only hides you from the public internet—not from compromised subscribers sharing the same carrier network**. Live telemetry from the reference router recorded **~45,000 rejected WAN packets in 12 hours** (~1 packet/sec) originating from carrier-side peers.

### Surface 2: Defense-in-Depth for Control Services
If a service listens on `0.0.0.0` (all interfaces) and relies *solely* on the WAN firewall to block outside access, a single misconfiguration (e.g., an accidental port forward or an uplink placed in the wrong zone) exposes root control.
- **Hardening Rule:** Bind SSH (`dropbear`) explicitly to the LAN interface and enforce public-key authentication (`PasswordAuth off`, `RootPasswordAuth off`). Bind Asterisk ARI/HTTP strictly to `127.0.0.1` and enforce `restrict_locally` in the `nginx` reverse proxy.

### Case Study 2.1: The Vendor Modem's Exposed "Userdebug" Backdoors
Auditing the internal UNISOC LTE modem SoC revealed that it shipped with a **vendor `userdebug` build** containing:
1. `root` account with an **empty password** on a read-only UBIFS rootfs.
2. `sshd` listening on `0.0.0.0:22` and `:::22` with `PermitRootLogin yes` and `PermitEmptyPasswords yes`.
3. `adbd` listening on TCP `0.0.0.0:5555` (an unauthenticated root shell).
4. `engpc` (vendor engineering daemon, associated with command-injection CVEs in sister chipsets) listening on TCP `10056`/`10057`.
5. **Zero firewall rules** (`iptables`/`ip6tables` default `ACCEPT`) and `ip_forward=1`.

Whenever the modem held a carrier IPv4 or global IPv6 address, those root shells were potentially reachable from the carrier network!

**Mitigation Architecture:** Because the modem's `/` is read-only UBIFS, the router deploys a hardening script over USB ADB triggered by a Linux USB hotplug event (`/etc/hotplug.d/usb/40-modem-harden`). The script drops all new TCP connections on non-loopback interfaces (IPv4 & IPv6, except USB DNS port 53) and stops `sshd` and `engpc` in RAM, while leaving `adb` over USB intact.

---

## 4. Toll-Fraud Isolation in Telephony Systems

Any system bridged to a cellular SIM card has a **direct financial attack surface**: an attacker who compromises a SIP extension, a web API, or an IVR menu can dial international premium-rate numbers and drain carrier credit within minutes.

### Defense-in-Depth Against Toll Fraud
1. **Dual-Enforcement Dial Classification:** Both `trunkd` (Asterisk side) and `mobiled` (modem side) independently parse and classify every dialed number. Only explicitly allow-listed local formats (e.g., `0[1-9]XXXXXXXX`) and configured emergency numbers are permitted; international prefixes (`00…`, non-local `+CC`) are unconditionally rejected (`REFUSED rule`) even if one daemon is bypassed.
2. **Strict Direct-Dial Allow-List & Context Isolation:** When an allow-listed family mobile calls the SIM, the trunk answers and accepts DTMF digits to ring an internal extension. To prevent **hairpinning / toll fraud** (a caller dialing an external number back out through the PBX), `trunkd` only ever originates calls to strictly validated internal targets (`Local/ring@slic-in/n`, `PJSIP/2XX`, or `Local/8XX@house-local/n`). Any unrecognized digit sequence falls back to ringing the house phone—never to an outbound trunk context.
3. **SMS API Guardrails:** Automated SMS sending requires bearer tokens, destination allow-lists, and per-day rate caps.

---

## 5. Local Trust Boundaries & Systems Security Pitfalls

Even inside a single Linux host, boundaries between processes (`root`, `asterisk`, `rpcd`, unprivileged users) must be engineered carefully.

### 5.1 Loopback TCP (`127.0.0.1`) vs. UNIX Domain Sockets (`AF_UNIX`)
In the reference design, `mobiled` (`127.0.0.1:4581`), `trunkd` (`127.0.0.1:4582`), and `modemaudio` (`127.0.0.1:4580`) communicate over loopback TCP (partly because `adb forward` and Asterisk's ARI/AudioSocket speak TCP natively).
- **Trade-off:** Loopback TCP has **no filesystem permission bits** (`chmod 0660`) and **no kernel peer-credential passing (`SO_PEERCRED`)**. Any local process on the router can connect to `127.0.0.1:4581`.
- **When to prefer `AF_UNIX`:** For purely local IPC between daemons on the same host, UNIX domain sockets inside a `0750` directory (e.g., `/run/mobiletrunk/edge.sock`) enforce kernel-level UID/GID access control without network port collisions.

### 5.2 Symlink & TOCTOU Races in `/tmp`
`/tmp` is world-writable (`1777`, sticky bit set). A classic privilege-escalation bug occurs when a `root` daemon opens a predictable path in `/tmp` (like `/tmp/mobile-call` or `/tmp/app.pid`) using `fopen(path, "w")`:
- **Attack:** A local unprivileged user pre-creates a symlink `/tmp/mobile-call -> /etc/shadow`. When the `root` daemon runs `fopen("/tmp/mobile-call", "w")`, the kernel follows the symlink and truncates `/etc/shadow`!
- **Remediation:**
  1. Place runtime flags and PID files in a `root`-owned `0755` or `0700` directory under `/run/<daemon>/`, never directly in `/tmp`.
  2. When opening files in shared directories, use `open(path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600)` and check `fstat()` on the resulting file descriptor (preventing Time-of-Check to Time-of-Use races).

### 5.3 Constant-Time Authentication Comparison
When verifying API bearer tokens or WebSocket secrets in C, using standard `strcmp()` or `memcmp()` leaks secret bytes via a **timing side channel**: `strcmp()` returns immediately on the first mismatched byte, allowing an attacker to measure response-time deltas and recover a token byte-by-byte.

```c
/* Constant-time byte comparison: always examines every byte. */
int ct_memeq(const uint8_t *a, const uint8_t *b, size_t n) {
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) {
        diff |= a[i] ^ b[i];
    }
    return diff == 0;
}
```

### Case Study 2.2: The `umask 077` Silent Outage
While testing a LuCI web UI action that regenerates Asterisk's SIP accounts file, all SIP phones suddenly lost registration for 4 minutes.

**Root Cause:** LuCI executes backend scripts via `rpcd`, which runs with a restrictive `umask 077`. The regenerated `pjsip_accounts.conf` was created with mode `0600 root:root`. Asterisk runs as the unprivileged `asterisk` user, could not read the file, and Asterisk's `#tryinclude` directive **silently skipped** the unreadable file—erasing every SIP account on reload!  
**Lesson:** Provisioning scripts must explicitly set ownership and permissions (`chmod 0640` / `chgrp asterisk`) atomically before moving a config file into place (`rename()`), and must validate that the target daemon can read the file before reloading.

---

## 6. Discussion Questions

1. **Idempotent Automation:** Why does `router_fw_provision.sh` refuse to run if `uci changes` is non-empty, and why does it run `fw4 check` and `nginx -t` before reloading services? What happens if a provisioning script reloads SSH *before* verifying that an `authorized_keys` file exists?
2. **CGNAT vs. IPv6:** How does the threat model of a home router change if the ISP enables native global IPv6 (`2001:db8::/56`) in addition to IPv4 CGNAT?
3. **Timing Attacks on Embedded CPUs:** Are timing attacks against `strcmp()` practical over a local Wi-Fi LAN against a 880 MHz MIPS router? Why should engineers still default to constant-time comparison unconditionally?
4. **Conntrack & Failover:** Trace what happens to an active UDP SIP registration when the primary PPPoE link drops, fails over to LTE, and then fails back to PPPoE 60 seconds later if `nf_conntrack` is *not* flushed.

---

## 7. Further Reading

- **RFC 6598:** *IANA-Reserved IPv4 Prefix for Shared Address Space (CGNAT `100.64.0.0/10`)*.
- **RFC 8290 / CAKE:** Jonathan Morton et al., *The Flow Queue CoDel / CAKE Packet Scheduler*.
- **UNIX Security:** Michael Kerrisk, *The Linux Programming Interface*, Chapters 15 (File Attributes), 18 (Directories and Links — `O_NOFOLLOW`), and 57 (UNIX Domain Sockets — `SO_PEERCRED`).
- **Cryptographic Engineering:** Jean-Philippe Aumasson, *Serious Cryptography*, Chapter 3 (Timing Attacks and Constant-Time Programming).
