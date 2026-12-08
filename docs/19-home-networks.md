# 19 — Three home networks: yours, IoT and guest

Built and checked live on 2026-12-08 (OpenWrt 25.12.6, firewall4). Script:
[`scripts/router_networks.sh`](../scripts/router_networks.sh) (`status`
read-only, `apply`). Design and reasoning:
`docs/superpowers/specs/2026-12-07-three-networks-design.md`.

**Tests with a real device (a phone joining each network) are still pending**;
§8 lists every row. Everything else here was checked from the router and from
a PC.

## TL;DR

The house now has three Wi-Fi networks that can't see each other. Your own
network is unchanged. Two new ones were added, each in its own firewall zone
with its own address range:

| | Yours (LAN) | IoT | Guest |
|---|---|---|---|
| Wi-Fi name | the existing one | `Home_Things` | `Home_Guest` |
| Bands | unchanged | **2.4 GHz only** | 2.4 and 5 GHz |
| Security | unchanged | WPA2 (CCMP) | WPA3/WPA2 mixed (`sae-mixed`), one password for both bands |
| Router address | `192.168.1.254` | `192.168.20.254` | `192.168.30.254` |
| Addresses handed out | unchanged | `.100`–`.249` | `.100`–`.249` |
| DHCP lease | unchanged | 12 h | 2 h |
| Devices can see each other | yes | **no** (client isolation) | **no** (client isolation) |
| Internet | full | yes, capped at **5 Mbit/s down, 2 up** | yes, capped at **30 Mbit/s down, 10 up per network, shared fairly between guests**; **off while the house runs on LTE** |
| Can reach your devices | yes | **no** | **no** |
| Can your devices reach it? | yes, into IoT only (§1) | n/a | no |

The passwords were generated on the router and are not written in any
document. Read them in LuCI → Network → Wireless (edit the SSID, Wireless
Security tab; the key is masked, click the reveal button next to it).
Guests need the guest password only. `Home_Guest` is two rows in that list
(2.4 and 5 GHz): to change the password, change **both** rows, or change the
2.4 GHz row and run `apply` (it copies the 2.4 GHz key to 5 GHz when the two
differ; if only the 5 GHz row has a key, it copies that one to 2.4 GHz).

What you can do without a terminal today: read the passwords, see per-device
usage (§6), and flip the IoT internet kill switch (§5), all in LuCI. Changing
the speed caps, or rebuilding the networks after a reset, needs one command
over SSH (§4, §7).

---

## 1. Who can reach what

Each network is a firewall zone. The rule that matters is the default: a zone
whose input and forward policies are `REJECT` can talk to nothing unless a
rule or forwarding opens a door.

| From ↓ / to → | The router itself | The internet (fibre) | The internet (LTE) | Your LAN | IoT | Guest |
|---|---|---|---|---|---|---|
| **LAN (yours)** | yes | yes | yes | n/a | **yes** | no |
| **IoT** | DHCP and DNS only | yes (unless the kill switch is on) | yes | no | n/a | no |
| **Guest** | DHCP and DNS only | yes | **no** | no | no | n/a |

Three forwardings exist, and only three: `iot → wan`, `guest → wan`, and
`lan → iot`. The last one is a one-way door: your devices (and later Home
Assistant) can open connections to a plug or light, but the plug can't open
one back to you. Replies to your connections come back through connection
tracking, not through a rule of their own. `guest → lan`, `guest → iot` and
`iot → lan` don't exist; the audit script (doc 14) fails if anyone adds one
later in LuCI.

Two controls inside each zone:

- **Client isolation** at the Wi-Fi level: devices on the same SSID can't talk
  to each other, so a hacked plug can't reach the plug next to it. (It also
  means a phone on `Home_Things` can't cast to a TV on the same network;
  see §7.)
- **Only DHCP and DNS reach the router.** SSH, LuCI and the PBX (SIP) are
  closed to both zones.

Verified from the router: `nft list chain inet fw4 forward_guest` shows the
DoT block, then the LTE block, then the accept-to-wan jump, in that order.

