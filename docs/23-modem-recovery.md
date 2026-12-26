# 23. Modem recovery: SMS that survives modem restarts

> Network operators are called Carrier A, B and C here. Their network codes (001-xx) and access
> point names (`carrierapn` and the like) are placeholders: use your own operator's.

**Status: live since 2026-12-22.** Installed and tested on the router, including a real call and real texts (§8).
> **About the mails:** they come from `house-notify`, the owner's private mailer, which isn't
> published. Without it everything here works the same, only silently: read
> `/srv/log/modem-restarts.log`, or put your own script at `/usr/sbin/house-notify`. It is called
> as `house-notify notice <key> <min-hours-between> <subject> <body>`. The fibre interface is
> `isp_internet_wan` unless `housemsg.watch.fibre_iface` in UCI says otherwise.

## 1. Why this exists

On 2026-12-17 a restart of the modem killed SMS for 12.5 hours, and nothing said so:

1. The modem left USB while smsd (the SMS program) still held `/dev/ttyUSB4` open.
2. Linux can't reuse a port name that a program still holds, so the modem came back with its
   SMS port called `ttyUSB5`.
3. smsd kept talking to the dead `ttyUSB4`. Every text failed.
4. The alerts looked for the *name* `ttyUSB4`, so they called the whole modem "missing".
5. smsd's repeated errors filled the saved log and pushed out the older history.

A second fault had shown up on 2026-12-12: a call ended the data session, and LTE stayed "up" but
dead for more than 18 hours. The watchdog didn't count that case as a failure, so it exited
without a word. Since then it re-dials. What was still missing is a next step for when
re-dialling doesn't help, and that is the modem restart here.

## 2. How it works

| Part | Where | What it does |
|---|---|---|
| Recovery tool | `/usr/sbin/modem-restart` | Knows the state of SMS, restarts the modem safely, enforces the limits |
| USB hook | `/etc/hotplug.d/usb/45-modem-recovery` | Modem leaves: stops smsd at once, so the port name is free. Modem returns: waits for all five ports, then starts smsd |
| Every-minute check | cron, `modem-restart check` | Repairs SMS if it is stuck; sends the "restarted on its own" mail; puts the APN right after a restart (§7) |
| LTE watchdog | `/usr/sbin/lte-standby` (doc 18) | After 12 failed 5-minute checks it asks for a modem restart instead of re-dialling again |
| Alerts | `/usr/sbin/house-notify` (not published) | Finds the modem by USB ID, watches SMS, stays quiet while a restart is running |

Source: `scripts/modemrecovery/`, `scripts/router_lte_failover.sh`.

**The restart routine**, in order: refuse if a call is up (unless `--force`) → take the lock →
stop smsd → `adb reboot`, or `adb shell reboot` if that fails → wait for the modem to leave and
return → check the ports → start smsd → wait for LTE, a ping, and the mobile line → prove the
modem really restarted (its uptime went down) → write the log line and send the mail. It checks
for a call again before each reboot command. It usually takes under a minute; the worst case,
with every wait running out, is about 10 minutes.

**Exit codes:** 0 worked, 1 failed, 2 refused (modem absent or a restart already running),
3 a call is in progress, 4 an automatic restart isn't allowed now.

## 3. What you can do

| You want to | Do this |
|---|---|
| Nothing | SMS comes back by itself within about a minute of any modem restart. You get one mail |
| See the state | `modem-restart status` |
| Restart the modem | `modem-restart restart --reason "why"`. A dropped ssh session doesn't stop it |
| Restart during a call | add `--force` (it cuts the call) |
| See what happened | the mails, or `/srv/log/modem-restarts.log` |
| Stop automatic restarts | `uci set modemrecovery.main.auto=0; uci commit modemrecovery` |
| Switch SMS off on purpose | `/etc/init.d/smstools3 disable; /etc/init.d/smstools3 stop`. A plain `stop` is undone within minutes |

