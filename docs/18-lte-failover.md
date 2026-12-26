# 18 — LTE takes over when the fibre goes, and hands back when it returns

> Network operators are called Carrier A, B and C here. Their network codes (001-xx) and access
> point names (`carrierapn` and the like) are placeholders: use your own operator's.

Set up and tested live on 2026-11-18. Script:
[`scripts/router_lte_failover.sh`](../scripts/router_lte_failover.sh)
(`status` read-only, `apply`, and `test SECS` for a simulated fibre cut that
removes itself).

## TL;DR

| What | Result (measured from a PC on the LAN, pinging 1.1.1.1 every second) |
|---|---|
| Fibre cut → traffic on LTE | **8 s** without replies, then LTE carries everything |
| On LTE | worked (about 5 of 60 pings lost) but was slow: **130 ms to 9 s**. The modem was on **EDGE (2G)** then (§2d); **on 4G (LTE) since 2026-12-20** |
| Fibre back → traffic on the fibre | **8 s after the cut ended**; the PC missed about 1 s of replies at the switch, then 12–16 ms again |
| Fibre up | LTE carries nothing: its route costs more |
| LTE "up" but dead | happened 2026-12-08 (the carrier dropped the session silently). The watchdog now pings out of LTE every 5 min and re-dials after 2 misses (§2c) |
| LTE "up" with no IPv4 side | happened 2026-12-12: the modem reported a call ending, and the 2G data session ended with it; `wwan_4` vanished, and LTE stayed dead for 18 h because the watchdog exited without checking. Fixed 2026-12-13 (§2e) |

How to check it at any time:

```sh
/usr/bin/ssh root@<router> sh -s < scripts/router_lte_failover.sh          # expect "OK: LTE stands by for the fibre"
/usr/bin/ssh root@<router> 'sh -s -- test 60' < scripts/router_lte_failover.sh   # a 60 s fibre cut, measured
logread -e lte-failover                                                    # on the router: each switch, with its time
```

---

## 1. How it works

There are two default routes, and each has a cost (metric). The kernel
always sends traffic down the cheapest route that exists.

| Route | Device | Cost |
|---|---|---|
| fibre (`isp_internet_wan`, PPPoE) | `pppoe-isp_inter` | 10 |
| LTE (`wwan`; its address lives on `wwan_4`) | `usb0` | 20 |

**The switch happens because the fibre's route disappears:**