## 2. DNS: what the new networks use, and a leak that turned out bigger

Both zones are told to ask the router (DHCP option, plus a redirect that
catches a device with a hard-coded resolver such as `8.8.8.8` and sends the
query to the router instead). DNS-over-TLS (port 853) is rejected, so a phone
with "Private DNS" set can't bypass the router; it falls back to ordinary DNS,
which the redirect then catches. DNS-over-HTTPS from an app can't be stopped
this way (doc 14 §6).

**The finding.** The design assumed the router already sent DNS privately, via
`https-dns-proxy` (Cloudflare and Quad9 over HTTPS) with one stray `8.8.8.8`
leaking some queries. That was wrong. Building this exposed that
**`https-dns-proxy` was not installed at all**: the 2026-11-05 factory reset
wiped it, and only its old config file (from 2026-10-08) came back with the
backup. `dnsmasq` runs with `noresolv`, so its only working upstream was
`8.8.8.8`: **every DNS query from the whole house left in plain text to
Google, from 2026-11-05 until 2026-12-08.** Docs 01 and 18 and the spec said
otherwise; they are corrected (dated notes). Inferred, not proven: the
package was gone after the reset (the 2026-11-17 package list lacks it, and
only configs from 2026-10-08 survived), and the plain-text window starts at
the reset; no log from 2026-11-05 was available to confirm it.

What this cost to learn: the first attempt to remove `8.8.8.8` (before any DoH
existed) took DNS down for about a minute until it was put back.

What was done on 2026-12-08:

1. Installed `https-dns-proxy` and `luci-app-https-dns-proxy`; both are now in
   `router-packages.txt`, so a rebuild restores them (doc 15).
2. Kept the old config: `security.cloudflare-dns.com` on `127.0.0.1#5053` and
   `dns.quad9.net` on `127.0.0.1#5054` (both filter known malware). apk wrote
   its own defaults next to it as `/etc/config/https-dns-proxy.apk-new`;
   those were not used, and the file is harmless.
3. `apply` removed `8.8.8.8` only after checking DoH really answers. The guard
   (`doh_ready`) needs the proxy process, a listener on at least one of the ports
   505x, and a `127.0.0.1#505x` upstream in dnsmasq's uci and live config. After removal it looks up a
   name up to 10 times; if that fails it puts `8.8.8.8` back and fails
   loudly. The removal passed on the first try.

Result: dnsmasq now has exactly `127.0.0.1#5053` and `127.0.0.1#5054` as
upstreams. The proxy's own bootstrap servers (1.1.1.2, 9.9.9.9 and friends)
are how it finds the DoH hosts the first time, so it doesn't depend on
`8.8.8.8`.