**From away** (on the router since 2026-12-24): ring the SIM number, press `880`, enter your PIN,
press `1` and enter the PIN again (doc 27). At most once in 15 minutes, only for people allowed to,
and only while calls get through. **The menu works over 4G, but no restart has been asked for this way
yet.** The proven way is still a router shell (at home or over a VPN). There is no SMS command and no
LuCI button.

**A restart can fail, also one asked for from away.** If the modem never comes back, only a power
cut helps: rebooting the router doesn't cut the modem's power. So 4G, calls and texts stay off
until somebody at home switches the router's power off and on. The owner accepted that risk for the
phone menu on 2026-12-24.

## 4. When it restarts the modem by itself

| Trigger | Condition |
|---|---|
| The SMS port came back under another name | only while the fibre is up |
| smsd keeps raising alarms for 10 minutes | first it restarts smsd; if the alarms go on, the modem |
| LTE dead for 12 checks (1 hour) | every kind of failure counts: down, stuck connecting, connected without data |

**Limits:** at most 3 in any 24 hours (failed ones count); at least 30 minutes after the last
automatic restart *or* the last time the modem came back; never during a call. When the limit is
reached you get one mail, and restarts pause. If the restart log can't be written, automatic
restarts stop, because the count would be blind.

**"Not registered" never triggers a restart.** On 2026-12-20 a full restart didn't cure it
(§7). A person has to look at the SIM or the network mode, so it sends a mail that says so.

## 5. Settings and mails

`/etc/config/modemrecovery`, section `main`. A value that isn't a number in range falls back to
the default.

| Option | Default | Unit | Lowest valid |
|---|---|---|---|
| `auto` | 1 | on: `1 on yes true enabled`; anything else is off | |
| `daily_cap` | 3 | restarts per 24 h; 0 = none, without a mail | 0 |
| `min_gap` | 30 | minutes | 1 |
| `lte_dead_checks` | 12 | 5-minute checks | 2 |
| `smsd_alarm_min` | 10 | minutes | 1 |

To stop automatic restarts, use `auto=0`. A typo in `daily_cap` means 3, not 0.

| Mail | Key | At most |
|---|---|---|
| Modem restarted: *reason* | `modem-restart` | every time |
| Restart failed | `modem-restart-failed` | every time |
| Automatic restarts paused | `modem-restart-cap` | once per pause |
| The modem restarted on its own at *time* | `modem-unplanned` | once per 6 h |
| SMS not working / SMS working again | `sms` watch | after 10 min broken / 2 min good |

### SMS states (`modem-restart smsd-state`)

| State | Meaning | What happens |
|---|---|---|
| `ok`, `starting` | fine | nothing |
| `absent` | the modem isn't on USB | the "modem missing" alert covers it |
| `off` | smstools3 is disabled on purpose | nothing |
| `renumbered` | the ports have the wrong names | modem restart if allowed, else mail |
| `stale`, `stopped` | smsd holds a dead port, or isn't running | smsd restarted |
| `noreg` | the SIM isn't registered on the network | mail only: check credit, network mode and the modem's `AT+CEMODE` line (§7) |
| `nodev` | the port in `smsd.conf` doesn't exist | mail only |
| `unknown` | the tool gave no answer | mail only |

## 6. Install, check, roll back

Two installers, in this order.

```sh
/usr/bin/scp -O -r scripts/modemrecovery root@<router>:/root/
/usr/bin/ssh root@<router> 'sh -s -- apply' < scripts/router_lte_failover.sh
/usr/bin/ssh root@<router> 'sh /root/modemrecovery/install.sh apply'
/usr/bin/ssh root@<router> 'sh /root/modemrecovery/install.sh selftest'   # takes minutes on the router
```

Copy to `/root`, not `/tmp`: any program on the router may write to `/tmp`, and these scripts run as root.

- The self-test runs the whole test suite on the router. It swaps every dangerous command
  (`adb`, `reboot`, `ifup`, the mailer) for a decoy, and fails if anything reaches one.
