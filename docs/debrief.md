# ZLT S12 Pro — Debrief

> Network operators are called Carrier A, B and C here. Their network codes (001-xx) and access
> point names (`carrierapn` and the like) are placeholders: use your own operator's.

*Written 2026-09-26 end-of-day, updated 2026-10-02, 2026-10-11 and 2026-12-22. A from-the-beginning
briefing for someone (including a future session) who needs the whole picture
fast. Pointers go to the numbered docs; this file tells the story.*

## The mission, and how it grew

The box is a TOZED ZLT S12 PRO router with a built-in UNISOC SL8563 LTE
modem. When we started, the modem was a dumb USB peripheral and the
router was full. Every expansion since then followed from one constraint:
**16 MB router flash, 90% full, and a modem with spare NAND, RAM, and a
root shell that nobody was using.**

Scope grew in seven phases, each documented in its own doc:

1. **Inventory** — what both boxes actually are (docs 01–02).
2. **Package storage design** — how to use the modem's spare space
   (docs 03–05).
3. **Firmware dump** — brick insurance (doc 06).
4. **Voice/SMS audit** — what the SIM and the RJ11 port can do (doc 07).
5. **WWAN data link** — internet from the modem, done properly (doc 08).
6. **RJ11 phone port revived** — the jack's SLIC chip turned out to hang off
   the router, not the modem; two small kernel modules and Microsemi's API in
   userspace make it ring, give dial tone, play audio and send caller ID
   (docs 09, 10).
7. **Home PBX** — Asterisk on the router, LAN-only, with the phone as
   extension 100, SIP accounts for LAN devices and an AudioSocket hook for
   apps and AI agents (doc 11).

It kept growing after that: SMS, a firewall check-up, a rebuild runbook, web
pages for the phone, LTE failover, IoT and guest Wi-Fi, the SIM as a phone
line, and a modem that repairs itself. The README's timeline has the full
list.

## Where it stands (2026-12-22)

The sections below were written in October and are kept as history. These are
the points where they no longer match the router:

| Topic | October | Now |
|---|---|---|
| SIM and network | Carrier B, 2G (EDGE) | **Carrier A, LTE since 2026-12-20**: 1–8 Mbit/s down (doc 23 §7) |
| Why LTE works now | thought to need another SIM *or* antenna work | The SIM is Carrier A's. On 2026-12-08 the LTE network it found still refused it (doc 18 §2d); since a radio reset on 2026-12-20 it's accepted. Why isn't known |
| APN | `carrierbapn` | `carrierapn`; the router puts it right after every modem restart |
| ModemManager | always on ("hybrid") | **off**. By December it had the modem in state `failed`, and it probed the SMS port |
| Route costs | fibre 10, modem 50 | fibre 10, LTE **20**, plus a watchdog and a failback hook (doc 18) |
| Calls over the SIM | untried | the SIM is a line of the house phone system (doc 22); calls run over LTE |
| SMS | untried, then smstools3 | survives modem restarts (doc 23) |
| A stuck modem | restart it by hand | `modem-restart`, by hand or by itself, at most 3 a day (doc 23) |
| `AT+SPLBAND=1,0,128,0,0,0` | "maybe a band mask" | it was one: it locks the modem to band 40 (doc 23 §7) |

## The two machines, in one paragraph each

**Router**: MT7621, OpenWrt 25.12.5 (25.12.6 since the late-October reset,
see below; apk, no opkg), 16 MB flash with a
3.6 MB overlay that's 90% full, 121 MB tmpfs, 248 MB RAM. Primary WAN is
PPPoE over ISP fibre (VLAN 20). Runs adbd at boot so we can reach the
modem. Busybox is old: nc can't listen, no timeout command.

**Modem**: quad-core ARM Cortex-A7 (armv7l), kernel 4.4, 39 MB RAM + zram
(OOM killer active — bulk ssh/scp into it dies), 16 MB rootfs **read-only**,
persistent `/mnt/userdata` (rw + exec). SSH as root on :22, adb on :5555.
Boot chain is signed and locked → **we never reflash it**; instead we run
cross-compiled armv7 binaries from `/mnt/userdata`.

**Interconnect** (doc 03/05): adb push 4 MB/s, raw NCM stream 5.9/18.8
MB/s via a management link we built on spare NCM channel `usb2`
(192.168.9.1/30 ↔ 192.168.9.2/30). Rule learned twice: never ssh/scp
bulk into the modem — it OOM-kills sshd.

## What actually works now (all verified live)

