# 12 — Home PBX: setup, configuration and connecting devices

Written 2026-10-11. The hands-on companion to
[11-pbx-asterisk.md](11-pbx-asterisk.md): doc 11 explains *how it works*,
this one is *what to type*. It covers installing the PBX from nothing,
every setting you're likely to change and where it lives, connecting
softphones, desk phones and programs, and what to check when something
doesn't work. §9 records exactly how it was set up on this router.

You need the phone port working first (doc 09 §10: the `slic-fxs` and two
kmod packages installed, dial tone on lifting the handset).

---

## 1. What you end up with

| Number | Rings / does |
|---|---|
| **100** | the analog phone on the RJ11 jack |
| **201, 202, 203** | SIP logins for LAN devices (more on request, §4.2) |
| **600** | echo test |
| **601** | "hello world" announcement |
| **800** | your program (AudioSocket app, §5.4) |

Anyone can call anyone: the handset dials `201#` to ring a softphone, a
softphone dials `100` to ring the handset. Nothing is reachable from the
internet (§4.7).

---

## 2. Install from nothing

On the router, as root:

```sh
apk update                                  # refresh the package lists first
APP=192.168.1.20:9092 slic-asterisk-setup   # APP = the PC that will run your app (optional)
```

What happens and how long it takes:

1. `apk add` installs the Asterisk package set from the official OpenWrt
   telephony feed; it depends on your connection (not timed). The setup script
   includes `asterisk-res-websocket-client`, which ARI needs even though the
   `asterisk-res-ari` package does not pull it in on this release. Since
   `slic-fxs` r6 the list also has `asterisk-app-stasis` (the `Stasis()`
   dialplan application an ARI route calls) and `asterisk-cdr-csv` (call
   history). r6 then makes `/etc/asterisk` enterable for the `asterisk`
   user and creates the log and `cdr-csv` folders, the two things a factory
   reset left broken here (§8.1).
2. It finds the router's LAN address from the firewall zone named `lan`.
3. It writes `/etc/asterisk/pjsip.conf`, `extensions.conf`, `rtp.conf`,
   selects Sri Lanka's call-progress tones, and creates the three SIP
   logins with random 20-character passwords.
4. It starts Asterisk (and enables it at boot), restarts the phone daemon,
   and prints:

```
SIP server: 192.168.1.254 port 5060 (UDP or TCP), LAN only. Accounts:
  user 201  password …
  user 202  password …
  user 203  password …
Dial 100 for the RJ11 phone, 600 echo test, 601 hello-world, 800 AudioSocket app (…).
```

Those passwords are the only copy you'll be shown; they stay in
`/etc/asterisk/pjsip_secrets.conf` (§4.2 shows how to read one again).

**Check it worked** (each should succeed):

```sh
pidof asterisk                                   # a process id
netstat -lnup | grep 5060                        # bound to the LAN address only
asterisk -rx "pjsip show endpoints"              # 201 202 203 listed
ls -l /var/run/slic.ctl                          # prw--w---- root asterisk
```

Then lift the handset and dial **601** (wait 3 s, or press **#**): you
should hear "hello world … goodbye", then a busy tone.

The script is safe to re-run at any time: it keeps your passwords, your
app address and your own files, and saves any config file it replaces as
`*.bak-DATE`.

---

## 3. Everyday commands

| Want to | Command (on the router) |
|---|---|
| Is it running? | `/etc/init.d/asterisk status`, `/etc/init.d/slic status` |
| Restart | `/etc/init.d/asterisk restart` (drops calls in progress) |
| Who is logged in? | `asterisk -rx "pjsip show contacts"` |
| Calls in progress | `asterisk -rx "core show channels"` |
| Live console (Ctrl-C to leave; Asterisk keeps running) | `asterisk -rvvv` |
| Phone line state | `cat /var/run/slic.state` |
| Phone daemon log (digits heard, calls, drops) | `logread -e slicctl` |
| Asterisk log | `tail -f /var/log/asterisk/messages.log` |
| Reload the dialplan after editing it | `asterisk -rx "dialplan reload"` |
| Reload SIP settings | `asterisk -rx "module reload res_pjsip.so"` |
| Ring the handset from the router (test) | the call-file recipe below |

**Two log traps:** Asterisk's log timestamps are **UTC** (this OpenWrt has no
time-zone data for Asterisk; `logread` shows local time), and
`/var/log` lives in RAM, so the Asterisk log is gone after a reboot.
Doc 13 §3.3 fixes both: `apk add zoneinfo-asia` (Asterisk reads
`/etc/localtime`) and `astlogdir => /srv/log/asterisk`. *Update
2026-11-17:* this router has both fixes, so its log is
`/srv/log/asterisk/messages.log`, stamped in local time.

Ring the handset with a test caller ID and connect the answer to the echo
test (pick up, hear yourself):

```sh
f=/var/spool/asterisk/tmp/test.call
printf 'Channel: Local/100@house\nCallerID: "Test Call" <0112345678>\nContext: house\nExtension: 600\nPriority: 1\nMaxRetries: 0\nWaitTime: 50\n' > $f
chown asterisk:asterisk $f && mv $f /var/spool/asterisk/outgoing/
```

(`channel originate` in the console doesn't exist here: its module isn't
packaged. Call files do the same job. Never put a `;` in one: it starts a
comment.)

### 3.1 In the browser (LuCI)