- Roll back with `sh /root/modemrecovery/install.sh rollback`. It turns ModemManager back on if it was on.
- The watchdog has no rollback of its own for this change. Re-apply an older version of
  `scripts/router_lte_failover.sh`, or use its backup in `/root/backups/lte-failover-*`.

**ModemManager is off.** It ran only for LuCI's cellular page. In October that page worked; by
December ModemManager had the modem in state `failed`, and it probed smsd's port at every modem start. What you lose is that page and
`mmcli`. To bring it back: `/etc/init.d/modemmanager enable; /etc/init.d/modemmanager start`.

**Log levels, changed the same day** (backup in `/root/backups/loglevels-20261222/`):

| Setting | From → to | Why |
|---|---|---|
| `loglevel` in `/etc/smsd.conf` | 5 → 4 | While unregistered, smsd wrote two lines a second and filled the 1 MiB log in 71 minutes. Errors are still logged. **The "SMS received" and "SMS sent" lines are not** (they are level 5): look in `/root/spool/sms/incoming` and `sent` instead |
| `system.@system[0].cronloglevel` | 7 → 9 | Cron logged every job start: about 1,700 lines a day, and this check would add 1,440 |

Neither is set by a script, so repeat both after a factory reset (doc 15).

## 7. Measured on the router

### A modem restart, second by second

Three `adb reboot` runs on 2026-12-20, smsd stopped first:

| Step | Time |
|---|---|
| modem gone from USB | +1 s |
| modem back | +17–18 s |
| ports `08 09 0a 0b 0d` on ttyUSB0–4 | +19 s |
| adb answers | +20 s |
| wwan up | +45 s |
| LTE ping passes | +52 to +62 s |
| mobiled has ttyUSB0 open again | by +55 s |

### Hotplug tells you late, and the device event comes last

One departure produced 15 `remove` events, handled at about two a second:

| Event | Handled at |
|---|---|
| first `remove` (a `usb_interface`) | +1 s |
| `tty remove ttyUSB0` … `ttyUSB4` | +5 to +9 s |
| **`remove` of the `usb_device`** | **+10 s, the last one** |
| `add` of the `usb_device` | +17 s, the first one |
| `tty add ttyUSB0` … `ttyUSB4` | +20 to +24 s |

A hook that waited for the `usb_device` remove would leave only 7 s to free the port. So the hook
acts on the **first** `remove` of any kind, which leaves about 16 s.

### `AT+CFUN=1,1` is not a modem restart

Doc 07 recorded it as one. On 2026-12-20 the modem answered `OK`, never left USB, and its uptime
kept counting. Only the radio was reset, and it then picked its network afresh. The restart
routine doesn't use it.

### LTE without SMS: `AT+CEMODE`

After that radio reset the modem landed on Carrier A LTE, which now accepts this SIM (on 2026-12-08 the
LTE network it found refused it, doc 18 §2d). The modem's boot profile, `/mnt/userdata/data/tz.profile` on the modem, had
`AT+CEMODE=0`: LTE for **data only**.

| Query | Answer | Meaning |
|---|---|---|
| `AT+CEREG?` | `0,1` | registered on LTE for data |
| `AT+CREG?` | `0,8` | voice and SMS: emergency calls only |

SMS was dead for 1 h 40 min, and a full restart didn't help, because the profile is replayed at
every start. The line is now `AT+CEMODE=2`: data, SMS and calls all work with the modem on LTE. (We
expected a call to drop to 2G while it lasts. The one tested on 2026-12-22 stayed on LTE, §8.) Backup
on the modem: `tz.profile.bak-20261220`. While unregistered, smsd raised its alarm every 135 s.

**If SMS says "not registered" again, look here first.** Something once silently put this file back to
the vendor's copy (October, doc 07; cause unknown). Check it from the router, and restart the modem
after correcting it:

```sh
adb shell 'grep CEMODE /mnt/userdata/data/tz.profile'      # must say AT+CEMODE=2
```