1. pppd sends the ISP an LCP echo every second and gives up after 5
   missed replies (OpenWrt's default `keepalive "5 1"`). A fibre cut
   silences those replies.
2. pppd hangs up, and netifd removes the fibre's default route.
3. LTE's route is now the only one, so all traffic takes it. Measured from
   the cut to the first LTE reply: 8 s.
4. netifd keeps re-dialling PPPoE. Once the fibre answers, the cheaper
   route comes back and wins again.

**The one piece of glue is the failback hook,
`/etc/hotplug.d/iface/25-lte-failback`.**
- *Why it's needed:* NAT remembers each connection's outside address.
  Connections opened during the outage carry LTE's address. After failback
  their packets would leave through the fibre with that address, and stall.
- *What it does:* when the fibre comes up, it clears connection tracking
  (`echo f > /proc/net/nf_conntrack`, the same method mwan3 uses), so every
  device re-makes its connections over the fibre at once.
- *The other direction needs nothing:* when the fibre goes, its PPPoE
  device disappears, and the kernel drops the connections tied to it.
- *It also logs both directions* under the tag `lte-failover`.

## 2. What was changed

`apply`, on 2026-11-18 at 23:25. Backups are in
`/root/backups/lte-failover-20261118-232537-5993/` on the router.

| Setting | Before | After |
|---|---|---|
| `network.wwan.defaultroute` | `0` (LTE could never carry traffic) | `1` |
| `network.wwan.metric` | `20` | `20` (checked to be above the fibre's `10`) |
| `/etc/hotplug.d/iface/25-lte-failback` | — | the failback hook |
| `/etc/sysupgrade.conf` | — | lists the hook, so LuCI/sysupgrade backups keep it |

When `defaultroute` became `0` isn't recorded. On 2026-10-02 LTE was a
metric-50 backup (doc 08); by 2026-11-17 it had `defaultroute 0`, metric 20,
and no failover at all (doc 17 §8).

## 2b. Update 2026-12-07: LTE didn't survive a reboot (fixed)

**What happened.** The router rebooted around 12:15. The boot dial read a
leftover `+CRING:` line (an incoming-call ring report) on the dial port as
the modem's maker, failed "Unsupported modem", and netifd marked LTE
unavailable. netifd never retries that, so the fibre had no backup for
9 hours, until `status` was run during other work. Why the leftover line
was there: a router reboot doesn't restart the modem (router up 9 h, modem
5.2 days), so lines that pile up on the unread dial port survive it (doc 17
§4).

**Fixes,** applied 2026-12-07 21:22 (backup
`/root/backups/lte-failover-20261207-212207-10801/`; the stock identify
script is also in `/root/backups/lte-gcom-20261207-212058-9704/`):

| File | What it does |
|---|---|
| `/etc/gcom/getcardinfo.gcom` | the maker query skips unsolicited lines (`+…` except `+CGMI`, `RING`, `AT`, `OK`, `ERROR`) instead of taking the first line |
| `/usr/sbin/lte-standby` + `/etc/crontabs/root` line `*/5 * * * *` | if LTE is down (and not switched off with `network.wwan.auto=0` or `disabled=1`), mark it available and re-dial |
| `/etc/sysupgrade.conf` | lists both, plus the crontab, so backups keep them |

`status` now warns when LTE is down, when the identify script is the stock
one, and when the watchdog is missing.

**Tested:**
- the identify script against an injected `AT+CREG?` reply in front of the
  answer: stock script `+creg:`, new script `spreadtrum`;
- LTE forced down *and* marked unavailable at 21:22:19 (the reboot's
  state): cron's watchdog re-dialled at 21:25:00, and LTE was back with its
  cost-20 route at 21:25:11.

*Not tested yet:* a real reboot with the new identify script.

**A plain `ifdown wwan` is now undone within 5 minutes.** To keep LTE down
on purpose: `uci set network.wwan.auto=0; uci commit network`.

## 2c. Update 2026-12-08: LTE was "up" but carried nothing (fixed)

**What happened.** The guest test (doc 19 §8) ran `test 60` at 19:15. The
switch itself worked: LTE took over after 9 s, and the fibre was back
10 s after the cut ended. But nothing crossed LTE: the test's ping and DNS
lookup failed. Afterwards, three more checks failed the same way:

- a ping out of the router's LTE port (`ping -I usb0 1.1.1.1`) failed;
- inside the modem (`adb shell`), the radio interface `seth_lte0` was up
  with an address, but had sent 34,185 packets and received only 7,319 in
  6.1 days, and a ping out of it failed too;
- netifd had shown `wwan_4` up for 22 h, since the 2026-12-07 21:25
  watchdog re-dial.

**So the whole house had no backup.** In a real fibre cut it would have gone
offline, not just the guests. The carrier had dropped the data session
without the modem or netifd noticing. One re-dial (`ifup wwan`, at 19:24)
fixed it: 4/4 pings, 136–255 ms.

**SIM and APN.** The SIM is Carrier A (`mmcli`: operator 00192). `network.wwan`
has **no APN**: the dial sends `AT+CGDCONT=1,"IP"`, so Carrier A's network
picks the default for the SIM's plan, and that worked after the re-dial.
Left unset on purpose. Carrier A's own APN page lists `carrierapn` for postpaid
and `prepaidapn` for prepaid, and setting the wrong one for the plan could
break data. *Update 2026-12-22:* the network accepts `carrierapn` on this SIM too, with
no proven speed difference. The owner chose it, so `network.wwan.apn` is now
`carrierapn`; setting it takes more than the dial (doc 23 §7). (The `carrierbapn` APN in doc 08 belonged to the earlier Carrier B
SIM.)

**Fix, applied 19:26** (backup `/root/backups/lte-failover-20261208-192605-11435/`):
`/usr/sbin/lte-standby` now also checks that LTE carries data when netifd
says it's up.

- **The check.** It pings out of the LTE port itself, 1.1.1.1 and then
  8.8.8.8 (3 pings, 10 s timeout). It uses the port, not the default
  route, because while the fibre is up the default route is the fibre.
- **When it re-dials.** It counts misses in a row in
  `/var/run/lte-standby.misses` (in `/tmp` until 2026-12-22). It re-dials at the 2nd miss (10 min, since
  one miss can be a slow LTE moment), then once an hour while LTE stays
  dead (for example no credit or no signal), and logs every miss.
- **When re-dialling isn't enough** (since 2026-12-22). After 12 misses in a row
  (1 hour) it hands over to `modem-restart`, which restarts the modem if its
  limits allow (doc 23 §4). Every kind of failure counts, also a missing
  `wwan_4` or a dial stuck connecting. The flag `/var/run/lte-standby.dead`
  tells the owner's alerts (not published) that LTE is up but carries no data.
- **A busy LTE counts as alive.** If LTE received 50 or more packets since
  the last run, the watchdog doesn't ping. While LTE carries the house,
  replies can take over 10 s (see the re-run below), so a ping would miss,
  and a re-dial would cut the house for about 10 s. A dead session received
  about 7 packets per 5 min.
- **Data use.** At most about 5 MB a month (one target, 3 pings, every
  5 min), and less while LTE is busy.
- **status.** It runs the same ping. It warns "LTE is up but passes NO
  data", and it warns when the installed watchdog is the old version
  without the check.

**Tested:**
- the miss logic, with a copy pinging `192.0.2.1` (a test address that
  never answers) and the re-dial replaced by a print. Miss 1: logged.
  Miss 2: re-dial. Miss 3: logged. Miss 11: logged. Miss 12: re-dial;
- the installed watchdog on a healthy LTE: it exits quietly and creates no
  miss file;
- `status`: "LTE passes data", "OK".

- the busy-link rule (added after the re-run below): a copy with 60
  received packets faked since the last run skipped the ping and cleared
  the miss count. The quiet-link path still re-dialled at miss 2.

*Not tested yet:* the watchdog catching a real dead session on its own.
Watch the log for `lte-failover: LTE is up but passed no data`.

**Re-run of `test 60` after the fix (19:29, two phones on Guest, this PC
pinging 1.1.1.1 every second):**

| What | Result |
|---|---|
| Switch | LTE after 9 s; fibre back 10 s after the cut ended; LTE kept its route |
| Ping over LTE | OK |
| Guest block (doc 19) | `Block-Guest-on-LTE` counter 0 → 14 → **176 packets (57.8 KB) rejected** while on LTE. The fibre's return reset the counter (firewall reload) |
| LAN PC | answered throughout; 11 ms before the cut, then 0.2–14 s on LTE, rising as LTE's buffer filled, 8 ms after |
| DNS over LTE | **failed.** `https-dns-proxy` restarted at the switch (19:29:15) and had to open new TLS connections over a link with 10 s delays. dnsmasq logged "Maximum number of concurrent DNS queries reached (max: 150)" four times. So ping worked but new names didn't resolve |
| Watchdog | its 19:30 check counted a false miss (pings slower than 10 s), which led to the busy-link rule above |

**Open: DNS on LTE.** The likely cause is queueing on LTE: delays grew from
0.2 s to 14 s while the house used it. Two possible fixes, not chosen
yet:
- **Shape LTE with SQM** (cake on `usb0`, below LTE's real rate), so the
  delay stays low and DoH works.
- **A plain-DNS fallback while on LTE**, which gives up DNS privacy during
  an outage.

Both need the owner's decision.

## 2d. Update 2026-12-08: the "LTE" backup is actually 2G (EDGE)

**Measured over the LTE port** (`curl --interface usb0` to
speed.cloudflare.com, with ping out of usb0 running alongside):

| Run | Down | Up | Ping under load |
|---|---|---|---|
| idle | | | 0.13–0.47 s |
| 1 | 97 kbit/s | 61 kbit/s | 0.15 s rising to 5.6 s |
| 2 | 0 (nothing in 15 s) | 0 | 15 s |
| with the cap (below) | 18 kbit/s | n/a* | up to 4.9 s down / 5.0 s up |

*curl's upload rate counts bytes handed to the socket, so it says nothing
under a cap.

**Why it's this slow.** The modem answered on the free AT port `ttyUSB0`:
`+COPS: 0,0,"Carrier A",3`. Access technology 3 is GSM with EGPRS, which is
**EDGE (2G)**. `CREG` and `CGREG` say the same. The signal is fine
(`+CSQ: 23`, about −67 dBm). The radio preference isn't to blame either:
`AT+SPTESTMODEM: 6,254`, oFono `TechnologyPreference "LTE/GSM/WCDMA auto"`,
and `ril.ini` `workmode = 6,254` all say auto.

**2G is the only service this SIM gets here.** The radio preference was
forced through oFono on the modem (`dbus-send ... RadioSettings.SetProperty
TechnologyPreference`), then set back to auto:

*No longer true since 2026-12-20: Carrier A LTE now accepts this SIM. See the update
at the end of this section.*

| Forced to | Result (19:54–19:59) |
|---|---|
| `LTE only` | The only network found was 00194. It rejected the SIM: `+SPERROR: 1,11,"00194"` (cause 11, PLMN not allowed), `+CEREG: 0,8` (emergency bearer only), `+CSQ: 5–6`, about −103 dBm. As in doc 07, which saw this with the Carrier B SIM |
| `WCDMA only` | nothing: `+COPS: 0`, `+CSQ: 0,99` for 100 s (doc 07 found the same) |
| `LTE/GSM/WCDMA auto` (restored) | Carrier A 00192, AcT 3 (EDGE), `+CSQ: 23` |

Each switch drops the data session (`+CGEV: NW PDN DEACT`). After the
last one, `ifup wwan` brought it back in 15 s.

Two things were ruled out:

- **An incoming call forcing a drop to 2G.** The owner's call reached the
  modem at 19:33, and the modem was on EDGE at 19:35, but neither 4G nor 3G
  is available to fall back from.
- **"LTE did 4.5 Mbit/s on fast.com during the cut."** `usb0` had received
  only 987 KB in total since the router booted 31 h earlier, so that test
  didn't cross the router's LTE. The likely explanation, unverified: the
  phone left the Wi-Fi when it lost internet, and used its own mobile data.

The "130 ms to 9 s" delays in §3 (2026-11-18) fit EDGE too.

**Port trap found on the way.** gcom on `ttyUSB0`/`ttyUSB3` started failing
with "Could not write to COM device" after an `AT+CFUN=4/1` cycle, even
though nothing held the ports and the modem answered. Shell I/O works:
start `cat /dev/ttyUSBn` in the background, `printf 'AT...\r' >
/dev/ttyUSBn`, then kill the cat. **Always kill the cat.** BusyBox has no
`pkill` here, and a reader left on `ttyUSB3` steals the dial's replies.

**The speed cap** (*raised 2026-12-20 to 20000 / 10000, see the update below*). `apply` now creates `sqm.lte`, a cake queue on `usb0`:
80 down / 48 up kbit/s (about 85% of the best run), with `nat
dual-srchost` / `nat dual-dsthost ingress`. Like the guest caps, it's
written only when the section is created. **It helps only partly.**

- EDGE's rate swings from about 18 to 97 kbit/s, often below the cap.
- When the rate is below the cap, the queue builds in the modem and the
  network, where cake can't reach it. With the cap, cake's own ingress
  delay was 0.78 s, but pings still reached 5 s.
- The cap keeps the router's own queue short and fair, which helps DNS and
  ping. It doesn't stop the multi-second delays.

**Faster backup needs a different SIM or antenna, not a setting:** a SIM
that 00194 accepts, or better 3G/4G reception (an external antenna or
another spot). Until then the backup is 2G: it keeps messaging and email
alive, not video or big downloads. Voice is plain 2G circuit-switched
(no VoLTE: `+CIREG: 2,0`), which is the simplest case for calls.

**Update 2026-12-20: the backup is LTE now.** After a radio reset the modem
registered on Carrier A LTE, on band 3, with the same SIM and antenna. So the paragraph above was
wrong: it needed neither. Measured 0.9–2.2 Mbit/s down on Sunday afternoon and
evening, and 3–8 on Tuesday morning, against 0.02–0.1 on 2G. The old 80 kbit/s cap would
have thrown nearly all of that away, so `sqm.lte` is now 20000 down / 10000 up,
which leaves the radio as the only limit. The price: when the radio is the
bottleneck, the cap no longer keeps the queue short. SMS needed one more
setting on the modem (`AT+CEMODE=2`). Details and the measurements: doc 23 §7.

## 3. The test

**Simulating a fibre cut without touching the fibre.** A real cut silences
the ISP, so pppd hears nothing back. The test does the same thing on the
router. It adds an nftables table on the PPPoE VLAN device (`wan.20`) that
drops arriving PPPoE frames, both discovery (ethertype `0x8863`) and session
(`0x8864`). pppd's echoes go unanswered, and its re-dials find no server,
exactly as in a cut. A background job deletes the table after `SECS` even
if the SSH session dies.

**Run on 2026-11-18** (`test 60`), with a LAN PC pinging 1.1.1.1 every
second:

| Time | Router | LAN PC |
|---|---|---|
| 23:26:11 | cut starts | replies stop (10–12 ms before) |
| 23:26:19 | default route now LTE (`usb0`); `ping 1.1.1.1` and a DNS lookup over LTE both OK; hook logs "fibre down" | replies resume at 23:26:20 |
| 23:26:20–23:27:18 | on LTE | about 5 of ~60 lost; 130 ms to 9.2 s, replies arriving in bursts |
| 23:27:11 | cut ends | |
| 23:27:19 | PPPoE back, default route the fibre again (8 s after the cut ended) | one second without a reply, then 15.8 ms at 23:27:20 |
| 23:27:22 | hook logs "fibre up … clearing connection tracking" | |
| after | LTE's default route **still present** | 12–16 ms |

*Correction 2026-12-08:* the "DNS lookup over LTE OK" above was a lookup
through the router's DNS, and at that time the router had **no
DNS-over-HTTPS**: `https-dns-proxy` had been missing since the 2026-11-05
reset, so the lookup went to `8.8.8.8` in plain text. It proves DNS works
over LTE, not that private DNS does. Since 2026-12-08 the proxy is back and
`8.8.8.8` is gone, so the lookup over LTE through the DoH proxies has **not**
been re-tested; the guest/IoT test in doc 19 §8 (row 6) covers an LTE cut
and should include a lookup.

The last row matters. The 2026-10-02 debrief recorded a "route vanish": LTE
lost its default route after a PPPoE restart, which would have left the
*next* outage without a backup. It didn't happen in this cycle. `status`
warns if it ever does.

## 2e. Update 2026-12-13: a call on the SIM left LTE dead for 18 h (fixed)

What happened, from the router's log:

1. 2026-12-12 14:47:42: the modem reported a call ending (`^CEND`; who
   called is unknown), and the network ended the data session with it (`+CGEV: NW PDN DEACT`, logged by
   smsd as "unexpected input"). On 2G there is no data during a call (§2d).
2. usb0 lost link, `wwan_4` (LTE's IPv4 side) released its lease and netifd
   removed it. `wwan` itself stayed `"up": true`.
3. The modem reconnected on its side. The router never asked again.
4. `lte-standby` took the "up" branch, found no `wwan_4` device to ping
   through, and hit `[ -n "$d" ] || exit 0`: it exited silently every
   5 min. The last `lte-failover` log line was 2026-12-08. A fibre cut in
   those 18 h would have taken the house offline.

The fix: "`wwan` up but `wwan_4` missing" now counts as a miss, so the 2nd
miss in a row (10 min) re-dials, logged as
`LTE is up but has no IPv4 side (wwan_4 missing)`. `status` warns about the
same state and about a watchdog that predates the fix.

Tested 2026-12-13:
- `ifup wwan` by hand brought LTE back (3/3 pings out of usb0);
- the installed watchdog on healthy LTE exits quietly;
- a copy pointed at a missing interface logged check 1, then at check 2
  logged the re-dial (with `ifup` replaced by `echo`).

*Update 2026-12-22:* on LTE a 96 s call left the data session alone (doc 23
§8). A **sent text** can cut it, in the same way as above: `wwan_4` gone, `wwan`
still "up". That one now heals in about half a minute (§2f).

*Not tested yet:* the watchdog catching a real post-call drop on its own.
Every call on the SIM can cause one, so the planned mobile-trunk design also re-dials right after each call.

## 2f. Update 2026-12-22: re-dial at the drop, not at the next check

A sent text sometimes ends the LTE data session (2 of 6 on 2026-12-22, doc 23 §9). The watchdog looks every 5 minutes and
re-dials at its second miss, so the backup was dead for 5 to 10 minutes. But netifd runs the
router's hotplug scripts within a second of the drop, and a re-dial takes 12-13 s.

- `/etc/hotplug.d/iface/26-lte-redial` runs `lte-standby drop` in the background when `wwan_4`
  goes down.
- That waits 20 s, then re-dials once, only if `wwan` still says "up" and `wwan_4` is still gone.
  An `ifdown wwan` by hand, a dial in progress or a link that came back by itself are left alone.
- It keeps the watchdog's other rules: not while `auto=0` or `disabled=1`, not during a modem
  restart, not without the modem. During a call on the mobile line it waits for the end.
- Two quick re-dials are at least a minute apart (`/var/run/lte-standby.misses.redial`).
- It never touches the miss counter. If its one try fails, the 5-minute checks take over.

Tested: `scripts/tests/lte-standby.test.sh` (54 checks), and on the router with a faked drop
(`ifdown wwan_4`): hook at +21 s, link back at +33 s with data, counter untouched. *Not seen yet:* a
real drop healed this way. The open question is whether the modem is back from 2G after 20 s.
Look for `the modem dropped LTE's data session` in the log.

The call flag `/tmp/mobile-call` now counts only if it is a plain file owned by root, here and in
`modem-restart`: any program can write to `/tmp`, and a planted flag would switch both off.
The other half is in `mobiled`: it now removes what it finds there (a folder is moved aside) and
makes a new file of its own. Before that, a file planted *earlier* would have kept its owner, and a
real call would have gone unnoticed. (`mobiled` part: installed 2026-12-22 with
`mobiletrunk` 2026.12.22. Tested on the PC; no real call has gone through it yet.)

## 2g. A light on the front shows the backup (2026-12-24)

`house-notify tick` (doc 20, every minute) drives the signal light next to the last one
(`blue:signal4`), so you can see the backup without logging in. It is in the code and tested on a
PC; it shows on the router once `scripts/housemsg/install.sh apply` has been run.

| Light | Meaning |
|---|---|
| steady | the 4G backup works, the house runs on fibre |
| slow blink (1 s on, 1 s off) | the fibre is down and the house runs on 4G |
| off | 4G doesn't work, or is switched off, or the modem is restarting |

**It can be late:**

| What happened | The light follows after |
|---|---|
| 4G disconnects (`wwan` goes down) | about 1 minute |
| fibre down, and the internet through 4G stops | about 1 minute |
| 4G stays connected but passes no data, while the fibre is up | up to about 11 minutes: `lte-standby` checks every 5 min and calls it dead on the 2nd miss, then up to 1 min for the light |
| the same, right after 4G was busy or during a call on the mobile line | longer: the watchdog skips that check |
| a dead 4G works again | up to about 6 minutes: only the next good check clears the verdict |

`house-notify status` says in its `light:` line what the light shows now.

**Switching it off** takes two steps. The setting alone leaves the light as it was, lit or
blinking:

```sh
uci set housemsg.watch.lte_light=none && uci commit housemsg
echo none > /sys/class/leds/blue:signal4/trigger; echo 0 > /sys/class/leds/blue:signal4/brightness
```

Another light's name in `watch.lte_light` moves the signal there (turn the old one off the same way).

**What the front lights mean** (read on the router 2026-12-24):

| Light | Shows |
|---|---|
| signal1 | cable link on `wan` |
| signal2 | nothing: it was for `wan.10`, which no longer exists, so it is always off |
| signal3 | nothing (free) |
| signal4 | the 4G backup (above) |
| signal5 | `wan.20`, internet over fibre |
| blue modem | the USB link to the modem. It stays lit when 4G is dead, so don't go by it |
| blue Wi-Fi | Wi-Fi traffic |
| blue phone | handset lifted |
| blue power | 2.4 GHz Wi-Fi |
| yellow power | 5 GHz Wi-Fi |

## 4. What this doesn't cover

- **The ISP broken beyond the fibre.** If PPPoE stays up (LCP answered)
  but the internet behind it is dead, the route doesn't change.
  - Catching that needs ping-based health checks. mwan3 does that, and it's
    installed but off.
  - Your saved mwan3 config (`/etc/config/mwan3`, 2026-10-25) tracks the
    interface `wwan`, but LTE's address and gateway live on `wwan_4`.
    *Assumed, not tested:* that mwan3 needs `wwan_4` there.
  - If mwan3 is ever enabled, its policies take over the routing, so
    `status` warns when it's enabled.
- **LTE is slow here.** Round trips of 130 ms to 9 s under even a 1-ping/s
  load point to a weak signal (the debrief's antenna/SIM item). Messaging,
  email and light browsing work; calls and video won't be good.
  *Update 2026-12-22:* that was 2G. On real LTE it's about 1 Mbit/s on a busy
  evening and 3–8 in the morning (doc 23 §7).
- **Inbound connections don't work over LTE.** The LTE address is behind
  carrier NAT, so anything reached from outside (for example the
  call agent's web front-end) is unreachable until the fibre is back.
- **Each switch restarts open connections once.** Downloads and calls
  through the internet reconnect. LAN-only traffic, such as SIP phones
  calling each other through Asterisk, isn't affected by the route change.
- **IPv4 only.** The fibre runs with `ipv6 '0'`, and wwan dials `pdptype IP`.
- **Data use.** LTE carries nothing while the fibre is up, and everything
  during an outage. Watch the SIM's allowance during a long one.
- **Not tested:**
  - a router reboot *with the fixes in §2b* (the one reboot so far, before
    them, left LTE dead);
  - a real fibre unplug;
  - an outage longer than a minute.

## 5. Why route costs and not mwan3

Route costs need no daemon. They react to exactly the failure asked for (the
fibre going away) in about 5 s, and they hand back as soon as PPPoE is up.
mwan3 adds health checks and per-connection policies, but it's more to keep
working. It's the next step if "fibre up, internet dead" turns out to
happen.

## How obtained

2026-11-18, on the router:
- `ifstatus`, `ip -4 route show default`, `ip -4 route get 1.1.1.1`;
- `uci show network.{isp_internet_wan,wwan}`;
- `/lib/netifd/proto/ppp.sh`, for the `keepalive` default;
- `/lib/mwan3/mwan3.sh`, for its conntrack flush;
- `router_lte_failover.sh status`, `apply` and `test 60`.

On the PC: `ping -D -i 1 1.1.1.1` during the test.