With `luci-app-slic-fxs` installed (doc 16 §2), **Services → Phone** in
the router's web interface shows most of the table above on one page:
- the line's state and its recent events;
- whether Asterisk runs;
- which phones are registered, and from where;
- the calls in progress;
- recent problems from Asterisk's log.

The **Accounts** tab lists the SIP logins, shows a password on request,
and adds, re-keys or removes one (§4.2). The **Phone line** tab edits
`/etc/config/slic` (§4.3). The dialplan still needs SSH. Doc 16 has every
field, where each value comes from, and what a refresh costs the router.

---

## 4. Configuration

### 4.1 Where everything lives

The rule: **files the setup writes, it may rewrite; files you own, it never
touches.** If you edit a setup-written file by hand, your edit lasts until
the next `slic-asterisk-setup` run (the old file is kept as `*.bak-DATE`).

| File | Written by | Holds |
|---|---|---|
| `/etc/config/slic` | you (uci) | the phone line: AudioSocket address, dialling timeout, caller-ID format |
| `/etc/asterisk/pjsip.conf` | setup | SIP transports (LAN address), the LAN-only ACL, account templates |
| `/etc/asterisk/pjsip_accounts.conf` | setup | one block per SIP login (generated from the secrets file) |
| `/etc/asterisk/pjsip_secrets.conf` | setup, keeps existing passwords | the passwords; mode 0600, **never copy it into git** |
| `/etc/asterisk/extensions.conf` | setup | the numbering plan (dialplan) |
| `/etc/asterisk/rtp.conf` | setup | audio ports 10000–10199 |
| `/etc/asterisk/indications.conf` | setup adds `[lk]` and sets `country=` | ringback / busy / congestion tones |
| **`/etc/asterisk/extensions_local.conf`** | **you** | your own numbers (§4.5) |
| **`/etc/asterisk/pjsip_local.conf`** | **you** | your own SIP settings (§4.6) |
| `/usr/share/slic/asterisk/` | the `slic-fxs` package | the templates the setup copies from |
| `/etc/asterisk/asterisk.conf` | you (once) | on this router: `astlogdir => /srv/log/asterisk`, with `(!)` removed from `[directories]` so it takes effect (doc 13 §3.3) |
| `/etc/asterisk/cdr.conf` | package, `usegmtime=no` set by you | call history (CDR) format; needs `asterisk-cdr-csv` installed (doc 13 §3.3) |

**Which of these a LuCI backup keeps:** only files that a package declares
as its configuration (`asterisk.conf`, `pjsip.conf`, `extensions.conf`,
`rtp.conf`, `indications.conf`, `cdr.conf`, `ari.conf`, `http.conf`,
`/etc/config/slic`). The account files and both `*_local.conf` files belong
to no package, so a backup skips them **unless they're listed in
`/etc/sysupgrade.conf`** (§8.1). `sysupgrade -l` prints what the next
backup will contain.

### 4.2 SIP logins (accounts)

Logins are numbers from **200 to 299** (the dialplan routes `2XX` to them).
Since `slic-fxs` r7, one command manages them, without restarting Asterisk:
calls in progress carry on, and a new login works at once. It is the same
code the setup and the LuCI page use.

```sh
slic-accounts list            # the extensions (no passwords)
slic-accounts show 201        # one account's password
slic-accounts add 206         # new account, random 20-character password (printed)
slic-accounts reset 202       # new password for 202 (printed); the phone must be updated
slic-accounts remove 205      # delete 205: its phone is logged out, calls to 205 fail

# new passwords for everyone (every device must be updated!)
slic-asterisk-setup --no-apk --new-passwords
```

Or in the browser: **Services → Phone → Accounts** (doc 16 §1.4). Before
r7, adding meant `ACCOUNTS="204 205" slic-asterisk-setup --no-apk` (that
still works) and removing meant editing `pjsip_secrets.conf`; both
restarted Asterisk.

**Don't edit the two account files by hand.** `pjsip.conf` pulls them in
with `#tryinclude`, which **silently skips a file Asterisk can't read**. A
`pjsip_accounts.conf` that isn't world-readable (it's owned by root, and
Asterisk runs as `asterisk`) unloads *every* account at the next reload,
with no error. That happened once during development (doc 16 §4.2).
`slic-accounts` sets both modes itself: 0644 for the accounts, 0600 and
owner `asterisk` for the secrets.

Each login allows **2 devices at once** (`max_contacts=2`), e.g. a phone
and a laptop with the same account; both ring. Caller ID for an account is
"Ext 2xx"; the handset shows it on incoming calls.

### 4.3 The phone line (`/etc/config/slic`)

```sh
uci set slic.main.dial_timeout=4; uci commit slic; /etc/init.d/slic restart
```

Or in LuCI: Services → Phone → Phone line, then Save & Apply (§3.1). Either
way the daemon restarts (about 2 s, and a call in progress is cut off).

**Before `slic-fxs` r6, `reload` didn't apply many changes.** procd compares
the daemon's environment without the last 4 bytes of each entry, so a change
like 3 → 4 never restarted it; `restart` always worked. Doc 16 §4 has the
details.

