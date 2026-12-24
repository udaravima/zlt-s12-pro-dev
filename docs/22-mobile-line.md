# 22 — Mobile line: the router's SIM as a house phone trunk

Built and installed live on 2026-12-17 (OpenWrt 25.12.6, Asterisk 23.1.0).
Code: [`trunk/`](../trunk/) (`mobiled`, `trunkd`, `modemaudio`, `trunk-setup`),
packaged as `mobiletrunk` via [`trunk/build.sh`](../trunk/build.sh), plus
the LuCI House Calls/Settings pages (the owner's own, not published; `uci` does the same) and the LTE watchdog pause
in [`scripts/router_lte_failover.sh`](../scripts/router_lte_failover.sh).

## 1. What it does

The router's SIM now rings the house phone system and lets any house phone dial
local Sri Lankan mobile/landline numbers (and emergency numbers) over the SIM.

| Situation | What happens | Control |
|---|---|---|
| Incoming call on the SIM | House phone (`100`) rings at once for up to 40 s; optional second SIP phone joins at 20 s. | House → Settings → Mobile line |
| House phone already busy | Incoming call skips straight to the second phone (if set) for up to 40 s. | Automatic (`/var/run/slic.state`) |
| Unanswered incoming call | Cut off after 40 s; logged as `missed` and emailed via `house-notify` within ~1 min. | Automatic (`house-notify`) |
| Second incoming call during a live call | Rejected with busy (`AT+CHLD=0`, never `ATH`); active call continues uninterrupted. | Automatic |
| Outgoing local call (`0` + 9 digits, `+94`, `0094`) | Dialled over the SIM from any house phone (RJ11 or SIP). | Automatic |
| Outgoing international call (`00…`, non-`+94`) | Refused with a spoken message ("cannot be completed as dialed"); logged as `REFUSED (rule)`. | Enforced in both `trunkd` and `mobiled` |
| Outgoing call during a fibre outage (on LTE) | Refused with "I'm sorry. All circuits are busy now." (`REFUSED (outage)`); emergency numbers exempt. | Automatic (WAN watch) |
| Both fibre and LTE down | Outgoing calls allowed again (no backup data session left to protect). | Automatic |
| Emergency numbers (`119`, `110`, `1990`, `112`) | Always dialled even when paused or during a fibre outage, unless a mobile call is already in progress (busy). From a SIP phone, see the `#` note in §3. | UCI `mobiletrunk.main.emergency` |
| A listed person dials `880` | The house menu: status by voice, and a modem restart, which was never tried for real (doc 27) | House → Settings → Call your house |

## 2. Ringing

- **Stage 1 (0–20 s):** The RJ11 house phone (`100`) rings immediately.
- **Stage 2 (20–40 s):** If a **Second phone** is chosen under House → Settings →
  Mobile line, that SIP extension joins in while the house phone keeps ringing.
- **Busy house phone:** If the RJ11 handset is already in use, the call goes
  straight to the second phone (if set) for up to 40 s.
- **Home network only:** The second phone only rings while it is registered on
  the main house network (not Guest, not IoT, not away from home).

## 3. Dialling out

- **Allowed local numbers:** `0` followed by 9 digits (`0[1-9]XXXXXXXX`).
  Contacts saved as `+94…` or `0094…` are rewritten to `0…` automatically.
- **Blocked numbers:** International (`00…`) and other non-local patterns are
  refused with a spoken prompt and logged as `REFUSED (rule)`. Both `trunkd`
  and `mobiled` enforce the dial-classification rules.
- **Fibre outage protection:** When the house is running on LTE backup (`WAN lte`),
  regular outgoing calls are refused with *"I'm sorry. All circuits are busy now."*
  so a voice call does not knock down the backup link. Incoming calls
  still ring normally. If both fibre and LTE are down (`WAN none`), outgoing
  calls are allowed.
  *Update 2026-12-22:* the backup is real LTE since 2026-12-20, and there the one
  call tested (incoming, 96 s) stayed on LTE and didn't disturb the data
  (doc 23 §8). So the reason for this rule may be gone. It's still in place: one
  incoming call isn't enough proof, and outgoing calls on LTE weren't tested.
- **Emergency numbers:** `119`, `110`, `1990`, and `112` always go out (even
  when the trunk is paused or during a fibre outage), unless a mobile call is
  already up, in which case you hear busy.

> **SIP phones, `#` (found and repaired 2026-12-24):** up to `slic-fxs` 2026.10.11-r7 a dialplan rule
> cut the last digit off a number sent without `#`, emergency numbers included. The router's dialplan
> is repaired and r8 is installed, so no `#` is needed. No call from a SIP phone has tried it yet. A
> rebuilt router needs r8 or later, or the fault is back. The house phone (`100`) was never affected.

> **Emergency caveat:** A real emergency call has never been placed in testing. Routing was proven only up to the modem command (dry run).

## 4. Settings

- **In LuCI (Admin / root):** House → Settings → **Mobile line** lets you:
  - Choose the **Second phone** (`None` or any LAN SIP extension from
    `/etc/asterisk/pjsip_accounts.conf`). Changes take effect on the next call.
  - Set **Direct-dial family numbers** (`mobiletrunk.main.direct_allow`, up to
    16 numbers; `+94`, `0`, and 9-digit formats normalize automatically). When
    an allow-listed caller rings the SIM, the trunk answers and—once
    `StasisStart` arrives on the external-media channel—plays the voice prompt
    *"Extension… \<beep\>"* (`sound:extension`, `sound:beep`). The caller has
    **10 s** for the first digit (**4 s** between digits, or `#` for immediate
    fallback) to enter an internal extension:
    - `100` → `Local/ring@slic-in/n` (RJ11 handset)
    - `2XX` → `Local/2XX@mobile-direct/n` (`PJSIP/2XX`, via `[mobile-direct]`)
    - `8XX` → `Local/8XX@house-local/n` (custom extensions in `/etc/asterisk/extensions_local.conf`, e.g. `810`/`811`/`812`/`820`)
    - Any other digits or timeout → `Local/s@mobile-ring/n` (normal house ring).
    While ringing the extension, the caller hears *"Please hold while I try that
    extension"* followed by ringback (issued as separate single-URI ARI
    playbacks so instant-answer `8XX` AudioSocket apps cancel both cleanly
    before bridging). Strict toll-fraud isolation: `[house]` is never dialed, so
    an external caller can never dial back out.
    Callers not on the allow-list ring normally without being answered.