- **Root access to both boxes**: router ssh; modem via adb and ssh
  (key-based, persistent), plus the direct NCM management link (not yet
  persisted across reboots).
- **Full 128 MB NAND dump** of the modem on the host, md5-verified
  twice over (doc 06).
- **Modem is carrier-unlocked**: Carrier B SIM tested — NOT simlocked, NOT
  network-locked, NOT band-locked. The Sep 26 "emergency-only" scare was a
  persisted "LTE only" preference meeting Carrier A-only LTE coverage (doc 07).
- **4G question closed (Oct 2)**: forced LTE-only, the only visible network
  is **Carrier A LTE (001-94)**; the Carrier B SIM is refused registration on it
  (cause 15 — national roaming denied). Carrier B LTE is not visible here at
  all; no band mask exists (restored tz.profile `SPLBAND=0,0,0,0,0,0`).
  4G here = Carrier A SIM or antenna repositioning. Nothing left to configure.
  *2026-12-22:* a Carrier A SIM it was, though "nothing left to configure" was
  wrong: SMS on LTE needed `AT+CEMODE=2` (doc 23 §7).
- **Backup internet via the modem, as a hybrid** (doc 08 + Oct 2 update):
  ModemManager runs permanently (LuCI/SIM state, EDGE registered) while
  `wwan` (proto ncm) dials on `/dev/ttyUSB3` — no port collision. usb0 gets
  CGNAT 100.64.2.104/28 and passes traffic (174–600 ms, EDGE).
  **pppoe keeps the default route** at metric 10; usb0 sits at metric 50.
  Failover is plain route-metrics (mwan3 turned out to be **not
  installed** — its config file is an inert leftover); demonstrated live
  once, with a caveat: after a pppoe restart the usb0 default route
  vanished once (bouncing wwan restored it; cause unknown — see open items).
- **Voice readiness** (doc 07): oFono exposes VoiceCallManager (dial/answer
  via dbus), the audio chain up to the CP is wired (CSFB mode), SMS must
  go via AT (`sms_tool`) because oFono has no SMS atom. Untested until we
  place a live call — no SIM in during the audio test window.
- **RJ11 phone port + home PBX** (docs 09–12, 2026-10-08…11): ring with
  caller ID, dial tone, keypad dialling, two-way calls through Asterisk 23
  (LAN-only); dial 601/600/800 from the handset, call 100 to ring it; apps
  on the LAN take calls over AudioSocket (ext 800). Installed as 3 packages,
  survives reboot.
- **SMS gateway + logs on disk** (doc 13, 2026-10-13): smstools3 receives
  SMS into `/root/spool/sms/incoming/` and sends from `outgoing/`, both
  verified with a mobile. The modem's own SMS memory has zero slots, so
  messages live on the SIM. The system log, Asterisk's log and call history
  (CDR) moved from RAM to `/srv/log` on the USB extroot. Reboot test pending.

## The debugging stories worth retelling

**1. Why the modem looked locked when it wasn't (doc 07).** A LTE-only
preference, persisted in the modem's own boot file (`tz.profile`
`AT+SPTESTMODEM=3,254`), met a spot where the only visible LTE network
was Carrier A's — the SIM was Carrier B. National roaming denied →
emergency-only. Switching to auto / GSM made it register home instantly.
The `mode` lives on the modem; writes go via oFono/dbus because the CP
refuses SPTESTMODEM from any other AT channel.

**2. Why `wwan` said "up" with no internet for days (doc 08 §3).** The
router's `ncm` proto script had a latent JSON bug: our leftover
`option mode 'auto'` in uci triggered a lookup of the spreadtrum `modes`
map — which doesn't exist — and the script's `json_select ..` then
popped its cursor to the JSON root, where `connect` reads empty. The dial
command was **silently never sent**. Fix: delete the `mode` option.
The dial itself turns out to be wild: base64-encoded shell command to the
modem (`AT+SPTZCMD` → `connmanctl ndisdial 'AT^NDISDUP="usb0",1,1'`) —
the router asks the modem to dial itself, and the modem runs that string
as root.

**3. The outage I caused (doc 08 §4–5).** When the dial finally worked,
the modem's DHCP installed a default route at metric 0 — same as pppoe —
and displaced the pppoe default. House internet + my own session died.
The operator restored it manually; the durable fix is `wwan.metric=50`
(set **before** any `ifup`; the dynamic DHCP interface inherits it).
Lesson recorded: never bring up a new uplink with metric 0.