| Option | Default | What it does | Recommendation |
|---|---|---|---|
| `dial_timeout` | `3` | seconds without a key press that end dialling; `#` dials at once | 3; raise to 4–5 if you dial slowly and get cut off |
| `cid_format` | `bell` | caller ID: `bell` (after 1st ring), `v23`, `dtmf` | `bell`: the only one confirmed on the Uniden |
| `audiosocket` | `127.0.0.1:4573` | where the daemon takes Asterisk's audio connections; `off` = no calls | leave it; never put it on a LAN address |
| `clk_switch`, `spi_hz`, `enabled` | | hardware (doc 10 §3.4) | leave |

### 4.4 Numbers and timing in `extensions.conf`

The `[globals]` block at the top:

| Setting | Default | Meaning |
|---|---|---|
| `PHONE_RING_SECS` | `45` | how long the handset rings before the caller gets "no answer" |
| `AUDIOSOCKET_APP` | from `APP=` | where 800 sends calls; change with `APP=host:port slic-asterisk-setup --no-apk` |
| `SLIC_*` | | how Asterisk reaches the phone daemon; don't change |

A SIP extension rings for **30 s** (`Dial(PJSIP/${EXTEN},30,…)`). To change
either time permanently, edit `/usr/share/slic/asterisk/extensions.conf`
too, or the next setup run puts it back (and a package upgrade replaces
that template; keep a note).

### 4.5 Your own numbers (`extensions_local.conf`)

Lines at the top of this file join the `[house-local]` context, which every
caller (handset and SIP) can reach. Built-in numbers win over yours if both
exist. After editing: `asterisk -rx "dialplan reload"`.

```
; play a beep (tested 2026-10-11)
exten => 699,1,Answer()
 same => n,Playback(beep)
 same => n,Hangup()

; short code: 9 rings account 201
exten => 9,1,Goto(house,201,1)

; a second app on another PC (same pattern as 800)
exten => 801,1,Answer()
 same => n,Set(UUID=${SHELL(cat /proc/sys/kernel/random/uuid):0:36})
 same => n,AudioSocket(${UUID},192.168.1.50:9093)
 same => n,Hangup()
```

Only `699` was tried live; the other two use the same building blocks as
the built-in numbers. On the handset, a one-digit number like `9` dials
after the 3 s pause, or press `9#`.

**Watch out:** the handset can't dial numbers containing letters, and
`System()`/`SHELL()` run as user `asterisk` on the router: never pass
caller-supplied text to them without `FILTER()` (doc 11 §4).

### 4.6 Your own SIP settings (`pjsip_local.conf`)

For anything the generated accounts don't cover. Example: a device that
only does G.711 and wants a fixed caller name:

```
[210](lan-endpoint)
auth=210-auth
aors=210
allow=!all,ulaw
callerid="Kitchen" <210>
[210](lan-aor)

[210-auth]
type=auth
auth_type=userpass
username=210
password=CHANGE-ME-to-something-long
```

Then `asterisk -rx "module reload res_pjsip.so"`. Keep the file private
(`chmod 600`, `chown asterisk:asterisk`) if it holds passwords. Don't reuse
a number the setup generates (201–203 or any in `ACCOUNTS`).

### 4.7 What keeps it off the internet (don't undo these)

| Guard | Where |
|---|---|
| SIP listens on the LAN address only | `pjsip.conf` transports |
| SIP requests only from the LAN subnet and the router itself | `[lan-only]` ACL in `pjsip.conf` |
| The firewall rejects all input from the internet | firewall zone `wan` (`input REJECT`) |
| Every device must log in with a 20-character password | `pjsip_secrets.conf` |

**Never port-forward 5060 or 10000–10199.** The audio ports listen on all
addresses; the firewall is the only thing keeping them off the WAN. To use
the PBX away from home, the safe route is a VPN into the LAN (e.g.
WireGuard), not a port forward. Not set up yet.

### 4.8 Tones

```sh
TONES=uk slic-asterisk-setup --no-apk    # any [xx] section in indications.conf
```

Default `lk`: Sri Lanka's values from ITU's E.180 tone list (doc 11 §2).
They're what SIP callers and the handset hear as ringback and busy.
The handset's dial and busy tones come from the phone daemon, which uses
Sri Lanka's values whatever `TONES` says (425 Hz; `tone_frame()` in
`slicctl.c`).

---

## 5. Connecting devices

### 5.1 A softphone on a mobile phone

Apps: **Linphone** (free, open source) or **Zoiper** (free tier), Android
or iOS. The phone must be on your home Wi-Fi (the same LAN, not a guest
network: the ACL only admits the LAN subnet).

| Field (names vary by app) | Value |
|---|---|
| Username / SIP user / extension | `201` |
| Password | from `grep -A3 '201-auth' /etc/asterisk/pjsip_secrets.conf` |
| Domain / server / registrar | the router's LAN address, e.g. `192.168.1.254` |
| Port | `5060` |
| Transport | **UDP** (TCP also works) |
| Outbound proxy, STUN, ICE, TURN | **off / empty** (it's all on one LAN) |
| Codecs | G.722, PCMU (μ-law), PCMA (a-law); others off |
| DTMF | RFC 2833 / RFC 4733 (sometimes "out-of-band") |
| Encryption (SRTP/TLS) | off (not configured on the PBX) |

**Check:** on the router, `asterisk -rx "pjsip show contacts"` shows
`201/sip:201@<phone's IP>… Avail`. Then dial `100` from the app: the handset
rings and shows "201". From the handset, dial `201#`: the app rings.
*Verified 2026-10-11 with a softphone on a mobile over Wi-Fi: both
directions, two-way audio.*

Mobile apps may sleep: an app that isn't kept running may not ring for
incoming calls (wake-up push notifications need the app maker's cloud
service; not set up). Calling out always works.

### 5.2 A softphone on a PC

Same settings (Linphone desktop, MicroSIP on Windows, Zoiper). If calls
*from* the PC work but calls *to* it don't ring, the PC's firewall is
dropping the router's INVITE. On Ubuntu with ufw:
`sudo ufw allow from <router LAN IP> proto udp` (inferred, not yet tested
on this setup).

### 5.3 A desk IP phone or an analog phone adapter (ATA)

Same fields as §5.1, in the device's web page (often "Account 1": SIP
server, SIP user ID, authenticate ID = same number, password). Turn off
NAT traversal / STUN. Not tested yet; any standard SIP device should work.

