# Router & live checks — mobile trunk

All phone numbers and private LAN IPs are masked.

## 2026-12-17 — Task 15 (install & no-call checks) + initial live calls + Task 16

- **Pre-flight:**
  - `adb` installed via `apk` (`/usr/bin/adb`), modem attached (`device`).
  - `default_postinst` attempted to start services on install; P46 `/etc/mobiletrunk.applied` gate held both `mobiled` and `trunkd` stopped cleanly until `trunk-setup apply`.
  - Non-root router processes audited (`asterisk`, `dnsmasq`, `clamd`, `clamav-milter`, `https-dns-proxy`, `hostapd`, `wpa_supplicant`, `chronyd`, `ntpd`, `ubusd`, `logd`); `mobiled` enforces `dial_classify` on `DIAL` (`182f1f6`).
- **LTE watchdog (J1):** `router_lte_failover.sh apply` updated `/usr/sbin/lte-standby` with the `/tmp/mobile-call` pause guard (`-mmin -120`).
- **Install & `trunk-setup apply`:**
  - `mobiletrunk (2026.12.15-r1)` installed (`mobiled` 812 kB RSS, `trunkd` 876 kB RSS idle).
  - `/dev/ttyUSB0` probed cleanly (`AT+CLIP=1`, `AT+CRC=1`, `AT+CLCC`, no leftover call).
  - `edge` connected both sides (`HELLO 1`, `STATE idle`, `WAN fibre`); Asterisk outbound ARI WebSocket registered (`ari show apps` -> `mobiletrunk`).
  - `[mobile-ring]` dialplan loaded; `ari.conf` and `websocket_client.conf` are `0640 root:asterisk`.
  - `/mnt/userdata/trunk/modemaudio` pushed via `adb`, sha256 matched packaged binary, executed cleanly on modem.
- **Step 5 (`modemaudio` fake loop over `adb`):** PASS — printed `READY <pid>`, streamed `3200` bytes (12 audio frames) back over `adb forward`, exited cleanly, removed `/run/modemaudio.pid`.
- **Live incoming call (RJ11 house phone `100`):** PASS — house phone rang at once, answered in 5 s, `modemaudio` bridged in <1 s, `592` frames to Asterisk / `587` frames from Asterisk over 11.9 s, **0 underruns, 0 dropped samples, 0 read/write errors**, clean `ATH`/`END 16`/0 leftover channels & bridges, local timestamp in `calls.csv` (`2026-12-17 07:40:33,in,******564,100,answered,11,16,`), `wwan_4` stayed up.
- **Live outgoing call (RJ11 house phone `100`):**
  - First attempt hit Asterisk Stasis control-queue block: `addChannel` queued behind infinite `tone:ring` playback and timed out after 10 s.
  - Fixed in `6e390f6` (`DELETE playbacks/mt<seq>-rb` before `addChannel`).
  - Re-tested after upgrade: PASS — bridged in <1 s on `ALERTING`, `1824` frames to Asterisk / `1834` frames from Asterisk over 36.8 s, **0 underruns, 0 read/write errors**, clean teardown, logged `2026-12-17 07:58:38,out,*******564,100,answered,18,16,`.
  - Review follow-up (`19cdc08`): hardened `modemaudio` early-media capture-stall guard + startup queue-drop fix, and `[mobile-ring]` `CONNECTEDLINE(num)` + 40 s busy-handset ring timeout; rebuilt and deployed.
- **Task 16 (House pages):** `scripts/housemsg/install.sh apply` deployed; `house_pages_check.sh` **ALL PASSED** (mobile+house merge, sort, R12 mapping, junk CDR filter, `mobile.choices`, `settings_set` valid + invalid rejection).

## 2026-12-17 (later) — G3 live checks #1–#4, `slicctl` hardening, House UI, Option A direct-dial

- **G3 live checks #1–#4 (`second=204`):**
  - **#1 (20 s join → `204`)** and **#2 (busy-handset skip → `204`):** PASS on both audio directions. Caught `calls.csv` logging `ext=100` instead of `204` because Asterisk maps a `Local/.../n` `;2` leg's `CONNECTEDLINE` onto `;1`'s `caller.number`; fixed in `trunkd` (`ari.h`, `ari.c`, `trunk.c`) and unit-tested.
  - **#3 (40 s unanswered missed call):** PASS — dropped at 40 s, logged `missed` in `calls.csv`, `house-notify` mailed 1 message.
  - **#4 (`204` outgoing + DTMF):** PASS (on retry) — two-way audio worked cleanly and all keypad digits went out over `AT+VTS` with clean mobile-side teardown.
- **`fxs/slicctl` hardening (`slic-fxs-2026.10.11-r7.apk`):** deployed 150 ms hook-switch debounce, syslog number masking, -3 dB handset TX gain headroom, and `_+X.#` trailing-`#` strip in `extensions.conf` (*2026-12-24: that rule and `_X.#` cut the last digit of numbers without `#`; replaced in `slic-fxs` 2026.10.11-r8*). (`AS_DTMF` intentionally not sent back to Asterisk per `asock.h`.)
- **House UI pagination, scrolling, and filtering:** deployed to router (`luci.house`, `calls.js`, `messages.js`, `settings.js`), fixed stray block in `pw_ok()`, `house_pages_check.sh` **ALL PASSED**, live `ubus` filter queries verified (`line=mobile`, `result=missed`, `q=...`, `status=sent`).
- **Option A — Direct-dial house extensions from outside:** implemented (`direct_allow` in `rules.c`, Goertzel DTMF `INDTMF` in `modemaudio` → `mobiled` → `trunkd` `TS_IN_DIRECT`, strict internal-only `100` / `2XX` originate, LuCI Settings UI), unit-tested (incl. toll-fraud block & timeout fallback), rebuilt (`modemaudio` sha256 `65f07389…`), and deployed via `apk` + `trunk-setup apply`.

## Pending G3 live acceptance items
- Direct-dial extension call from an allow-listed mobile (`100`, `204`, 5 s fallback), re-check `calls.csv` `ext=204` after `caller.number` fix, withheld caller ID, `119` dry-run + `WAN lte` refusal, second incoming call (`AT+CHLD=0`).