Counterintuitive: DNS privacy applies only to **names leaving the house**.
Guests and IoT devices can still *look up* your `.lan` names through the
shared dnsmasq (they can't reach those devices). Both new pools hand out the
short domain `lan` instead of your private domain name (DHCP option 15), so
visitors' devices don't learn it.

## 3. How the networks are built

One script, one command, safe to re-run:

```sh
/usr/bin/ssh root@<router> sh -s < scripts/router_networks.sh                   # status: read-only check
scp scripts/router_networks.sh root@<router>:/tmp/
/usr/bin/ssh root@<router> 'setsid sh /tmp/router_networks.sh apply > /tmp/networks-apply.log 2>&1 < /dev/null &'
```

**Why detached.** `apply` ends with a Wi-Fi reload, which drops every SSID for
a few seconds. If you run it over a Wi-Fi connection, the SSH session dies
mid-run and a half-finished apply is worse than none. Detached, it finishes
without you; read `/tmp/networks-apply.log` afterwards. From a cabled PC you
can run it directly.

What `apply` does, in order:

| Step | What | Safety |
|---|---|---|
| guard | refuses if `uci changes` is not empty | After a reboot, the boot-time `board.d` script leaves staged changes (doc 14 §3); committing them by accident would bake the duplicate `wwan` into the firewall. Check what is staged with `uci changes`. For the known boot-time line `firewall.@zone[1].network+='wwan'` follow doc 14 §3: revert only if `wwan` is already committed in the wan zone, otherwise commit it; on a reset without a backup that line is the only thing that puts LTE into the WAN zone, so never run a blanket `uci revert firewall`. |
| packages | needs `sqm-scripts`, `kmod-sched-cake`, `kmod-ifb` | stops before touching anything if one is missing |
| backup | `/root/backups/networks-<time>-<pid>` | mode `700`: it contains Wi-Fi keys |
| networks, Wi-Fi, DHCP | bridges `br-iot` / `br-guest` (empty bridges that exist only to hold Wi-Fi), the three SSIDs, two DHCP pools | named uci sections, so a re-run overwrites instead of duplicating |
| firewall | zones, forwardings, rules, redirects (§1, §2, §5) | copies the existing DNS redirect and DoT-block rules, so a change to those stays in sync. Those two rules are created by doc 14's provisioning script, so on a rebuild run it first (doc 15 step 7); `apply` stops before changing anything if they are missing |
| DNS | removes `8.8.8.8` once DoH answers (§2) | verify and roll back |
| monitoring, SQM | §4, §6 | |
| reloads | only what changed: network, dnsmasq, fw4, sqm, nlbwmon; **Wi-Fi last** | pending-reload markers in `/tmp/router_networks.pending.*` keep a reload owed if a run is interrupted |

Passwords: generated from `/dev/urandom` only when a Wi-Fi section has none
(20 characters for IoT, 12 for guest), never printed, never regenerated. The
two guest bands always carry the same password; `status` warns if they ever
differ.

**What is yours in LuCI and what `apply` enforces.** After the sections
exist, these are yours and `apply` leaves them alone: the **SSID names**,
whether each Wi-Fi network is **switched on or off** (so switching guest
Wi-Fi off between visits sticks; `status` then says "guest Wi-Fi is switched
off", without counting it as a problem), and the **IoT kill switch**.
`status` reports them. These are enforced every run, and a LuCI change is
undone by the next `apply` (and WARNed by `status` until then): network,
radio, mode, encryption, client isolation, a password existing, addresses,
zones, forwardings, rules, caps. The `SSID_*` variables at the top of the
script only name the networks when they are first created.

`status` also looks at the live system, not only the configuration: that fw4
has the iot and guest chains, that dnsmasq answers on `192.168.20.254` and
`192.168.30.254`, that the DoH listeners (127.0.0.1:5053 and :5054) are up,
that `nlbwmon` runs, and that no reload is still owed. A leftover
`/tmp/router_networks.pending.*` file means a reload was committed but not
done; it prints "a reload is owed: re-run apply".

The `udhcpc: no lease, failing` lines in the apply log are harmless: dnsmasq's
start-up probes each DHCP pool for another DHCP server on the wire, and
finding none is the expected result.

## 4. Speed caps (SQM, cake)

Measured from a PC on Wi-Fi on 2026-12-08, to Cloudflare: **about 96 Mbit/s
down and 47 Mbit/s up**. That is a lower bound for the fibre (Wi-Fi, one
stream), but it matches a 100 Mbit/s plan.

| Network | Clients download (cap) | Clients upload (cap) | Fairness |
|---|---|---|---|
| Guest | 30 Mbit/s (30000 kbit/s) | 10 Mbit/s (10000 kbit/s) | shared fairly per guest (`dual-dsthost` / `dual-srchost`) |
| IoT | 5 Mbit/s (5000 kbit/s) | 2 Mbit/s (2000 kbit/s) | per-flow (`triple-isolate`) |

The guest upload cap is `min(10 Mbit/s, 40 % of the measured upload)`: 40 %
of 47 is 19, so 10 won. That leaves your own network at least 60 % of the
upload.

**The units and direction trap.** SQM rates are in **kbit/s**, and SQM thinks
in terms of the uplink. On a bridge that faces the clients, the words flip:
`upload` in the sqm config is the bridge's egress, which is what the clients
**download**; `download` is what they upload. The script's variables are named
by the clients' view (`GUEST_DOWN=30000 GUEST_UP=10000 ...`). Mixing them up
gives a guest network that uploads at 30 and downloads at 10.

To change a cap: edit the four variables at the top of the script (kbit/s, any
value; `status` converts what `tc` prints, so 7500 is fine) and re-run
`apply` (SSH). **Editing in LuCI → Network → SQM QoS also works, but I
haven't verified it keeps the hidden cake options** (`dual-dsthost`/`dual-srchost`
on the guest); LuCI may drop them on save. After a LuCI edit, run `status`
and expect a WARN if they went.

Verified on the router (`tc qdisc show`): `br-guest` cake 30 Mbit
(`dual-dsthost`), `ifb4br-guest` cake 10 Mbit (`dual-srchost`), `br-iot` cake
5 Mbit, `ifb4br-iot` cake 2 Mbit. **Not verified:** how the shaping behaves
with real traffic on it, or what it costs the router's CPU at 30 Mbit/s of
guest traffic. At rest the router showed about 70 % CPU idle.

## 5. LTE behaviour and the IoT kill switch

**Guests are shut off while the house runs on LTE.** LTE has a data
allowance and is slow (doc 18); a guest streaming video over it would starve
you. The rule `Block-Guest-on-LTE` rejects guest traffic that would leave
through the LTE device (`usb0` today). IoT keeps working on LTE.

- *How it works:* fw4 matches the outgoing device (`device` plus `direction
  out`) on a forward rule, with `proto all` so that ICMP doesn't slip out. It
  sits ahead of the accept-to-wan jump (§1).
- *The device name is a moving target.* The rule names `usb0`; `apply` copies
  the name from `ifstatus wwan_4` (the interface that carries LTE's address)
  every time. If the modem re-enumerates as `usb1`, the rule silently stops
  matching until `apply` is re-run; `status` warns about the mismatch. If LTE
  is **down when `apply` runs**, `apply` keeps the old device name (or skips
  creating the rule if it never had one, because a rule without a device would
  block all guest internet) and says so; re-run it once LTE is up. So a
  rebuild during an LTE outage still works.
- **What "blocked" means.** The rule rejects *new* connections over LTE. The
  moment the fibre fails, connections that were riding on the fibre die
  anyway: their source address belonged to the fibre and that route is gone.
  Guests' new connections are then rejected on LTE, so they have no internet
  until the fibre returns.
- **Not tested live:** the cut itself. That is Task 7's "LTE outage" row (§8).

**IoT kill switch.** `Block-IoT-internet` rejects IoT traffic to the internet.
It exists and is **off** (disabled). To use it: LuCI → Network → Firewall →
Traffic Rules → `Block-IoT-internet` → enable, or
`uci set firewall.rule_iot_kill.enabled=1; uci commit firewall; fw4 reload`.
`apply` never flips this switch: it writes `enabled 0` only when it creates
the rule. (LuCI removes the option when you tick the box; that is fine, a rule
without `enabled` is on.)

**It blocks new connections only.** Connections already open keep running
until they close: a smart plug holding one long-lived connection to its
vendor keeps talking after you flip the switch. To cut immediately,
power-cycle the gadget(s), or clear connection tracking with
`echo f > /proc/net/nf_conntrack` (every device in the house reconnects once,
so expect a short hiccup everywhere). Your own devices can still reach the IoT
devices (the one-way door, §1). A gadget that works through the vendor's cloud
will stop answering its app while the switch is on; only gadgets your app
controls over the local network keep working for you.

## 6. Seeing who uses what

`nlbwmon` (per-device traffic counters) now covers `iot` and `guest` as well as
the LAN: LuCI → Services → Bandwidth Monitor. Its database moved from RAM to
`/srv/nlbwmon` on the extroot, so the history **survives a reboot** (the old
RAM location did not; the existing day's file was copied over).

Not yet seen: a row for a real IoT or guest device (no client has joined;
§8).

## 7. Moving your gadgets across: the journey

Smart plugs and lights set up on your main network stay there and keep
working. Moving them to IoT means re-pairing, because each gadget's app
stored the old Wi-Fi name. For each one:

1. Reset the gadget to pairing mode (usually hold its button 5–10 s until it
   blinks). The exact gesture is per vendor.
2. On the phone, join `Home_Things` (password: LuCI → Network → Wireless).
   It is 2.4 GHz only, which is what these gadgets need; many phones
   don't show "2.4 GHz" as a separate choice, so join by name.
3. Open the gadget's app and add the device. While pairing, the gadget and the
   phone must be on the **same** network; that is why the phone sits on
   `Home_Things` for this.
4. Afterwards the phone goes back to your main network. Control then works
   from the LAN via the one-way door (§1) if the app talks to the device
   locally, and from the vendor's cloud otherwise.

If pairing times out, client isolation is the likely cause: many apps finish
setup over the local network, and the phone can't hear the gadget across
isolated clients. Temporarily untick **Isolate Clients** on `Home_Things`
(LuCI → Network → Wireless → Edit on that SSID → Advanced Settings; the label
was checked in this router's LuCI 25 files), Save & Apply, pair, then tick it
again, or run `apply`, which re-enforces isolation. `status` warns while it
is off.

Two things can break: (a) an app that finds devices by broadcast on the local
network (discovery) won't see them across the zones, because broadcasts don't
cross; cloud control and apps with an IP address entry still work. (b) A
phone left on `Home_Things` can't see other devices there (isolation).
Home Assistant, later, will live on your LAN and reach the IoT devices through
the door; mDNS/discovery across networks is a separate job and not built.

## 8. Tests

**Checked from the router and a PC (2026-12-08), with results:**

| Check | Result |
|---|---|
| `status` | 158 checks passed, `OK: three networks in place`, no WARN |
| `status` before building | 36 WARNs, nothing changed |
| Firewall audit (doc 14) | isolation section: zones iot and guest `REJECT`/`REJECT`, no iot>lan, guest>lan or guest>iot forwarding; 0 FAIL |
| Idempotence | a second `apply` changed no config (md5 of `uci export` identical) and reloaded nothing |
| No Wi-Fi blip on re-runs | PC pinged the router every second through every apply and reload test: no lost replies; one 1.6 s gap during the first `apply`, none over about 1.0 s in later runs, including a forced network reload |
| `status` flags a wrong LTE device | committed `usb9` in the rule: WARN printed; restored |
| DNS | after `8.8.8.8` was removed, lookups from the router and from a PC through the router answered; dnsmasq's live config holds only the two DoH ports |
| SQM | the `tc qdisc` lines in §4 |
| Router load | peaked at 0.97 during applies; 0.1–0.6 otherwise |

**Tests with a real device** (the owner's phone; the plan's Task 7). None run
yet:

| # | Test | Result |
|---|---|---|
| 1 | Guest: join `Home_Guest`; internet works; `192.168.1.254` and a LAN device are unreachable; `nslookup example.com 8.8.8.8` is answered by the router (query count rises in the dnsmasq log); DoT (Android "Private DNS" = `dns.google`) falls back or fails; a speed test shows about 30 Mbit/s down | pending |
| 2 | IoT: join `Home_Things` (2.4 GHz); same isolation as guest; a speed test shows about 5 Mbit/s | pending |
| 3 | Two guest phones can't ping each other (client isolation) | pending |
| 4 | From the PC, ping the IoT phone: replies (the one-way door). From the IoT phone, ping the PC: no reply | pending |
| 5 | LuCI → Bandwidth Monitor shows the phone under `192.168.30.x` / `192.168.20.x` | pending |
| 6 | LTE outage: phone on Guest, `router_lte_failover.sh test 60`: guest loses internet during the cut and regains it after; the IoT phone keeps internet throughout | **guest block passed** (2026-12-08 19:29, two phones on Guest): the `Block-Guest-on-LTE` counter rose from 0 to 176 rejected packets while on LTE. The internet came back after the cut. The first run at 19:15 was inconclusive because LTE carried no data at all (doc 18 §2c). **DNS over LTE failed for everyone** (doc 18 §2c, open). There was no IoT phone, so the IoT half was not tested |
| 7 | Kill switch: enable `Block-IoT-internet`: the IoT phone loses *new* connections, the PC can still reach it; a long-running flow started before the switch keeps going until power-cycle or `echo f > /proc/net/nf_conntrack`; disable again | pending |
| 8 | Re-pair one real gadget on `Home_Things`; if pairing times out, untick Isolate Clients (§7) | pending |
| 9 | PC pings a guest phone: no reply (LAN to guest is closed) | pending |

## 9. Limits and open items

- **No reboot test.** The owner asked that the router not be rebooted, so
  nothing here has been shown to survive one. The services are enabled for
  boot; after the next reboot run `status`, and check that LuCI shows no
  unsaved changes (the `board.d` trap, doc 14 §3).
- **Shaping under real load is unmeasured** (§4).
- **Guests can look up `.lan` names** (not reach them); a second dnsmasq would
  close that; judged not worth it.
- **IPv4 only.** The fibre runs without IPv6 and so do the new networks; the
  zones' rules don't mention IPv6.
- **LuCI may drop the hidden cake options** when the SQM page is saved
  (unverified, §4).
- **DoH from apps** can't be blocked here (doc 14 §6).
- **Package-list drift, settled: dropped.** `luci-app-email`,
  `luci-app-statistics` and `luci-theme-footstrap` were in the 2026-11-17
  package list but were no longer installed by 2026-12-08 (collectd too).
  The owner chose to drop them on 2026-12-08, so `router-packages.txt` omits
  them on purpose and a rebuild won't bring them back. nlbwmon (§6) covers
  per-device traffic.
- **The wan zone is wider than "the internet".** `iot → wan` and `guest → wan`
  cover every network in the wan zone, including the ISP service VLANs
  (`slt_voip_wan`, `slt_iptv_wan`) and `wwan2`. Latent today (no offer on VLAN
  10, no device on `wwan2`); if SLT ever provisions them, add block rules for
  them.
- `/etc/config/https-dns-proxy.apk-new` is a leftover default config; delete
  it if you like. The kept config still names the old `lan_int`
  interface; inert because `force_dns` is off.

## How obtained

2026-12-07 to 2026-12-08, from the repo and the router over SSH:
- `router_networks.sh status` and `apply` (detached), logs in
  `/tmp/networks-apply.log`; `uci export | md5sum` before and after (never
  printed; the export contains Wi-Fi keys).
- `ifstatus`, `iw dev`, `nft list chain inet fw4 forward_guest`,
  `tc qdisc show dev br-guest|ifb4br-guest|br-iot|ifb4br-iot`,
  `/var/etc/dnsmasq.conf.*`, `logread -e https-dns-proxy`, `nlbw -c show`.
- `/etc/init.d/https-dns-proxy` and the process list, which showed the proxy
  was not installed; `/etc/config/https-dns-proxy` and its `.apk-new`.
- Speeds from the PC: a 50 MB POST to `speed.cloudflare.com/__up` (47.3 and
  47.8 Mbit/s) and a 25 MB GET (96.2 and 95.9 Mbit/s). A 100 MB GET is
  rejected by that endpoint, so the first download attempt was meaningless.
- `ping -D -i 1 192.168.1.254` from the PC during each apply.
- `apk update` and `apk add` (11 packages, official feed, signed); a pre-change
  config backup was taken first.
- Verified vs assumed: the numbers, rules and `tc` output above were read from
  the router; the LTE-down paths in `apply`, the DoH-removal failure path and
  the LuCI SQM behaviour are from reading the code or are untested.