### 5.4 A program or an AI agent

Two ways in:

| Way | When | How |
|---|---|---|
| **AudioSocket via 800** | you want raw audio and no SIP stack | listen on TCP, run `APP=yourhost:port slic-asterisk-setup --no-apk`, dial 800. Protocol and traps in doc 11 §8; template `fxs/tools/audiosocket_demo.py` |
| **As a SIP account** | your program should call out, be called by number, or get clean keypress events | give it an account (`ACCOUNTS=204 …`); it behaves like a softphone. Template `fxs/tools/sip_bot.py` (below) |

**AudioSocket sample** (beep, then your voice back 1 s later):

```sh
python3 fxs/tools/audiosocket_demo.py --listen 0.0.0.0:9092
# then dial 800 on the handset
```

**SIP sample: `fxs/tools/sip_bot.py`.** A complete SIP phone in one Python
file with no dependencies (Python 3.10+; works on 3.14, which dropped the
`audioop` module that older pure-Python SIP libraries need). It does what
any SIP app does, so it's the place to read how the pieces fit: log in
(REGISTER with the password challenge), answer or place calls (INVITE /
ACK / BYE), describe its audio (SDP), send and receive 20 ms G.711 audio
packets (RTP), and read keypresses (RFC 4733).

```sh
export SIP_PASSWORD=…          # grep -A3 '202-auth' /etc/asterisk/pjsip_secrets.conf
# answering machine: beep, parrot, records each call to sip-<id>.wav;
# keypad presses are printed and '#' hangs up
python3 fxs/tools/sip_bot.py --server 192.168.1.254 --user 202 listen
# notifier: ring the RJ11 phone, play a chime (or --play msg.wav), hang up
python3 fxs/tools/sip_bot.py --server 192.168.1.254 --user 202 call 100
python3 fxs/tools/sip_bot.py --server 192.168.1.254 --user 202 call 100 --play msg.wav
```

*Verified 2026-10-11:* logged in as 202; called 601 and recorded "hello
world … goodbye"; called `601#`; answered a call from the router and
recorded it. Not yet tried: `call 100` (rings the handset).

What each sample is a starting point for:

| Idea | Start from | Add |
|---|---|---|
| doorbell / server alert rings the phone | `sip_bot.py call 100 --play alert.wav` | text-to-speech to make the WAV (e.g. `espeak-ng -w out.wav` then convert to 8 kHz) |
| answering machine / voicemail | `sip_bot.py listen` | play a greeting instead of the parrot; it already records |
| phone menu ("press 1 for…") | `sip_bot.py listen` | act on the printed keys (SIP callers; the RJ11 handset's keys travel as tones, doc 11 §6) |
| AI voice agent | either sample | speech-to-text on what arrives, a model, text-to-speech into the outgoing buffer; 8 kHz audio (doc 11 §8.1); echo (doc 11 §7) |

For something bigger than a sample, use a maintained SIP stack instead of
growing this one (none of these was tried with this PBX yet):
**pjsua2** (PJSIP's C++/Python API, the same SIP library Asterisk uses),
**baresip** (small command-line SIP client, scriptable), **liblinphone**
(the engine inside Linphone). Voice-AI frameworks with a SIP connector can
log in as an account the same way.

### 5.5 Something on the other side of the router (a different subnet)

Only the LAN subnet is admitted. A device on another VLAN or a guest Wi-Fi
is rejected before it can log in. Widening that means adding a `permit=`
line to `[lan-only]` in `pjsip.conf` (and re-applying it after each setup
run) plus a firewall rule; think about who else is on that network first.

### 5.6 ARI control from a host PC

A host-PC application can control Asterisk on the router through ARI; the
application does not need to run on OpenWrt. ARI is a control API, separate
from the AudioSocket media path used by the RJ11 handset (§5.4 / doc 11 §8).
Use REST at `https://polarsip.example.net/ari` and the event WebSocket at
`wss://polarsip.example.net/ari/events?app=<app-name>`.

#### Install the required module package

The setup script installs `asterisk-res-websocket-client`, which this
OpenWrt feed does not pull in as a dependency of `asterisk-res-ari`. Without
it, ARI modules may fail to load with an undefined WebSocket-client symbol.
It also installs `asterisk-chan-rtp`, which provides the `UnicastRTP` channel
type required when a host app requests ARI `externalMedia`. ARI can respond
normally while external-media channel creation still fails if this package
is missing. If using an older copy of the setup script, install both:

```sh
apk update
apk add asterisk-res-websocket-client asterisk-chan-rtp
```

After installing the package and editing the configs below, restart Asterisk
so `autoload=yes` can load the WebSocket client and ARI modules. Schedule the
restart when no call is active.

#### Enable ARI with a private credential

In `/etc/asterisk/http.conf`, keep the built-in HTTP service on loopback
because Nginx is on the same router:

```ini
[general]
enabled = yes
bindaddr = 127.0.0.1
bindport = 8088
```

In `/etc/asterisk/ari.conf`, enable ARI and create a dedicated non-read-only
user only if the app needs to control calls. Generate a SHA-512 crypt hash
interactively on a trusted workstation (for example, `mkpasswd -m sha-512`;
install the `whois` package on Debian if needed), then put the hash—not the
plaintext—in the `password` field:

```ini
[general]
enabled = yes
; For browser clients, allow only the exact origin that serves the UI.
allowed_origins = https://app.example.test

[ari-client]
type = user
read_only = no
password = <interactive SHA-512-crypt hash>
password_format = crypt
```

Use a unique password, keep `/etc/asterisk/ari.conf` private, and never commit
this file, its hash, or a client secret. CORS `allowed_origins` applies to
browser origins; it is not authentication. Do not embed ARI credentials in
browser JavaScript.

#### Proxy HTTPS and WebSockets through Nginx

In the TLS server block for `polarsip.example.net`, proxy to Asterisk's local
HTTP listener. The key WebSocket requirement is `proxy_http_version 1.1`:

```nginx
location / {
    proxy_pass http://127.0.0.1:8088;
    proxy_http_version 1.1;
    proxy_set_header Host $host;
    proxy_set_header X-Real-IP $remote_addr;
    proxy_set_header X-Forwarded-Proto https;
    proxy_set_header Upgrade $http_upgrade;
    proxy_set_header Connection "upgrade";
}
```

Keep the certificate/key directives in the existing TLS server block. On
OpenWrt, validate the active UCI-generated config with
`nginx -t -c /etc/nginx/uci.conf`, then run `/etc/init.d/nginx reload`.
The generic `nginx -t` may look for a nonexistent `/etc/nginx/nginx.conf`.
Keep port 8088 bound to loopback and restrict HTTPS access to the trusted LAN
or VPN; do not expose the ARI API directly to the internet.

#### Verify before connecting the app

After the Asterisk restart, check that `res_websocket_client.so`, `res_ari.so`,
`res_ari_events.so`, and the other `res_ari_*.so` modules report `Running`:

```sh
asterisk -rx "http show status"
asterisk -rx "module show like websocket_client"
asterisk -rx "module show like ari"
asterisk -rx "module show like chan_rtp"
asterisk -rx "core show channeltypes" | grep UnicastRTP
curl -i http://127.0.0.1:8088/ari/asterisk/info
curl -i https://polarsip.example.net/ari/asterisk/info
```

Without credentials, both API requests should return **401 Unauthorized**
with `WWW-Authenticate: Basic realm="Asterisk REST Interface"`. That proves
the route is active and protected; 404 indicates ARI did not load or the URL
is wrong. An unauthenticated WebSocket-upgrade attempt should also reach Asterisk and
receive an auth challenge:

```sh
curl -i --http1.1 \
  -H 'Connection: Upgrade' \
  -H 'Upgrade: websocket' \
  -H 'Sec-WebSocket-Version: 13' \
  -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' \
  'https://polarsip.example.net/ari/events?app=probe'
```

A successful authenticated WebSocket client must complete the upgrade (HTTP
101). Use the app's secret store or a server-side environment variable for
credentials; never put the password in a URL, shell history, or browser bundle.

---

## 6. Test checklist (after installing or changing things)

| # | Do | Expect |
|---|---|---|
| 1 | lift the handset | dial tone |
| 2 | dial `601` | "hello world … goodbye", then busy tone (425 Hz, 0.75 s on/off) |
| 3 | dial `600#` | instructions, then your own voice |
| 4 | test call (§3) | handset rings, "Test Call 0112345678" shown; answer = echo test |
| 5 | test call, don't answer, set `WaitTime: 8` | ringing stops after ~8 s |
| 6 | softphone dials `100` | handset rings with "201" |
| 7 | handset dials `201#` | softphone rings; handset hears the double "brr-brr" ringback |
| 8 | handset dials `800#` with your app running | your app answers |
| 9 | ARI checks in §5.6, including the HTTPS REST route | modules are `Running`; unauthenticated REST probe returns 401, not 404 |

After each, `logread -e slicctl | tail` should end with `0 frames dropped`.

---

## 7. When something doesn't work

| Symptom | Likely cause | Check / fix |
|---|---|---|
| Asterisk isn't running, and starting it changes nothing | `/etc/asterisk` is closed to the `asterisk` user (mode 700, e.g. after a backup restore) | run it in the foreground: `asterisk -U asterisk -f -vvv` ends with `'modules.conf' invalid or missing … ASTERISK EXITING!`. Fix: `chmod 755 /etc/asterisk` (§8.1) |
| Asterisk runs, but `module show like res_rtp_asterisk` lists nothing | Asterisk was installed by hand with a different package set, so packages the dialplan needs are missing (23 of the setup's 28 here: call audio, the AudioSocket channel, `System()`, `SHELL()`, codecs, prompts) | `apk update`, then re-run `slic-asterisk-setup` (without `--no-apk`) |
| Dial tone, but any number gives busy tone at once | Asterisk not running, or the dial hook failed | `logread -e slicctl \| tail` (`dial hook failed`, `cannot place a call`); `pidof asterisk` |
| Digits not heard (log shows no `digit` lines) | phone in pulse mode; very weak keypad | set the phone to tone (DTMF) dialling; doc 10 §8 |
| Number dialled too early | you paused > 3 s | dial faster, end with `#`, or raise `dial_timeout` |
| "That is not a valid extension" | number not in the plan | §1, §4.5 |
| You hear your own voice faintly on a softphone | line echo from the analog phone side; the driver cancels it since kmod r3. Check `ec=Y` in `/sys/module/mt7621_pcm_raw/parameters/` | doc 11 §7.1 |
| Calls to 100 get busy at once | handset off-hook or line not idle; FIFO permissions | `cat /var/run/slic.state`; `ls -l /var/run/slic.ctl` |
| Softphone: "registration failed", 401/403 | wrong password or username; device not on the LAN subnet | `tail /srv/log/asterisk/messages.log` (doc 13; `/var/log/asterisk/` on a stock setup) (`Failed to authenticate` = password; `Not match Endpoint ACL` = wrong network) |
| ARI `/ari/asterisk/info` returns 404 | ARI module failed to load; the WebSocket client package may be missing | `apk add asterisk-res-websocket-client`, restart Asterisk, then check `module show like ari` and the loader log for missing symbols |
| ARI REST works but WSS events do not connect | Nginx is proxying upstream as HTTP/1.0 | add `proxy_http_version 1.1` plus the Upgrade/Connection headers in the TLS server's proxy location; test and reload Nginx (§5.6) |
| Softphone registered, but no audio | codec mismatch, or a firewall on the device | enable PCMU/PCMA; `asterisk -rvvv` during the call |
| Softphone doesn't ring on incoming calls | app asleep (mobile), PC firewall | keep the app open; §5.2 |
| One-way audio between softphone and handset | the device sends to a wrong address (STUN on) | turn STUN/ICE off |
| Extension 800: call drops after ~2 s | your app isn't sending audio continuously | send silence frames every 20 ms (doc 11 §8.1) |
| Softphone: number ending in `#` rejected | (fixed 2026-10-11) softphones send `#` as part of the number | `[from-lan]` drops a trailing `#`. The first rule for that (`_X.#`) also cut the last digit off numbers **without** `#`; repaired in `slic-fxs` 2026.10.11-r8 and, by hand, in the router's dialplan (2026-12-24). With an older package end every number with `#` |
| Call history (`Master.csv`) empty, or times 5:30 h off | no CDR backend installed; no zone file | doc 13 §3.3: `apk add asterisk-cdr-csv zoneinfo-asia` |
| Log: "no local system nameservers" | harmless | — |
| Log: "The canary is no more" | harmless: Asterisk lowered its priority | — |
| A SIP module you just loaded shows `Running` but does nothing (e.g. sngrep gets no HEP) | PJSIP's module table is full: OpenWrt's pjproject allows 32, and this setup uses all of them, so the newcomer can't hook into SIP | `grep 'Unable to register module' /srv/log/asterisk/messages.log`; free a slot (§7.1) |

### 7.1 Watching the SIP messages live (HEP → sngrep)

When a softphone won't register or a call fails, the answer is usually in the
SIP messages themselves. Asterisk can send a copy of every SIP message it
sends or receives to one address on the LAN, wrapped in a UDP packet (the
HEP v3 format). `sngrep` on your PC shows them as a list of calls, each
with a ladder diagram of who sent what.

**Switch it on** (from the repo; the PC needs a fixed address, so give it a
static DHCP lease first):

```sh
# router: send the copies to this PC, UDP port 9060
/usr/bin/ssh root@192.168.1.254 'sh -s -- on 192.168.1.245:9060' < scripts/router_hep.sh
# PC
sudo apt install sngrep
sngrep -L udp:0.0.0.0:9060        # no sudo: it only listens on a UDP port
```

`status` shows what is configured and loaded, and `off` undoes everything. The
script changes `modules.conf` and `hep.conf` (backups go to
`/root/backups/hep-*`) and swaps the modules in the running Asterisk, so
nothing restarts. If `sngrep` stays empty while a phone is active, the PC's
firewall is the next suspect: `sudo ufw allow from 192.168.1.254 to any port
9060 proto udp`. On this PC, ufw's default DROP let the packets through
without a new rule (2026-11-17), probably because of an existing rule.

**What you'll see first: nothing.** Asterisk sends no SIP on its own; it
only answers. So the first entries appear when a softphone registers:
`REGISTER` → `401 Unauthorized` (a challenge with a random nonce) →
`REGISTER` again, now with an `Authorization` line → `200 OK`. This is
digest authentication: the password never crosses the network, only a hash
of it mixed with the nonce.

**What it can't show:**
- **The RJ11 handset.** Extension 100 talks to Asterisk over AudioSocket,
  not SIP, so a call between the handset and 600, 601 or 800 shows nothing.
  A call between the handset and a softphone shows the softphone's half.
- **ARI.** The call agent talks HTTP and WebSocket.
- **Audio.** Only signalling is copied. RTCP call-quality reports would need
  `asterisk-res-hep-rtcp`, which isn't installed.

**The trap: "Running" isn't working.** OpenWrt builds pjproject (Asterisk's
SIP stack) with the stock limit of **32 PJSIP modules**. Asterisk's own
bundled copy raises it to 38, because Asterisk needs more. With this
router's SIP modules all 32 slots were taken, so `res_hep_pjsip` loaded and
showed `Running`, but couldn't hook into SIP and captured nothing. The only
sign is one log line: `Unable to register module HEPv3 Logging Module`.
`router_hep.sh on` therefore gives HEP the slot of `res_pjsip_history` (the
`pjsip set history` debug buffer, which HEP and sngrep replace), and checks
the log for that error after loading. **There are now no spare slots.** Any
new module that hooks into SIP will fail the same quiet way, and after a
restart the loser could be an important one. Run the `grep` from the §7 table
after adding any `asterisk-res-pjsip-*` package.

**Privacy.** Each copy carries the whole SIP message: numbers, names, and
the `Authorization` hash. That hash can only be attacked offline by
guessing, which is hopeless against the setup's random 20-character
passwords. The copies go unencrypted to one LAN address. If you'd rather
not leave that running, switch HEP off between debugging sessions.

**After a restart or a reset.** Both files belong to Asterisk packages.
Once they differ from the package version, a LuCI backup includes them
(`sysupgrade -l` lists them). So take a fresh backup after switching HEP
on or off. `asterisk-res-hep-pjsip` is in `scripts/router-packages.txt`.

**Verified 2026-11-17:**
- **Without the swap:** `res_hep_pjsip` was `Running`, but nothing left the
  router (no conntrack entry for port 9060), and the log had the
  registration error.
- **With history unloaded:** a test `OPTIONS` from the PC and Asterisk's
  `401` reply both arrived at the PC as HEP v3 packets (capture ID 1234, no
  password).
- **After `on` and an Asterisk restart:**
  - the same 116 modules loaded;
  - no new registration error;
  - ARI still answered;
  - the packaged `sngrep` 1.8.3 (built with EEP/HEP support), running as a
    normal user, captured both messages into a pcap.

**Then, with real phones:** 201 (a mobile at .138) and 204 (another
mobile) were given their new passwords and registered, and `sngrep` on the
PC showed their traffic, as confirmed by the user.

**Not tested:** a full router reboot. It loads the same files, but wasn't
done.

---

## 8. Backup, upgrade, removal

**Back up** (contains passwords, keep it private):

```sh
tar czf /root/backups/asterisk-$(date +%Y%m%d).tgz /etc/asterisk /etc/config/slic \
    /etc/smsd.conf /etc/config/system      # SMS + log settings (doc 13)
```

A LuCI backup (System → Backup / Flash Firmware) is **not** the same thing:
on its own it misses the accounts and your own files (§4.1). Add them to
its list once, on the router:

```sh
cat >> /etc/sysupgrade.conf <<'EOF'
/etc/asterisk/pjsip_accounts.conf
/etc/asterisk/pjsip_secrets.conf
/etc/asterisk/pjsip_local.conf
/etc/asterisk/extensions_local.conf
/etc/smsd.conf
EOF
sysupgrade -l | grep -E 'pjsip_|_local|smsd'   # now listed (files that exist)
```

From then on the LuCI backup holds the SIP passwords, so keep it private.

**Upgrade the phone package** (new `slic-fxs` build): `apk add
--allow-untrusted /tmp/slic-fxs-*.apk`. This updates the daemon, the
templates and the setup script; your `/etc/asterisk` is untouched until you
re-run `slic-asterisk-setup --no-apk` to apply new templates.

**Before an OpenWrt upgrade**, check doc 27 §5.2 (a newer procd would kill a running modem
restart). **After an OpenWrt upgrade**: rebuild the kmods for the new kernel (doc 09
§10), `apk update`, then re-run `slic-asterisk-setup` (reinstalls the
Asterisk packages if the upgrade dropped them). After a factory reset, §8.1.

**Turn the PBX off** (phone port keeps working as before, without dialling
out): `/etc/init.d/asterisk stop; /etc/init.d/asterisk disable`.

**Remove it**: stop and disable as above, then `apk del` the `asterisk*`
packages (list them with `apk list -I | grep ^asterisk`). `/etc/asterisk`
stays behind; delete it yourself if you want the passwords gone.

### 8.1 After a factory reset (update 2026-11-05)

What happened here: the router was reset to factory settings and moved to
OpenWrt 25.12.6. The LuCI backup was restored and Asterisk was reinstalled.
Asterisk then never stayed up. Three separate things had gone wrong, and the
first one hid the other two.

1. **The restore closed the config folder.** The backup was restored before
   Asterisk was installed (its `ari.conf` dates from 14:40, the package from
   18:30). So the restore created `/etc/asterisk` itself, mode `0700`, root
   only, and the later package install didn't change it. Asterisk reads
   `asterisk.conf` as root, switches to user `asterisk`, and from then on
   can't open a single file. It stops with `'modules.conf' invalid or missing`
   → `Module initialization failed. ASTERISK EXITING!`. At boot that line goes
   only to the system log, and nothing restarts the service, so all you see
   is "not running". **Fix:** `chmod 755 /etc/asterisk`. The setup does this
   on every run since `slic-fxs` r6.
2. **The backup had no accounts.** It held the package config files but not
   `pjsip_accounts.conf`, `pjsip_secrets.conf` or `extensions_local.conf`
   (§4.1), so every SIP login and your own numbers were gone. The passwords
   can't be recovered; the setup makes new ones. **Fix for next time:** the
   `/etc/sysupgrade.conf` lines in §8.
3. **A different package set.** Asterisk was reinstalled with the ARI
   packages only. 23 of the 28 packages the setup installs were missing,
   the RTP stack that carries call audio among them. **Fix:** run the setup
   without `--no-apk`.

**Rebuild order** (each step assumes the one before it). For the whole
router, with scripts for the extroot, the package list and the firewall,
follow **doc 15** (update 2026-11-17). The PBX part of it:

```sh
# 0. USB extroot, kmods for the new kernel, slic-fxs (doc 15 steps 2-5;
#    doc 09 §10 to rebuild the kmods)
apk update
# 1. restore the LuCI backup (any time; with slic-fxs r5 or older, follow it
#    with: chmod 755 /etc/asterisk)
# 2. the PBX: modules, configs, folders, accounts. Keeps restored passwords;
#    makes new ones for accounts whose secret is missing. From r6 it also
#    installs the ARI group (res-ari + 12 resources) when the restored
#    ari.conf has ARI enabled (--with-ari / --no-ari to choose), and names
#    hand-added Asterisk packages it doesn't use
ACCOUNTS="201 202 203" slic-asterisk-setup
# 3. logs, call history and time zone on the USB stick: doc 13 §3.5
# 4. your own numbers: put extensions_local.conf back, then
asterisk -rx 'dialplan reload'
# 5. the §2 "Check it worked" list and the §6 checklist; re-enter any new
#    passwords on the devices
```

On this router it was done in that order, with accounts 201–205, all five
with new passwords. The ARI config (`ari.conf`, `http.conf`) and the Nginx
site came back with the backup. `extensions_local.conf` was rewritten from
the ARI app's own deployment notes (`Stasis()` routes for `1717` and
`1717#`). **Verified 2026-11-05:** Asterisk stays up; all the modules above
are `Running`, including `UnicastRTP` for ARI external media. A call file to
601 answered and played to the end, and its call record has local time.
**Not yet re-tested:** the handset, softphones (new passwords), and the ARI
app itself.

---

## 9. How it was set up on this router (2026-10-11)

For the record, in order:

1. **Checked the ground:** OpenWrt 25.12.5 with apk v3; Asterisk 23.1.0 in
   the `telephony` feed; 248 MB RAM (135 MB free); 7 GB USB extroot.
   `voip_br` (the ISP's VoIP VLAN) **left disabled** on purpose.
2. **Backed up** the stock `/etc/asterisk` to
   `/root/backups/etc-asterisk-stock-20261011.tgz` (the stock files also
   stay as `*.stock`).
3. **Installed** the 32 Asterisk packages with `apk add` (first without
   `codec-gsm`: the bundled sounds then failed to play, so it was added).
4. **Wrote and tested the config by hand**, then turned it into the
   templates and `slic-asterisk-setup`. Along the way: the first password
   generator used `base64`, which BusyBox lacks, and produced empty
   passwords (caught before anything could log in); `acl=` on an endpoint
   rejected every request (it names `acl.conf` entries, so a global
   `type=acl` is used instead).
5. **Tested SIP from the PC** with `sipp`: called 601 as account 202
   (password challenge passed, announcement played).
6. **Rebuilt the phone packages** (kmods r2, `slic-fxs` r2) with the
   AudioSocket bridge and DTMF detector; installed with `apk add
   --allow-untrusted`; ran `APP=<PC>:9092 slic-asterisk-setup`.
7. **Live tests on the handset** with the owner: 601 (first attempt failed:
   BusyBox `pgrep -x` broke the dial hook; fixed with `pidof`), 600, an
   incoming test call with caller ID, 800 to the demo app on the PC, a
   caller hanging up mid-ring (found `ExecIf` missing; fixed with
   `GotoIf`).
8. **Softphone** (account 201, mobile on Wi-Fi): called 100, and the
   handset called 201. Both worked first time.
9. **Tones:** the ringback was the US one; switched to Sri Lanka's from
   ITU's E.180 table (`slic-fxs` r3, which also made accounts a list you can
   extend and remembers the app address).
10. **ARI (2026-10-23):** `/` through HTTPS redirected to Asterisk's
    `/httpstatus`, but `/ari/asterisk/info` returned 404. Asterisk's log
    showed `res_ari.so` could not resolve
    `ast_websocket_client_observer_remove`; the separate
    `asterisk-res-websocket-client` package was missing, though all installed
    Asterisk packages matched the feed version. Installed that package,
    loaded the ARI modules, and restarted with zero active calls. After
    restart, `res_websocket_client.so` and all ARI modules loaded automatically.
    Added `proxy_http_version 1.1` to the Nginx proxy for WebSocket upgrades;
    local and HTTPS ARI probes then returned the expected 401 challenge
    instead of 404. No credential is recorded here; rotate any secret exposed
    during setup.
11. **Factory reset (2026-11-05):** after the reset and the move to 25.12.6,
    Asterisk exited at every start. The restored backup had created
    `/etc/asterisk` as `0700`, the accounts weren't in the backup, and 23 of
    the setup's 28 packages were missing. Rebuilt as in §8.1; `slic-fxs` r6's setup now
    repairs the folder itself.

## How obtained

Every command above was run on the router on 2026-10-11 unless marked
"not tested"; outputs quoted are from those runs (addresses changed to
examples).