**4. The 4G question, answered twice over (Oct 2).** Sep 26's theory was
"maybe a band mask hides Carrier B LTE" (tz.profile had `SPLBAND=1,0,128,0,0,0`,
unreadable live). Oct 2 killed the theory twice: the vendor-restored
tz.profile has **no mask** (`0,0,0,0,0,0`), and a forced LTE-only scan sees
exactly one network — Carrier A LTE (001-94) — which the Carrier B SIM is
forbidden to register on (cause 15). Carrier B LTE simply isn't broadcast
here. The blocker was never config; it's coverage + which SIM you hold.

**5. The route that vanished (Oct 2, unresolved).** After a pppoe restart,
the usb0 default route quietly disappeared: wwan_4 (the dynamic DHCP
interface) kept its IP but netifd's route array for it went empty, so
failover was dead while everything *looked* up. Bouncing wwan restored it.
Root cause unknown — until it's understood, `ip route show default` must be
checked after every pppoe restart. (Same session lesson: test failover with
`ifdown/ifup`, never `ip link down` — the latter once took the house
offline and produced the 8–10 s pings that made the outage look worse
than EDGE.) *Later:* the watchdog now treats a vanished `wwan_4` as a failure
and re-dials (doc 18 §2e). The cause is still unknown.

**6. The port that changed its name (2026-12-17, doc 23).** Someone restarted
the modem, and SMS was dead for 12.5 hours while the alerts blamed the wrong
thing. The SMS program
still held `/dev/ttyUSB4` open when the modem left USB. Linux can't reuse a
name that is still held, so the modem's SMS port came back as `ttyUSB5`. The
program kept talking to a port with nothing behind it. The alerts searched for
the *name* `ttyUSB4`, so they reported the whole modem missing. The fix is
about timing: let go of the port at the **first** sign of departure, which
leaves about 16 s before the modem returns. Waiting for the event that says
"the device is gone" would leave only 7, because it is handled last. Lesson:
a device name is not an identity. Look for the USB ID.

**7. Registered, but only for data (2026-12-20, doc 23 §7).** After a radio
reset the modem joined 4G for the first time. The internet worked, and SMS was
dead. Both answers were true: `CEREG` (data) said registered, `CREG` (voice
and SMS) said emergency calls only. The modem's boot file asked for LTE with
data only. A full restart didn't help, because the file is replayed at every
start. One changed line fixed it. Lesson: "registered" is not one state.

## Decisions locked in

- **Never reflash the modem** — signed boot chain, no vendor key.
- **Bulk data path**: adb push or raw NCM; never ssh/scp into the modem.
- **Package storage**: Entware-style `/opt` in tmpfs + tarball on modem
  userdata, apk `--root` managed; restore over fast NCM (doc 04/05).
- **pppoe is the primary uplink** (metric 10); modem is backup (metric 50;
  20 since 2026-11-18).
  Failover = plain route metrics; **no mwan3** (package not installed).
- ~~**Hybrid modem management**~~ (Oct 2; *ended 2026-12-22, ModemManager is off*): ModemManager runs for LuCI/SIM/SMS;
  the ncm proto owns ttyUSB3 for the data dial. All-MM data is dead — MM
  builds a PPP bearer and this firmware has no PPP server (LCP timeout).
- **tz.profile persistence is fragile**: the file was silently restored to
  a vendor copy between Oct 1–2, wiping the Sep 26 SPTESTMODEM edit.
  Mechanism unknown; don't trust tz.profile edits to survive. *2026-12-22:*
  this matters more now, because SMS on LTE depends on `AT+CEMODE=2` in that
  file. The sign that it's gone is a "not registered" mail (doc 23 §7).
- Docs: README = living status; numbered docs = historical records.
- **Phone port loads late with a crash marker**, never from `/etc/modules.d`:
  the kernel panics on oops, so an early crash would boot-loop the router.
- **PBX stays LAN-only; `voip_br` (ISP VoIP VLAN) stays disabled** until the
  owner decides on the ISP trunk. SIP passwords live only on the router.

## Persisted changes made to the devices (cumulative)

Router (`/etc/config/network`): `wwan` = proto ncm, device `/dev/ttyUSB3`,
apn carrierbapn, pdptype IP, metric 50, delay 5, ifname usb0 (plus inert
`multipath='backup'` leftover); `wwan.mode` deleted (doc 08 §3 bug);
`isp_internet_wan.metric='10'`. Router (other): mwan3 `wwan` section
deleted (config file inert — package not installed);
`/etc/hotplug.d/iface/99-wwan-ping` keepalive script; crontab entry pinging
the usb0 gateway every minute (hardcoded IP — fragile). Modem
(`/mnt/userdata`): `tools/modem_send.py`; tz.profile Sep 26 edit was
**wiped by the silent vendor restore** (file now `SPTESTMODEM=3,254`,
`SPLBAND=0,0,0,0,0,0`). Runtime-only (resets on reboot): TechnologyPreference
"GSM only" (dbus flip), ModemManager running, usb2 link needs manual setup.
Untouched by design: modem rootfs, ril.ini, firewall.