- **The house menu, `880`** (from `mobiletrunk` 2026.12.24-r1): a listed
  family number can press `880` at the prompt, and a SIP phone can dial it. When the menu is off,
  nobody has a PIN, or its program is gone or stuck, `880` rings the house phone. Everything else:
  doc 27.
- **SSH-only controls:**
  - **Pause / resume the mobile trunk:**
    ```sh
    uci set mobiletrunk.main.enabled=0 && uci commit mobiletrunk
    # resume:
    uci set mobiletrunk.main.enabled=1 && uci commit mobiletrunk
    ```
    While paused, incoming SIM calls are ignored (not rung on the house phones)
    and regular outgoing calls are refused (`REFUSED (paused)`). Emergency
    numbers still go out.
  - **Change the emergency list:** Edit `list emergency` in
    `/etc/config/mobiletrunk` (2–6 digits, max 8 entries), then run
    `trunk-setup apply` to regenerate `/etc/asterisk/extensions_mobiletrunk.conf`
    and reload the dialplan.
  - **Disable / remove the mobile trunk:**
    ```sh
    trunk-setup off
    ```
    Then run a graceful Asterisk restart (`asterisk -rx "core restart gracefully"`)
    when no calls are active so Asterisk drops the outbound ARI reconnect thread.

## 5. Where calls show

- **House → Calls** (not published): Shows both **House** (internal/SIP) and **Mobile**
  calls in one table, newest first, with a **Line** column. Forwarded mobile
  calls show ` (forwarded)` after the result.
- **Call log file:** `mobiled` appends rows to `/srv/log/mobiletrunk/calls.csv`
  (local wall-clock time). If `/srv` is unavailable, `mobiled` logs the row to
  syslog as a fallback and continues handling calls.
- **Missed calls:** Unanswered incoming calls trigger
  `house-notify notice missed-call 0 …` and arrive by email within about a
  minute.

## 6. Architecture & runtime notes

