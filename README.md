# OpenWrt on the ZLT S12 Pro

The Tozed ZLT S12 Pro is a 4G router with a phone jack. OpenWrt runs on it, but the jack stays dead. This
project makes it ring again, turns the router into a small phone exchange for the house, and writes
down how each part of the hardware works. There are also five looks for the router's web page, and
those fit any OpenWrt 25.12 router.

<p align="center">
<img src="pictures/phone-jack.jpg" width="49%" alt="The back of the router: a cable in the grey phone jack at the left, beside four network ports and a card reader">
<img src="pictures/router-front.jpg" width="49%" alt="The front of the router, with blue lights for power, data and signal">
</p>

The grey socket is the phone jack. With the packages from here, an ordinary phone in it has a dial
tone, dials and rings, and shows the caller's number if it has a display for that.

## What you get

- **The phone jack**, back to life: two kernel modules and a small service, installed as packages.
- **[A phone exchange for the house](docs/12-pbx-setup-guide.md).** Asterisk on the router connects the old phone, SIP phones in the
  home network, and your own programs.
- **[The router's SIM as a house phone line](docs/22-mobile-line.md)**, for the adventurous: calls to the SIM ring the house phone,
  and it can call out over the SIM.
- **[4G as a backup for the fibre](docs/18-lte-failover.md).** In a measured, simulated cut it took over after 8 seconds, and handed
  back 8 seconds after the cut ended.
- **[SMS](docs/13-sms-and-persistent-logs.md), [guest and IoT Wi-Fi](docs/19-home-networks.md), and
  [a safe restart for a stuck modem](docs/23-modem-recovery.md)**, with the notes on how to do the same.
- **Five looks for LuCI**, OpenWrt's web page, one of them a forest you can touch.

## Where to start

| You have | Start with |
|---|---|
| Any router with OpenWrt 25.12 | [The five looks](#five-looks-for-any-openwrt-router): open the [demo](https://udaravima.github.io/zlt-s12-pro-dev/) in your browser, nothing to install |
| A ZLT S12 Pro with OpenWrt 25.12.6 or 25.12.7 | [The phone jack](#the-phone-jack-on-your-own-router), in two commands |
| A ZLT S12 Pro with its original firmware | OpenWrt first. It is [officially supported](https://firmware-selector.openwrt.org/?version=25.12.6&target=ramips%2Fmt7621&id=tozed_zlt-s12-pro), but the first installation needs a serial console: the steps are in [OpenWrt's own commit](https://github.com/openwrt/openwrt/commit/ce1f9fa625ab7d2159b90d76df5030a55a3de419). This project doesn't cover that part |
| No router, only curiosity | How the dead jack was [found and brought back](docs/09-phone-port-fxs.md), or the [briefing from the beginning](docs/debrief.md) |

**Know this first**

- All of this runs on **one real router** so far. The packages were also installed on the factory-fresh
  OpenWrt of this model in an emulator, but that has no phone chip.
- The mobile line was only ever used with one network, in Sri Lanka, and its defaults are made for
  that country. Set your own emergency numbers before you start it.
- A ringing phone line carries up to about 100 V. Plug in only a phone, never a wall socket of the
  phone company.
- Nothing here reflashes the modem.

If you try something, please [open an issue](https://github.com/udaravima/zlt-s12-pro-dev/issues) and
say how it went, also if it simply worked. A second router would be news.

## The phone jack on your own router

You need a ZLT S12 Pro with OpenWrt 25.12.6 or 25.12.7, a PC with podman or docker, and an ordinary
phone. Two commands do the work, and `--check` looks before anything changes:

```sh
git clone https://github.com/udaravima/zlt-s12-pro-dev.git && cd zlt-s12-pro-dev
sh try-it/make-packages.sh root@192.168.1.1     # builds the packages on your PC, in a container
sh try-it/install.sh root@192.168.1.1 --check   # looks, changes nothing
sh try-it/install.sh root@192.168.1.1           # checks the router, asks, installs
```

Lift the handset: you should hear a dial tone. The build takes about 15 minutes on a fast PC, and can
take an hour on an older one. There is nothing ready-made to download, because the phone chip's
library has no licence that lets anybody pass it on.

What you need, what it does and how to undo it: **[try-it/README.md](try-it/README.md)**.

## Five looks for any OpenWrt router

<a href="https://udaravima.github.io/zlt-s12-pro-dev/blackforest/index.html"><picture>
<source media="(prefers-reduced-motion: reduce)" srcset="luci-theme/pictures/blackforest.jpg">
<img src="pictures/forest.webp" width="100%" alt="The sign-in page of a router in front of a dark forest made of dots, with a polar bear and fireflies. A touched tree sends a ring of light through the forest">
</picture></a>

This is a LuCI sign-in page. The forest is up to 1.4 million dots, drawn by the device you look at it
with, not by the router. Your pointer carries a lantern, and a touched tree sends out a ring of light.

<a href="https://udaravima.github.io/zlt-s12-pro-dev/"><img src="pictures/four-looks.jpg" width="100%" alt="Four more looks: a bear asleep beside a village, a valley under a Milky Way of dots, the real night sky, and a quiet white bear"></a>

**[Try them in your browser](https://udaravima.github.io/zlt-s12-pro-dev/)**, then
[install all five](luci-theme/README.md#install) from the router's command line. They need about 900 KB
of free space, load nothing from the internet, and one command takes them off again. So far they were
tested on OpenWrt 25.12.6 and in Chrome only.

## The hardware

The board is called `s12-unisoc-plus`. Inside are two computers:

- a **MediaTek MT7621** router SoC running OpenWrt 25.12 (developed on 25.12.5, on 25.12.6 since October
  2026), and
- a **Unisoc SL8563** LTE modem on USB, running its **own Linux** (root shell via `adb` from the
  router).

The documents record what each part can really do, how it was found, and how to reproduce it. Most
have a section with the commands that the facts came from.

## Highlights

| Topic | Result | Doc |
|---|---|---|
| **RJ11 phone port** | Dead on OpenWrt → **rings, caller ID, dial tone, hook detection, audio playback**, packaged and boot-safe | [09](docs/09-phone-port-fxs.md), [10](docs/10-phone-port-architecture.md), code in [`fxs/`](fxs) |
| **Home PBX** | Asterisk on the router (LAN-only): the analog phone is **extension 100** (keypad dialling, rings with caller ID), LAN SIP devices, an **AudioSocket media hook**, **ARI control for host-PC apps**, and a **live SIP view in sngrep** (HEP; OpenWrt's 32-slot PJSIP module trap) | [11](docs/11-pbx-asterisk.md), [12](docs/12-pbx-setup-guide.md), [`fxs/asterisk/`](fxs/asterisk) |
| Modem as a peer | Root shell, dedicated NCM link to the router (~6–19 MB/s), modem-side tooling | [03](docs/03-interconnect.md), [05](docs/05-expansion.md) |
| Full modem firmware dump | 128 MB NAND dumped over USB, md5-verified; method and pitfalls | [06](docs/06-fw-dump.md) |
| WWAN data link | NCM dial path fixed; metric-based failover between PPPoE and LTE | [08](docs/08-wwan-ncm-data.md) |
| **LTE failover, measured** | Fibre cut → LTE in 8 s, back 8 s after the fibre returns; a hook clears stale NAT entries on failback; a watchdog that checks for real data, not just "up"; a self-removing simulated-cut test (PPPoE frames dropped with an nftables netdev table) | [18](docs/18-lte-failover.md), [`scripts/`](scripts) |
| **IoT and guest Wi-Fi** | Two extra networks in their own firewall zones: client isolation, one-way door from the LAN into IoT, per-zone DNS fence, cake speed caps (and the `upload`/`download` direction trap on a LAN bridge), guests cut off while on LTE, an IoT internet kill switch, per-device usage counters; and a finding: DNS-over-HTTPS had silently been missing since a factory reset, so DNS went out in plain text | [19](docs/19-home-networks.md), [`scripts/`](scripts) |
| Modem serial ports | All five mapped from both ends: three AT channels and two binary streams (diagnostics, logs); one job per channel; and a trap where an unread AT port's backlog makes the next LTE dial fail with "Unsupported modem" | [17](docs/17-modem-serial-ports.md), [`scripts/`](scripts) |
| **Modem recovery** | A modem restart silently killed SMS for 12.5 h, because a program still held the old port name. Now a USB hook lets go in time, and `modem-restart` restarts a stuck modem safely: never during a call, at most 3 times a day, with 326 tests that also run on the router | [23](docs/23-modem-recovery.md), [`scripts/modemrecovery/`](scripts/modemrecovery) |
| **LTE on this modem, measured** | SMS on LTE needs `AT+CEMODE=2`; the APN is fixed when the modem joins, so a changed one needs `AT+SPREATTACH`; what `AT+SPLBAND` really locks; speed by hour, APN and band; where the noise comes from | [23 §7](docs/23-modem-recovery.md#7-measured-on-the-router) |
| Voice / SMS | AT channel, oFono on the modem, SIM and network behaviour | [07](docs/07-voice-sms.md) |
| SMS gateway + persistent logs | smstools3 sends and receives SMS; SMS, system log and Asterisk call history kept across reboots | [13](docs/13-sms-and-persistent-logs.md) |
| Firewall check-up | Read-only audit + idempotent provisioning scripts (firewall4, SSH, nginx); a stock board script that duplicates `wwan` in the WAN zone on every boot | [14](docs/14-firewall-security.md), [`scripts/`](scripts) |
| Rebuild after a factory reset | Extroot attach (never formats), package snapshot/restore, PBX and firewall: one ordered runbook | [15](docs/15-rebuild-after-reset.md), [`scripts/`](scripts) |
| **Phone pages in LuCI** | Services → Phone: live status of the line, the PBX, SIP phones and calls; SIP accounts (add, re-key, remove without restarting Asterisk); a form for the line's settings; and a procd bug (environment compared without its last 4 bytes) that kept settings from reaching the daemon | [16](docs/16-luci-phone-pages.md), [`fxs/luci-app-slic-fxs/`](fxs/luci-app-slic-fxs) |
| **Mobile line trunk** | The router's SIM as a house PBX trunk: three event-driven C daemons (`mobiled`, `trunkd`, `modemaudio`), Asterisk ARI WebSocket + AudioSocket, toll-fraud guards, allow-listed direct-dial extensions (`100`, `2XX`, `8XX`) with voice prompts and bridged out-of-band DTMF | [22](docs/22-mobile-line.md), [`trunk/`](trunk) |
| **Call your house** | Ring the router's SIM, press `880` and your PIN: a voice says how the fibre, 4G and SMS are doing, and can restart the modem once you hang up. One PIN per person, and only from that person's own phone. *On the router since 2026-12-24. Status calls over 4G work; the restart by phone hasn't been tried for real yet* | [27](docs/27-call-your-house.md), [`trunk/housecall/`](trunk/housecall) |
| **Five looks for LuCI** | For the web pages of any OpenWrt 25.12 router, not only this one: a bear asleep in a village, a forest made of dots, the same forest under a Milky Way of dots, the real night sky, and a quiet white bear. [Try them in your browser](https://udaravima.github.io/zlt-s12-pro-dev/) | [`luci-theme/`](luci-theme) |
| **CS Undergraduate Coursework** | 12-week applied embedded Linux, networking, C systems programming, and real-time telephony curriculum (syllabus, 4 modules, 4 graded labs, capstone, and exam/viva bank) grounded in this hardware | [`docs/coursework/`](docs/coursework/README.md) |

## Documents

| Doc | Contents |
|---|---|
| [README](docs/README.md) | Project timeline and current state |
| [01-router](docs/01-router.md) | Router hardware, flash layout, overlay pressure |
| [02-modem](docs/02-modem.md) | Modem: NAND/UBI layout, userland, USB gadget |
| [03-interconnect](docs/03-interconnect.md) | adb/ssh access chain, benchmarks, persistence |
| [04-design-options](docs/04-design-options.md) | Package-storage designs, dead ends, recommended `/opt` scheme |
| [05-expansion](docs/05-expansion.md) | Modem as a peer: RAM/boot limits, NCM link, throughput |
| [06-fw-dump](docs/06-fw-dump.md) | Full NAND dump: method, verification, pitfalls |
| [07-voice-sms](docs/07-voice-sms.md) | Voice/SMS: AT channel, oFono, SIM, network registration |
| [08-wwan-ncm-data](docs/08-wwan-ncm-data.md) | WWAN data link: ncm proto, dial mechanism, routing metrics |
| [09-phone-port-fxs](docs/09-phone-port-fxs.md) | RJ11 FXS port: Le9641 SLIC on the MT7621, firmware archaeology, kernel modules, PCM, caller ID |
| [10-phone-port-architecture](docs/10-phone-port-architecture.md) | Phone port architecture + onboarding: interfaces, flows, state machine, timing, design decisions, labs |
| [11-pbx-asterisk](docs/11-pbx-asterisk.md) | Home PBX: Asterisk via apk, LAN-only SIP, the phone over AudioSocket, DTMF detection, app/AI-agent hook, pitfalls |
| [12-pbx-setup-guide](docs/12-pbx-setup-guide.md) | PBX hands-on: install, configuration, adding accounts, connecting softphones and apps, troubleshooting |
| [13-sms-and-persistent-logs](docs/13-sms-and-persistent-logs.md) | SMS gateway with smstools3 (SIM storage, init strings, send/receive) and keeping SMS, logs and call history off RAM; rebuild guide |
| [14-firewall-security](docs/14-firewall-security.md) | Firewall security check-up: exposure model, every check explained, the boot-time duplicate `wwan` bug, audit and provisioning scripts |
| [15-rebuild-after-reset](docs/15-rebuild-after-reset.md) | Factory reset → working router: extroot, LuCI backup, package list, own builds, PBX, firewall, in that order and why |
| [16-luci-phone-pages](docs/16-luci-phone-pages.md) | LuCI pages for the phone: status, SIP accounts and line settings, data sources, cost, security, the procd environment-compare bug, how to develop and test |
| [17-modem-serial-ports](docs/17-modem-serial-ports.md) | The modem's serial ports: what each is, who uses which and why, the unread-port backlog trap, the check/apply script |
| [19-home-networks](docs/19-home-networks.md) | IoT and guest Wi-Fi: zones and what each can reach, DNS fence and the missing DoH proxy, SQM speed caps, LTE guest block, kill switch, usage counters, limits |
| [18-lte-failover](docs/18-lte-failover.md) | LTE as the fibre's backup: route costs + PPPoE keepalive, the failback hook, the simulated-cut test and timings, limits |
| [22-mobile-line](docs/22-mobile-line.md) | Mobile line trunk: using the router's SIM as a house PBX trunk (`mobiled`, `trunkd`, `modemaudio`), direct-dial extensions, bridged DTMF, and LTE watchdog pause |
| [23-modem-recovery](docs/23-modem-recovery.md) | Modem recovery: why a modem restart killed SMS, the USB hook and `modem-restart`, automatic restarts and their limits, install and rollback, LTE measurements (SMS on LTE, speed, APN, bands), live tests |
| [27-call-your-house](docs/27-call-your-house.md) | Call your house: what a caller hears, people and PINs, the modem restart by phone, install and the way back, limits |
| [coursework](docs/coursework/README.md) | 12-week undergraduate CS curriculum (*CS 442: Applied Embedded Systems, Networking & Real-Time Telephony*) |
| [debrief](docs/debrief.md) | From-the-beginning briefing |

## Building without a container

The short way is [try-it/](try-it/README.md). By hand, it needs the OpenWrt **SDK (ramips/mt7621) of the exact release your router
runs**, because the kernel modules must match its kernel. Used on 25.12.5
and 25.12.6; 25.12.7 was only built and installed in an emulator. No stock firmware
dump is needed: the board's device profile is in `fxs/slicctl/board_profile.c`
and the rest comes from VP-API's defaults (doc 09 §7.1).

```sh
export SDK=/path/to/openwrt-sdk-25.12.6-ramips-mt7621_gcc-14.3.0_musl.Linux-x86_64
cd fxs
./slicctl/fetch-vpapi.sh
./build.sh                                     # -> fxs/build/*.apk (~10 min)
scp -O build/*.apk root@ROUTER:/tmp/
ssh root@ROUTER 'apk add --allow-untrusted /tmp/kmod-slic-spi-cs1-*.apk \
    /tmp/kmod-mt7621-pcm-raw-*.apk /tmp/slic-fxs-*.apk'
```

Then lift the handset for dial tone, `echo "ring 15 0123456789 NAME" > /var/run/slic.ctl`
(ring with caller ID), or
`slic-play /usr/share/slic/scale_c4_c5.s16`.

**Make it a phone exchange** (doc 11; step by step in doc 12): `apk update && slic-asterisk-setup`
installs Asterisk from the official telephony feed, configures it for the LAN
only and prints the SIP accounts. Then dial `601` (announcement) or `600`
(echo test) on the handset, or point `APP=host:port` at your own AudioSocket
program (`fxs/tools/audiosocket_demo.py` is a template) and dial `800`.

As an OpenWrt feed:
`src-git zltphone https://github.com/udaravima/zlt-s12-pro-dev.git` (doc 09 §12).

**Safety:** the phone line carries up to ~100 V when active or ringing. Only
use line settings extracted from this board's own stock firmware (doc 09 §8).
The modem's boot chain is signed; these docs never reflash it.

## Licensing

- Documentation and `scripts/`: **MIT** (see `LICENSE`).
- Code in `fxs/` (kernel modules, `slicctl`, tools): **GPL-2.0** (see
  `fxs/LICENSE`). The kernel modules must be GPL.
- `luci-theme/`: **Apache-2.0** (see `luci-theme/LICENSE`), like LuCI, whose
  page frame it builds on. Its font and star data have their own licences,
  named in `luci-theme/README.md`.
- **Excluded from these licences:** `fxs/slicctl/board_profile.c` (the
  board's 55-byte SLIC device profile) and
  `fxs/reference/stock_tozed_s12-unisoc-plus.dts` (the decompiled stock device
  tree). Both are Tozed's data from the stock firmware, not our work; they're
  included only so the phone port works on routers whose stock firmware is
  gone (interoperability), and no licence to them is granted.
- **Not included, on purpose:** Microchip/Microsemi VP-API-II (no
  redistribution licence; `fxs/slicctl/fetch-vpapi.sh` pulls it from the public
  GPL project that bundles it), Tozed's optional DC-feed/ring set (extracted
  from your own stock dump if you want it), and firmware dumps (device-unique
  data). So **don't redistribute built `slicctl` binaries or `slic-fxs`
  packages**; build them yourself.

## Credits

- OpenWrt's support for this router: Arınç ÜNAL and Andre Cruz.
- MT7621 PCM register map: Puyou Lu's 2020 openwrt-devel ASoC patch.
- VP-API-II source as bundled by
  [pgid69/bcm63xx-phone](https://github.com/pgid69/bcm63xx-phone).

## How this was made

Code and documents were written with the help of AI assistants (Claude), and many commits name them.
The documents say what was tried on the real router and what wasn't. A claim that doesn't hold on
yours is worth an issue.
