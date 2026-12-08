# 18 — LTE takes over when the fibre goes, and hands back when it returns

Set up and tested live on 2026-11-18. Script:
[`scripts/router_lte_failover.sh`](../scripts/router_lte_failover.sh)
(`status` read-only, `apply`, and `test SECS` for a simulated fibre cut that
removes itself).

## TL;DR

| What | Result (measured from a PC on the LAN, pinging 1.1.1.1 every second) |
|---|---|
| Fibre cut → traffic on LTE | **8 s** without replies, then LTE carries everything |
| On LTE | works (about 5 of 60 pings lost) but slow: **130 ms to 9 s**, because the LTE signal here is weak |
| Fibre back → traffic on the fibre | **8 s after the cut ended**; the PC missed about 1 s of replies at the switch, then 12–16 ms again |
| Fibre up | LTE carries nothing: its route costs more |
| LTE "up" but dead | happened 2026-12-08 (the carrier dropped the session silently). The watchdog now pings out of LTE every 5 min and re-dials after 2 misses (§2c) |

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
| fibre (`slt_internet_wan`, PPPoE) | `pppoe-slt_inter` | 10 |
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

**SIM and APN.** The SIM is Dialog (`mmcli`: operator 41302). `network.wwan`
has **no APN**: the dial sends `AT+CGDCONT=1,"IP"`, so Dialog's network
picks the default for the SIM's plan, and that worked after the re-dial.
Left unset on purpose. Dialog's own APN page lists `dialogbb` for postpaid
and `ppwap` for prepaid, and setting the wrong one for the plan could
break data. (The `mobitel` APN in doc 08 belonged to the earlier Mobitel
SIM.)

**Fix, applied 19:26** (backup `/root/backups/lte-failover-20261208-192605-11435/`):
`/usr/sbin/lte-standby` now also checks that LTE carries data when netifd
says it's up.

- **The check.** It pings out of the LTE port itself, 1.1.1.1 and then
  8.8.8.8 (3 pings, 10 s timeout). It uses the port, not the default
  route, because while the fibre is up the default route is the fibre.
- **When it re-dials.** It counts misses in a row in
  `/tmp/lte-standby.misses`. It re-dials at the 2nd miss (10 min, since
  one miss can be a slow LTE moment), then once an hour while LTE stays
  dead (for example no credit or no signal), and logs every miss.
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
- `uci show network.{slt_internet_wan,wwan}`;
- `/lib/netifd/proto/ppp.sh`, for the `keepalive` default;
- `/lib/mwan3/mwan3.sh`, for its conntrack flush;
- `router_lte_failover.sh status`, `apply` and `test 60`.

On the PC: `ping -D -i 1 1.1.1.1` during the test.