- Three small C programs, event-driven with zero polling when idle (<1 MB RSS
  each on the router), and since 2026.12.24-r1 a fourth, `housecall` (below; its
  memory use on the router isn't measured):
  - `mobiled` (router): owns `/dev/ttyUSB0`, `adb`, `/tmp/mobile-call`,
    `/srv/log/mobiletrunk/calls.csv`, WAN state, and post-call LTE recovery.
    Listens on `127.0.0.1:4581`.
  - `trunkd` (router): Asterisk outbound ARI WebSocket app (`mobiletrunk`) on
    `127.0.0.1:4582`; holds call logic and bridges AudioSocket media.
  - `modemaudio` (modem `/mnt/userdata/trunk/modemaudio`, static ARM): started
    only during calls; dynamically resolves ALSA card `"saudiolte"` via
    `/proc/asound/card*/id` (since `saudiolte` and `saudiovoip` can swap card 2
    and card 3 across modem reboots), bridges it to AudioSocket TCP
    `127.0.0.1:4580` over `adb forward`, guards playback writes with
    `pcm_wait(pb, 20)` so DMA stalls never starve capture, and paces
    `pcm_stop` / `mixer_set(0)` teardown to avoid exhausting the modem's 4-slot
    SIPC control ring (`sblock 5-10`). Runs a cellular-tuned Goertzel DTMF
    detector (`51 ms` release debounce, `INDTMF <digit>` on `stdout`, shown as `INDTMF ?` in the log, latched
    tone squelched from raw PCM); `trunkd` uses `INDTMF` for direct-dial
    extension entry and forwards bridged `INDTMF` via ARI
    `POST /channels/{id}/dtmf` so `8XX` AudioSocket apps (e.g. `820`) and
    `rfc4733` SIP endpoints receive clean out-of-band DTMF events.
  - `housecall` (router): the house menu on `880`; takes the call from Asterisk
    over AudioSocket on `127.0.0.1:4583` (doc 27). While the menu is open it
    renews a small "ready" file every 4 s.
- **Keys pressed while `880` is still being connected** (from 2026.12.24-r1) are kept and passed on
  once it answers (up to 9 keys, for any `8XX`), so a PIN typed straight after
  `880` doesn't lose its first digits.
- **The 4G re-dial after a call** (30 s later, if 4G is down) is skipped while
  a modem restart is running (from 2026.12.24-r1).
- **LTE watchdog pause:** `mobiled` touches `/tmp/mobile-call` (`MOBILED_FLAG`)
  for the duration of each call; `/usr/sbin/lte-standby` checks
  `MOBILE_CALL_FLAG` (default `/tmp/mobile-call`, ignoring flags older than 2 h)
  so a 5-minute watchdog run never re-dials `wwan` mid-call.
- **Spec note:** Refusal reason `paused` (`REFUSED … paused` on the edge link)
  is included in addition to `busy`, `outage`, and `rule`.

## 7. Troubleshooting

- **Quick health check:**
  ```sh
  trunk-setup status
  ```
  Shows `mobiled`/`trunkd` state (and `housecall` from 2026.12.24-r1, not
  installed yet), dialplan include, edge and ARI WebSocket
  connection state, `modemaudio` sha256 match, flag files, UCI config (with
  7+-digit phone numbers masked), and the last 3 call log rows (masked).
- **Live logs:**
  ```sh
  logread | grep -E 'mobiled|trunkd' | tail -n 40
  ```
  *(Note: OpenWrt ubox `logread` keeps only the last `-e` flag, so pipe to
  `grep -E` when watching both daemons.)* Phone numbers of 7+ digits are masked
  to their last 3 digits in daemon logs.
- **Dry-run mode (never sends `ATD`):**
  ```sh
  touch /tmp/mobiletrunk-dryrun
  # ... test dial ...
  rm /tmp/mobiletrunk-dryrun
  ```
  Logs `dry run: would dial …` and ends the call without touching the cellular
  network. (`mobiled` verifies `lstat()` regular-file + root ownership on the
  dry-run flag. It never reuses `/tmp/mobile-call`: it removes what is there and creates
  its own file, `O_EXCL`; see doc 18 §2f for the reason.)
- **After `slic-asterisk-setup`:** If `slic-asterisk-setup` is re-run from an
  older `slic-fxs` package without `#tryinclude extensions_mobiletrunk.conf`,
  re-run `trunk-setup apply` to restore the include line.

## 8. What wasn't tested yet

- **Dialling an extension from outside, over 4G: only `100` was tried.** It broke when the
  SIM moved to 4G (2026-12-20), because keys no longer come as beeps. Fixed in
  `modemaudio` (package 2026.12.23), and short presses work in live calls. A long
  hold was counted several times in 2 of 9 calls. Package 2026.12.23-r4 has a new
  rule for that, which no call has proven yet. The other keys and a weak signal
  weren't tried (doc 25 §5).
- A real emergency call (dry-run routing only; see caveat in §3).
- The house menu on `880`: never called over 4G, and not installed (doc 27).
- An outgoing call since the SIM moved to LTE (2026-12-20). An **incoming** one
  was tested on 2026-12-22: 96 s, answered on the house phone, sound fine both
  ways, and it stayed on LTE (doc 23 §8).
- Remaining optional G3 / follow-up live checks:
  - Re-verify `calls.csv` `ext=204` attribution on a normal (non-direct-dial)
    incoming call after the `caller.number` fix.
  - Withheld caller ID, second incoming caller (`AT+CHLD=0`), and simulated
    `WAN lte` outage / dry-run `119` checks.
- Modem behaviour when `ATH` runs with a waiting or held call, real `ATD`/`ATA`
  error replies, and cold `adb` server startup latency.