### LTE speed: the hour matters, the settings don't

All with the same tower (EARFCN 1725, which is band 3, about 1857 MHz down) and about the same
signal. "Strength" is oFono's 0–100 figure.

| When | Setting | Download, Mbit/s | Upload, Mbit/s |
|---|---|---|---|
| Sun 14:25 | Auto, default APN | 2.1–2.2 | 2.8 |
| Sun 19:15 | Auto | 0.9–1.2 (strength 40) | 1.6 |
| Sun 19:19 | LTE only | 1.2 (strength 38) | 1.3 |
| Tue 11:03 | default APN (`prepaidapn`) | 3.1–6.7, average 5.3 | 2.0–3.4 |
| Tue 11:04 | `carrierapn` | 4.1–7.9, average 6.2 | 2.8–3.0 |
| 8 Dec, 2G/EDGE | (doc 18 §2d) | 0.02–0.1 | 0.06 |

- **The signal is strong enough, but noisy.** RSRP is −99 to −105 dBm and RSRQ −10 to −16 dB, but
  the signal-to-noise figure (oFono's `SignalInterferenceNoiseRatio`) is only 0–2 dB. Good is
  above 13.
- **The noise is most likely Carrier A's own network.** `AT+SPENGMD=0,6,6` lists the neighbours: two
  other cells on the *same* frequency (one at −106 to −107 dBm, one at −108 dBm), only
  5–9 dB below ours. That alone nearly explains the figure. So a signal booster won't help:
  it lifts the neighbours too. What can help is favouring one tower: another place in the house, or a
  directional antenna.
- **Busy hours cost the most.** Sunday evening and Tuesday morning had the same strength (40),
  and the speed differed about five times. That points at a busy tower. It isn't proven: the
  days differ, and the noise wasn't measured in the evening.
- **LTE only vs Auto: no difference.** Auto already sits on LTE. LTE only would also take away the
  way out: with no 4G signal, Auto falls back to 2G, and LTE only has nothing.
- **`carrierapn` vs `prepaidapn`: no proven difference.** Six runs each, in the order A B B A. The gap of
  0.9 is smaller than the spread inside either one. Carrier A lists `carrierapn` for postpaid, but the
  network accepted it on this prepaid SIM. The owner chose `carrierapn` (next heading).
- **Wi-Fi shouldn't interfere.** It uses 2.4 and 5.2 GHz here, at 5–6 dBm. The modem receives on
  band 3 (1.86 GHz) and, as a second carrier, band 8 (945 MHz). This follows from the frequencies;
  a test with Wi-Fi switched off wasn't done.
- **A re-attach in Auto detours over 2G for about a minute.** Tests need `LTE only` while they
  run, or they measure 2G. Going back to Auto drops the data session: run `ifup wwan`.

### Setting the APN: the dial comes too late

`network.wwan.apn` is `carrierapn` since 2026-12-22. Setting it wasn't enough: `AT+CGDCONT?` showed
`carrierapn`, but `AT+CGCONTRDP=1` (what the network really assigned) still said `prepaidapn`.

- On LTE the network fixes the APN at the moment the modem **joins**. After a restart the modem
  joins with its own default, before the router dials.
- Putting `carrierapn` in the modem's `tz.profile` didn't help, with or without a rejoin command
  there. The file is back to its original.
- `AT+SPREATTACH` makes the modem join again in about 5 seconds and stay on LTE. Then the network
  assigns `carrierapn.MNC092.MCC001.GPRS`.

So the every-minute check puts it right, from 2 minutes after each return of the modem: if the assigned
APN differs from `network.wwan.apn`, it sends `AT+SPREATTACH` and dials again. The LTE backup is away
for under a minute. It does this only while the fibre is up, LTE works and no call is up. It rejoins
once per return and at most once in 30 minutes, so a network that refuses the APN can't cause a loop.
To let the network choose again:
`uci delete network.wwan.apn; uci commit network; ifup wwan`, then `modem-restart restart`.

**Trap for people:** use `gcom` or `sms_tool`, not `cat`/`printf` (doc 17), and don't read `ttyUSB3` while a dial runs. The reader takes the dial's replies and
it fails with "Failed to get modem information".

### LTE bands: what the modem can use here

`AT+SPLBAND` locks the band. It works only with the radio off: `AT+SFUN=5`, the lock, `AT+SFUN=4`.
The fields were worked out by trial. The third is for TDD bands (bit 7 = band 40), the fifth for FDD
bands (bit 7 = band 8). All zeros removes the lock, and so does a modem restart.

| Lock | What happened (Tue 12:41–12:50) |
|---|---|
| none (normal) | band 3 with band 8 as second carrier: 1.4–3.5 down, 2.2–2.4 up |
| band 8 only, `1,0,0,0,128,0` | another cell, −85 to −89 dBm: 1.3–2.1 down, 3.1–4.4 up. Stronger, but slower down |
| band 40 only, `1,0,128,0,0,0` | 2310 MHz, Carrier A's home broadband. The SIM is refused (`+CEREG` 8) |
| band 1 or band 7 | the modem refuses the lock (`+CME ERROR: 0`, five tries each) |

So no lock beats normal mode. Band 3 alone wasn't tested.

The queue cap `sqm.lte` is 20000 down / 10000 up kbit/s, so the radio is the only limit.

## 8. Live tests, 2026-12-22

| Test | Result |
|---|---|
| Self-tests on the router | 326 + 10, all passed |
| **Unannounced `adb reboot` with smsd running** (the 12-17 accident) | smsd let go by +4 s, modem back at +21 s with the same names, smsd on ttyUSB4 at +22 s, LTE data at +50 s. One mail |
| Manual restart, ssh connection killed after 12 s | finished by itself at +53 s. One mail, no false "on its own" mail |
| LTE up but passing no data (a temporary nft rule on `usb0`). For the test: limit 2 checks, gap 1 minute, and the watchdog run by hand instead of by cron | 2nd check handed over: "LTE dead for 10 min; handing over to modem-restart". Modem away 17 s. One mail |
| A call to the SIM (96 s, answered on the house phone) | sound fine both ways. **It stayed on LTE**: no drop to 2G, and data kept flowing during and after it |
| `modem-restart restart` during that call | refused, exit 3, call unharmed |
| A text in each direction | both went through; the outgoing one took 12 s |
| APN after a modem restart | the network gave `prepaidapn`; 2 minutes later the check rejoined and it was `carrierapn`, with data and SMS working |


## 9. Known limits

- **Sending a text can cut the LTE data session.** After each text Carrier A pushes a "SMS charge /
  balance" pop-up (USSD), and the modem drops to 2G to receive it (`+SCSFB: 1`). On 2026-12-22 that
  ended the data session after 2 of 6 texts, 9 and 14 s after sending. The other four brought the
  same pop-up and the session survived. Why it differs isn't known; the age of the session isn't
  it (4 minutes and 5 hours dropped; 2 s, 8 s, 6 and 9 minutes survived). Left alone, the link stayed
  dead until the watchdog's second check, 5 to 10 minutes. Since 2026-12-22 a hook re-dials 20 s
  after the drop (doc 18 §2f). Measured with a faked drop: 33 s from drop to data. **Not yet seen
  after a real one**: none of the four texts sent after it was installed dropped the link. It
  matters only while the fibre is down.
- A full disk makes the restart log fail. Then only the 30-minute gap limits automatic restarts.
- If the routine is killed partway, smsd stays stopped until the check starts it, 2–3 minutes.
- A modem restart that nobody asked for sends at most one mail per 6 hours.
- After a router reboot the "paused" mail can come once more, because its marker is in RAM.
- Run state is in `/var/run/modem-recovery/`, the lock in `/var/run/modem-restart.lock`, and the
  LTE counter in `/var/run/lte-standby.misses`: root only, not `/tmp`, where any program can
  plant files.