Router, phone port and PBX (Oct 8–11): packages `slic-fxs`,
`kmod-slic-spi-cs1`, `kmod-mt7621-pcm-raw` (service `S99slic`,
`/etc/config/slic`); 32 `asterisk*` packages from the telephony feed,
Asterisk enabled; `/etc/asterisk/{pjsip,extensions,rtp}.conf` from
`slic-asterisk-setup` (stock copies kept as `*.stock`/`*.bak-*`), generated
`pjsip_secrets.conf`; stock `/etc/asterisk` backed up in `/root/backups/`.

Router, SMS and logs (Oct 13, doc 13): packages `smstools3`, `sms-tool`,
`asterisk-cdr-csv`, `zoneinfo-asia` (+`zoneinfo-core`); `/etc/smsd.conf`
(spool `/root/spool/sms`, `init2` = SIM storage + store-and-notify);
`system.@system[0].log_file=/srv/log/messages`, `log_size=1024`;
`asterisk.conf` `[directories]` made live with `astlogdir => /srv/log/asterisk`;
`cdr.conf` `usegmtime=no`. Originals in `/root/backups/persist-20261013/`.

Router, after the factory reset and the move to 25.12.6 (late Oct; PBX
rebuilt 2026-11-05, doc 12 §8.1): the LuCI backup restored only package
config files, so **anything above that isn't one may be gone. Only the
PBX, SMS and log items were re-checked.** The 2026-11-05 changes:
`/etc/asterisk` mode 700 → 755; the setup's Asterisk packages plus
`asterisk-chan-rtp`, `asterisk-app-stasis`, `asterisk-cdr-csv`,
`zoneinfo-asia`; `/srv/log/asterisk{,/cdr-csv}` (asterisk:asterisk 750);
accounts 201–205 regenerated; `extensions_local.conf` rewritten (ARI app
routes); `/etc/sysupgrade.conf` now lists `pjsip_accounts.conf`,
`pjsip_secrets.conf`, `pjsip_local.conf`, `extensions_local.conf`,
`/etc/smsd.conf`. Pre-change copy of `/etc/asterisk` in
`/root/backups/asterisk-recovery-20261105/`.

Router, 2026-11-17 (doc 15 §4): `apk del` of 13 unused Asterisk packages
(phoneprov ×2, `app-sms`, `format-g719/g723/g726/g729/h263/h264`,
`func-base64`, `func-talkdetect`, `app-authenticate`, `res-clialiases`), then
an Asterisk restart. The previous `world` and installed list are in
`/root/backups/apk-prune-20261117-121544/`. Nothing else was changed.
`router_fw_provision.sh` has still not been applied.

Router and modem, December: the mobile line (package `mobiletrunk`, doc 22),
modem recovery (`/usr/sbin/modem-restart`, a USB hook, a cron line, doc 23),
ModemManager off, `network.wwan.apn=carrierapn`, `sqm.lte` 20000/10000, quieter
smsd and cron logging (doc 23 §6). On the modem: the guard (doc 02) and
`AT+CEMODE=2` in `tz.profile` (backup `tz.profile.bak-20261220` beside it).

## Open items, in priority order

1. **usb0 route-vanish** (Oct 2 regression; *handled since 2026-12-13: the
   watchdog re-dials when it happens, cause unknown*): after a pppoe restart, wwan_4's
   default route disappears (IP stays, netifd route array empties).
   Reproduce cleanly with `ifdown/ifup isp_internet_wan`, find the cause,
   then make the keepalive gateway-agnostic (it hardcodes the DHCP
   gateway). Until then: check `ip route show default` after every pppoe
   restart. *2026-11-18:* wwan had `defaultroute '0'`, metric 20, and
   mwan3 wasn't running, so there was no failover at all (doc 17 §8). The
   owner decided LTE must take over. Now `defaultroute 1` at cost 20, plus a
   failback hook. A simulated 60 s cut: over in 8 s, back 8 s after, and
   LTE's route survived, so the route vanish didn't recur in that cycle
   (doc 18). `router_lte_failover.sh status` warns if it ever does.
1a. **Modem ports** (done 2026-11-18, doc 17): the LTE dial is on `ttyUSB3`
   and smsd on `ttyUSB4` with registration reports off. SMS receive
   re-tested after the move. ~~Still open: a reboot~~: rebooted since
   (last on 2026-12-18), and the port map held.
1b. **A sent text can cut the LTE session** (2 of 6 texts on 2026-12-22). A
   hook now re-dials 20 s later instead of after 5-10 minutes (doc 18 §2f).
   Healed a faked drop in 33 s; not seen on a real one yet.
2. ~~**4G direction**~~: settled. Carrier A SIM on Carrier A LTE since 2026-12-20
   (doc 23 §7). What limits the speed is interference between Carrier A's own
   towers and the busy hours, so another place in the house or a directional
   antenna could still help.
3. **Voice/SMS exercise**: SMS round trip done 2026-10-13 with smstools3
   (doc 13); reboot test of the SMS/log paths passed after 2026-10-14. (The RJ11 handset
   now works through the router's own SLIC and Asterisk, docs 09–11.)
   *Voice done 2026-12-17:* calls over the SIM, both ways (doc 22).
3a. **PBX follow-ups** (doc 11 §11): echo cancellation for apps, the
   Sri Lanka bell cadence, ISP SIP trunk (deferred).
4. **Router hygiene**: luci-theme-bootstrap (1.5 MB = 45% of overlay),
   `*.bak-*` files, `.apk-new` orphans. The duplicate `wwan` entries in the
   firewall zone come from a stock board script at every boot (doc 14 §3);
   `router_fw_provision.sh` cleans them up and adds a boot guard, but that
   has not been applied live yet (doc 14 §7).
4a. **Firewall** (doc 14): audit 0 FAIL / 8 WARN on 2026-11-15. Apply the
   provisioning (SSH key-only + LAN-only, ARI site LAN-only, drop the IPsec
   passthrough), then reboot once to check the guard. *2026-12-22:* SSH is
   already key-only and LAN-only; audit 0 FAIL / 6 WARN. The rest is open.
4b. **Rebuild runbook** (doc 15): every script is tested on its own; run
   the whole sequence once for real, and take a fresh LuCI backup.
   (`slic-fxs` r7 is installed since 2026-11-17.)
4c. **LuCI phone pages** (doc 16): installed (Status, Accounts, Phone
   line); backends, Save & Apply and account operations tested on the
   router. Look at all three tabs in a browser, Save & Apply one change,
   add and remove an extension.
5. **Persist the usb2 management link** (uci on router + adb-side modem
   setup at boot).
6. **Cross-toolchain** (armv7, static musl or glibc ≥ 2.27) → tiny static
   httpd on the modem → `/opt` scheme with fast NCM restore.
7. **tz.profile restore mechanism** — unknown what restores it; matters
   for any future persisted-RAT strategy, and since 2026-12-20 for SMS on LTE.

## Dead ends (don't revisit)

USB mass storage (gadget lacks f_mass_storage), NFS/9p/CIFS/sshfs (no
kernel support / no sftp-server), ext4 loop images (no ext4 in kernel),
ISP VoIP VLAN 10 (no DHCP offer — needs ISP provisioning), SMS via oFono
(no MessageManager atom), SPTESTMODEM writes from the router AT channel
(CP-refused; dbus only), **all-ModemManager data** (MM builds a PPP
bearer; firmware has no PPP server — LCP timeout after 30 s), **band-mask
hunting** (Oct 2: no mask exists; the LTE blocker is coverage + SIM.
*2026-12-22:* locking a band doesn't make LTE faster either, doc 23 §7),
**Carrier B 4G at this location** (LTE-only scan sees Carrier A 001-94 only;
Carrier B SIM roaming-denied there — needs Carrier A SIM or antenna),
**`carrierapn` in the modem's `tz.profile`** (ignored at the join; the router
rejoins instead, doc 23 §7), **`AT+CFUN=1,1` as a modem restart** (it only
resets the radio).

## Artifacts

- `docs/` — this knowledge base (01–15 + README + this file)
- `fxs/` — phone port and PBX: kernel modules, `slicctl` daemon,
  packages, Asterisk templates, tools
- `scripts/` — modem_send.py, router_dump_mtd.sh, modem_bench.py,
  router_fw_audit.sh, router_fw_provision.sh (doc 14), router_extroot.sh,
  router_packages.sh + router-packages.txt (doc 15)
- `modem-fw-dump/` — mtd0–7 images + md5s (+ ofonod.bin strings
  copy, tz.profile backup)
