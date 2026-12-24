# 15 — Rebuilding the router after a factory reset

One runbook for the whole router, from "just reset" to "PBX, firewall and
packages back". It ties together scripts written separately:

| Step | Script | Doc |
|---|---|---|
| Extroot (the USB stick as the writable root) | [`scripts/router_extroot.sh`](../scripts/router_extroot.sh) | this doc |
| Packages added on top of the firmware | [`scripts/router_packages.sh`](../scripts/router_packages.sh) + [`scripts/router-packages.txt`](../scripts/router-packages.txt) | this doc |
| PBX: Asterisk modules, configs, accounts | `slic-asterisk-setup` (in `slic-fxs`) | 12 §8.1 |
| Firewall, SSH, nginx hardening | [`scripts/router_fw_provision.sh`](../scripts/router_fw_provision.sh), then the audit | 14 |
| Optional: live SIP capture to sngrep (HEP) | [`scripts/router_hep.sh`](../scripts/router_hep.sh) | 12 §7.1 |
| Modem ports: the LTE dial and SMS each on their own AT channel | [`scripts/router_modem_ports.sh`](../scripts/router_modem_ports.sh) | 17 |
| LTE takes over when the fibre goes, and hands back | [`scripts/router_lte_failover.sh`](../scripts/router_lte_failover.sh) | 18 |
| SMS and LTE recover from modem restarts | [`scripts/modemrecovery/install.sh`](../scripts/modemrecovery/install.sh) | 23 |
| IoT and guest networks: Wi-Fi, firewall zones, DNS, speed caps, usage counters | [`scripts/router_networks.sh`](../scripts/router_networks.sh) | 19 |

Written 2026-11-17. **Each script was tested on the live router or on
stand-in folders, but the full sequence has not been run end to end**,
because that takes a real reset (§3 says what was tested how).

---

## 1. Why this order

The order is a chain: each step needs the one before it.

1. **Extroot comes first, because the router has almost no room of its own.**
   The flash holds a 12.5 MiB read-only firmware image, 100% full
   (`rootfs`, squashfs), and **4.1 MiB of writable space** (`rootfs_data`,
   jffs2; 3.8 MiB free when empty). The packages in the list take about
   250 MiB. Installing anything before the stick is mounted as the overlay
   fills the internal flash within the first few packages. The firmware
   already contains `block-mount`, `kmod-usb-storage`, `kmod-fs-ext4` and
   `e2fsprogs`, so attaching the stick needs configuration only.
2. **The LuCI backup comes second, because it brings the network.** It
   restores the PPPoE login, the LAN address `192.168.1.254`, the SSH key
   and the root password. Without the WAN, apk can't download anything.
   Restoring it *before* the packages leaves `/etc/asterisk` at mode `0700`,
   the 2026-11-05 outage (doc 12 §8.1). `slic-asterisk-setup` from `slic-fxs`
   r6 repairs that in step 6, so this order is safe from r6 on.
3. **Packages third:** the feed packages, then your own builds.
   When a package installs over a config file the backup already restored,
   apk keeps your file and puts its own next to it as `*.apk-new`. That is
   where the `.apk-new` files on the router come from.
4. **The PBX setup comes after the packages**, because it reads the restored
   `ari.conf` to decide whether to install ARI. It also keeps the restored
   SIP passwords.
5. **The firewall comes next.** It hardens SSH, and you need working SSH
   access to do everything before it.
6. **The IoT and guest networks come after the firewall script** (and after
   the packages: they need the SQM and DNS-over-HTTPS packages). They copy
   two rules the firewall script creates, and stop with a message if those
   are missing. Re-run the audit afterwards so it checks them too.

## 2. The runbook

From the PC, in the repo folder. Use `/usr/bin/ssh`, not the local wrapper.

### Step 0 — before any reset (keep these current)

- A fresh **LuCI backup** (System → Backup / Flash Firmware → Generate
  archive). It contains the SIP passwords and TLS private keys, so store it
  like a password (doc 14 §5).
- The **package list**, re-taken whenever you add or remove a package:
  ```sh
  /usr/bin/ssh root@192.168.1.254 'sh -s -- snapshot' < scripts/router_packages.sh > scripts/router-packages.txt
  ```
- **Your own builds** in `fxs/build/`, matching the kernel the firmware will
  run: `kmod-slic-spi-cs1`, `kmod-mt7621-pcm-raw` (r3, 6.12.112) and
  `slic-fxs` (r8 or later).

### Step 1 — after the reset

The router comes up as stock OpenWrt:
- LAN address **192.168.1.1**;
- root with **no password**;
- the stick not used.

Plug the PC into a LAN port. SSH will warn that the host key changed: run
`ssh-keygen -R 192.168.1.1` (and `-R 192.168.1.254` later).

### Step 2 — extroot

```sh
R=root@192.168.1.1
/usr/bin/ssh $R 'sh -s' < scripts/router_extroot.sh                        # status: "NOT ACTIVE"
/usr/bin/ssh $R 'sh -s -- attach --fresh' < scripts/router_extroot.sh      # dry run: read the plan
/usr/bin/ssh $R 'sh -s -- attach --fresh --apply' < scripts/router_extroot.sh
/usr/bin/ssh $R reboot
/usr/bin/ssh $R 'sh -s' < scripts/router_extroot.sh                        # expect "ACTIVE"
```

What `attach --fresh` does:
- finds the ext4 partition labelled `extroot`;
- **moves** the old overlay on it to `pre-attach-<time>/`. It is kept, not
  deleted: any file from before the reset can still be copied out of there;
- points fstab at the partition by UUID, and mounts the internal flash at
  `/rwm`;
- copies the router's current state onto the stick.

It never formats. Without an `extroot` partition it prints the `mkfs.ext4`
command and stops: formatting erases the stick, so that has to be your
decision.

`--reuse` instead boots the old overlay exactly as it was, packages
included. It is refused when the old overlay's kernel modules belong to a
different kernel, because then they can't load.

The partition is `LABEL=extroot`, ext4, 7.2 GiB (status output,
2026-11-17).

### Step 3 — the LuCI backup

Use LuCI at `http://192.168.1.1` (System → Backup / Flash Firmware → Restore
backup). The router restarts at **192.168.1.254**, with the WAN, your SSH
key and the root password.

The restore lands on the stick, because extroot is already active. Boot
still finds the stick through the internal flash's fstab, which step 2
wrote.

### Step 4 — feed packages

```sh
R=root@192.168.1.254
L=$(grep -v '^#' scripts/router-packages.txt | tr '\n' ' ')
/usr/bin/ssh $R "sh -s -- check $L"   < scripts/router_packages.sh   # what's missing
/usr/bin/ssh $R "sh -s -- restore $L" < scripts/router_packages.sh
```

`restore` refuses to run without extroot, or with less than 500 MiB free.
It runs `apk update` first, then installs everything missing in one
transaction. If one name has been renamed or dropped from the feed, apk
refuses the whole batch. The script then retries one package at a time and
names the ones that failed.

### Step 5 — your own builds

```sh
for f in fxs/build/kmod-slic-spi-cs1-*.apk fxs/build/kmod-mt7621-pcm-raw-*.apk fxs/build/slic-fxs-*-r8.apk \
         fxs/build/luci-app-slic-fxs-*-r3.apk; do
    /usr/bin/ssh $R "cat > /tmp/${f##*/}" < "$f"
done
/usr/bin/ssh $R 'apk add --allow-untrusted /tmp/kmod-slic-spi-cs1-*.apk /tmp/kmod-mt7621-pcm-raw-*.apk /tmp/slic-fxs-*.apk /tmp/luci-app-slic-fxs-*.apk'
```

`luci-app-slic-fxs` is optional: the LuCI pages Services → Phone (doc 16). If you install it, take
**r3 or later**, which has small repairs. The router has them already, so r2 would undo them there.

**`slic-fxs` r8 and `luci-app-slic-fxs` r3 were built on 2026-12-24 but never installed**: the router
got their repairs by hand. If `fxs/build/` doesn't have them, run `sh fxs/build.sh` first. r8 carries the repair for SIP numbers dialled without `#` (doc 22 §3).

The kmods are tied to one kernel (6.12.112 here). After an OS upgrade with a
new kernel, rebuild them first (doc 09 §10).

### Step 6 — the PBX

```sh
/usr/bin/ssh $R slic-asterisk-setup
```

It does four things:
- **Installs** the PBX's modules, plus the ARI group (`res-ari` and all 12
  resources), because the restored `ari.conf` has ARI enabled.
- **Repairs** `/etc/asterisk` to mode 755, and creates the log and call-
  history folders.
- **Keeps** the restored SIP passwords (step 4 is `slic-accounts sync` since r7).
- **Restarts** Asterisk and the phone daemon.

If the call agent isn't wanted, use `--no-ari`. The setup also prints any
Asterisk package installed by hand that it doesn't use.

Logs, call history and the time zone come back with the backup
(`asterisk.conf`, `/etc/config/system`); doc 13 §3.5 has the checks.

HEP capture (doc 12 §7.1) also comes back with the backup, if the backup
was taken after HEP was switched on: `modules.conf` and `hep.conf` are in it
from then on. The package install keeps restored config files (it kept
`ari.conf` on 2026-11-05). Check with
`/usr/bin/ssh $R 'sh -s' < scripts/router_hep.sh`. If it's off, or the PC's
address has changed, run `... 'sh -s -- on <pc-ip>:9060' < scripts/router_hep.sh`.

### Step 6a — modem ports (the LTE dial and SMS)

```sh
/usr/bin/ssh $R 'sh -s' < scripts/router_modem_ports.sh             # expect "OK: no clashes"
/usr/bin/ssh $R 'sh -s -- apply' < scripts/router_modem_ports.sh    # only if it reports a clash or a NOTE
```

The backup brings back `/etc/config/network` (wwan on `ttyUSB3`) and
`/etc/smsd.conf` (smsd on `ttyUSB4`; it's in `/etc/sysupgrade.conf`). A
reset *without* the backup gets the stock board script's wwan on
`ttyUSB0`. `status` shows either case. `apply` backs up, then re-dials the
LTE link and restarts smsd, which takes about a minute. Doc 17 explains the
map and the dial trap that `apply` guards against.

### Step 6b — LTE failover

```sh
/usr/bin/ssh $R 'sh -s' < scripts/router_lte_failover.sh            # expect "OK: LTE stands by for the fibre"
/usr/bin/ssh $R 'sh -s -- apply' < scripts/router_lte_failover.sh   # only if it reports a problem
/usr/bin/ssh $R 'sh -s -- test 60' < scripts/router_lte_failover.sh # optional: a 60 s simulated fibre cut
```

The backup brings back wwan's `defaultroute 1` / cost 20 (`/etc/config/network`)
and the failback hook (listed in `/etc/sysupgrade.conf`). A reset *without* the
backup has neither. `apply` re-dials LTE once. `test` drops the internet for
about 8 s at the start, runs the house on slow LTE for the rest of the cut,
then switches back (doc 18).

### Step 6b-2 — modem recovery

Added 2026-12-22 (doc 23). Do it right after 6b. Needs `adb` (step 4).

```sh
/usr/bin/scp -O -r scripts/modemrecovery $R:/root/
/usr/bin/ssh $R 'sh /root/modemrecovery/install.sh status'     # with the backup restored, expect "OK"
/usr/bin/ssh $R 'sh /root/modemrecovery/install.sh apply'      # if it reports problems
/usr/bin/ssh $R 'sh /root/modemrecovery/install.sh selftest'   # restarts nothing; takes minutes
```

`apply` also turns ModemManager off. Two log settings aren't in any script, so
check them after a reset without the backup:

```sh
uci set system.@system[0].cronloglevel=9; uci commit system; /etc/init.d/cron restart
sed -i 's/^loglevel *=.*/loglevel = 4/' /etc/smsd.conf; /etc/init.d/smstools3 restart
```

On a **brand-new modem**, SMS on LTE also needs `AT+CEMODE=2` in the modem's
boot profile (doc 23 §7). A router reset doesn't touch it.

### Step 6d — mobile line trunk (SIM voice trunk)

Added 2026-12-17 (doc 22). Needs Asterisk (`slic-asterisk-setup` from step 6),
the modem serial-port remap (step 6a), and `adb` (from step 4). Build the
package on your PC (`sh trunk/modemaudio/fetch-tinyalsa.sh && sh trunk/build.sh`
against the matching OpenWrt SDK), then install and wire it up:

```sh
/usr/bin/scp -O trunk/build/mobiletrunk-*.apk $R:/tmp/
/usr/bin/ssh $R 'apk add --allow-untrusted /tmp/mobiletrunk-*.apk && rm -f /tmp/mobiletrunk-*.apk'
/usr/bin/ssh $R 'trunk-setup apply'
/usr/bin/ssh $R 'trunk-setup status'    # expect mobiled/trunkd running, edge + ARI connected, modemaudio sha matching
```

**Upgrading later:** `apk add` replaces the files but the old programs keep running. With no call
active, run `trunk-setup apply` (it restarts the services; needed from 2026.12.24-r1, which adds
a service and a dialplan entry), or for older upgrades
`/etc/init.d/mobiled restart; /etc/init.d/trunkd restart`, then `trunk-setup status`
(seen 2026-12-22: `mobiled` had the same process number before and after the upgrade).

`trunk-setup apply` pushes the static ARM `modemaudio` binary to
`/mnt/userdata/trunk/modemaudio` on the modem, generates
`/etc/asterisk/extensions_mobiletrunk.conf`, adds its `#tryinclude` to
`/etc/asterisk/extensions.conf`, writes ARI/WebSocket credentials, enables
`mobiled` and `trunkd`, and reloads Asterisk. On a fresh router *without* a
restored backup, set `mobiletrunk.main.enabled=1`, `second`, and any
`direct_allow` numbers in `/etc/config/mobiletrunk` (or via LuCI), and run
`scripts/router_modem_harden.sh` once on a brand-new modem.

From 2026.12.24-r1 the package also brings `housecall`, the phone menu on `880` (doc 27). Its
people and PIN hashes (`/etc/housecall/`) come back with the LuCI backup.

**Before any OpenWrt upgrade:** check whether the new release's procd has "service: clean up
descendant processes for non-jail instances" (committed 2026-10-18, not in 25.12.x). With it,
stopping or crashing `housecall` during a modem restart would kill `modem-restart` half way (doc 27
§5.2).

### Step 7 — firewall

```sh
/usr/bin/ssh $R 'sh -s' < scripts/router_fw_provision.sh             # dry run
/usr/bin/ssh $R 'sh -s -- --apply' < scripts/router_fw_provision.sh
/usr/bin/ssh $R 'sh -s' < scripts/router_fw_audit.sh                 # expect 0 FAIL
```

Open a **second** SSH session before closing the first: the provisioning
switches SSH to key-only (doc 14 §4.2).

### Step 7b — the IoT and guest networks (after the firewall)

```sh
/usr/bin/scp -O scripts/router_networks.sh $R:/tmp/
/usr/bin/ssh $R 'setsid sh /tmp/router_networks.sh apply > /tmp/networks-apply.log 2>&1 < /dev/null &'
# a minute later:
/usr/bin/ssh $R 'cat /tmp/networks-apply.log'      # expect "OK: three networks in place"
```

Run it **detached** when you're on the router's Wi-Fi: its last step
reloads Wi-Fi, which cuts the SSH session (doc 19 §3). It needs the packages
from step 4. `sqm-scripts`, `kmod-sched-cake` and `kmod-ifb` are
required: `apply` stops before changing anything if one is missing
(`https-dns-proxy` is needed only for the DNS part, see the last bullets; all
are in `router-packages.txt`). It also stops, naming step 7, if the firewall
script's `Intercept-DNS-to-router` redirect or `Block-external-DoT-853` rule
doesn't exist yet. It refuses while `uci changes` is non-empty: look at them
with `uci changes` before deciding anything; doc 14 §3 explains the staged
`wwan` line you may see on a fresh reset (never a blanket
`uci revert firewall`).

- *If the LuCI backup is from after 2026-12-08*, it already holds both
  networks and their Wi-Fi passwords, and `apply` only fills in what's
  missing. Your gadgets reconnect on their own.
- *If not* (or after a reset without the backup), `apply` creates the
  networks and **generates new passwords**: every guest and IoT device must
  rejoin, and each smart gadget must be re-paired (doc 19 §7).
- Without `https-dns-proxy` running, `apply` keeps `8.8.8.8` as DNS upstream
  on purpose (removing it would kill DNS) and says so; install and start the
  proxy, then run `apply` again. A rebuild without the proxy means plain-text
  DNS, which is what the house had from 2026-11-05 to 2026-12-08.
- **Why it runs after step 7.** It copies the DNS redirect and DoT-block
  rules that the firewall script creates, so on a reset without a backup
  they don't exist before step 7. Re-run the firewall audit after this step
  (`router_fw_audit.sh`) so it checks the new zones too.

### Step 8 — check that it works for you

1. Dial 600 (echo) and 601 (hello) from the handset.
2. Dial 100 from a softphone. Re-enter the passwords if the setup made new
   ones.
3. Start the call agent and dial `1717#`.
4. Text the SIM from a mobile: a new file should appear in
   `/root/spool/sms/incoming/` within about 10 s (doc 13 §4).
5. Reboot once. LuCI should show no unsaved changes, and the extroot status
   should say ACTIVE.

## 3. What was tested, and how

| Script | Tested how (2026-11-17) | Not tested |
|---|---|---|
| `router_extroot.sh` | `status` and the `attach` dry run live (correctly "already active"). `attach` on stand-in folders: no choice → refused; `--reuse` with another kernel's modules → refused; `--fresh --apply` → old overlay archived intact, current copied (symlinks included), fstab entries written; live fstab unchanged (md5). The tar copy keeps overlayfs whiteouts (`0,0` devices) on raw ext4. | the real mount and reboot after an actual reset |
| `router_packages.sh` | `snapshot` live (126 packages + 3 local); `check` live (0 missing, after fixing names provided by another package, e.g. `hostapd`); the `restore` failure path with a fake name (named it, `world` stayed clean) | a full `restore` onto an empty router |
| `slic-asterisk-setup` r6 | syntax; ARI group and leftover-package note: see doc 12 §8.1. The r6 package was installed over r5 on 2026-11-17 (it has no install scripts: files only, nothing restarted) | a setup run from the installed r6 |
| `luci-app-slic-fxs` | doc 16 §7: backend, Save & Apply path, offline render test, package install | the pages in a browser |
| `router_fw_provision.sh` | doc 14 §4.3 | live `--apply` |
| `router_hep.sh` | on copies of the two files: a second `on` changes nothing; `off` restores `modules.conf` byte for byte; your own `noload` of `res_pjsip_history` is kept; an unexpected `hep.conf` layout → both files restored; owner and mode kept. Live: `on`, then an Asterisk restart (doc 12 §7.1) | a router reboot; coming back through a backup restore |
| `router_modem_ports.sh` | 2026-11-18, live: `status` flagged the shared `ttyUSB4` (exit 1); `apply` moved wwan, restarted smsd, and backed up both files; the first dial failed on the backlog trap and was recovered by hand (doc 17 §4); a second re-dial came up in 12 s; `status` then `OK` (exit 0) | `apply` on a freshly reset router; a reboot |
| `router_lte_failover.sh` | 2026-11-18, live: `status` flagged `defaultroute 0` and the missing hook; `apply` backed up, installed the hook, re-dialled LTE (route in 12 s); `test 60`: failover 8 s, LTE ping + DNS OK, failback 8 s after the cut, LTE route kept; a LAN PC's pings confirmed it (doc 18 §3) | `apply` on a freshly reset router; a reboot; a real fibre unplug |
| `router_networks.sh` | 2026-12-08, live: `status` before (36 WARNs, nothing changed), `apply` detached (backup, networks, firewall, DNS, SQM, nlbwmon), `status` after: 158 checks, `OK`; a second `apply` changed and reloaded nothing; a PC pinging the router saw no loss (doc 19 §8) | `apply` on a freshly reset router; a reboot; the LTE-down and failed-DoH paths; real client devices |

The stand-in run for `router_extroot.sh`, on the router:

```sh
T=/srv/extroot-test   # stand-ins: T/ovl = "/overlay", T/stick = the stick's root, T/conf = fstab copy
TEST_STICK=$T/stick TEST_OVERLAY=$T/ovl UCI_CONFDIR=$T/conf sh router_extroot.sh attach --fresh --apply
```

Trap: you can't create a whiteout (`mknod … c 0 0`) inside the overlay,
including `/srv`: overlayfs refuses it. Test whiteouts on the raw partition
under `/overlay/` instead.

## 4. The package list

`scripts/router-packages.txt` lists what was explicitly added on top of the
firmware image. That means `/etc/apk/world` minus the firmware's own
`/rom/etc/apk/world`: 126 packages on 2026-11-17 (130 on 2026-12-08: six
added for doc 19, `https-dns-proxy`, `luci-app-https-dns-proxy`,
`sqm-scripts`, `luci-app-sqm`, `kmod-sched-cake`, `kmod-ifb`; one Asterisk
app added; three LuCI packages no longer installed, doc 19 §9), plus the
locally built ones as `# local:` comments.

Dependencies aren't listed, because apk resolves them again. To stop
restoring a package, delete its line. Some entries are heavy for a 248 MB
router: `gcc`, `git`, `clamav` (running), `airmon-ng`. Keeping them is a
choice, not a requirement.

**Removed on 2026-11-17** (unused, verified first): `asterisk-res-phoneprov`,
`asterisk-res-pjsip-phoneprov`, `asterisk-app-sms`,
`asterisk-format-g719/g723/g726/g729/h263/h264`, `asterisk-func-base64`,
`asterisk-func-talkdetect`, `asterisk-app-authenticate`,
`asterisk-res-clialiases`.

Phone provisioning (phoneprov) was running with nothing configured, and
hung an unused `/phoneprov` page on the web server nginx forwards. `app-sms`
is the landline SMS protocol, not the SMS gateway (smstools3). The formats
had no matching codec.

Afterwards Asterisk dropped from 73 to 60 packages (144 → 131 modules
loaded). ARI still answers `401` (loaded, waiting for a login), and a test
call to 601 played to the end. Before-state:
`/root/backups/apk-prune-20261117-121544/` (`world`, full installed list).

## 5. Open items

1. Run the whole sequence once for real: the next reset or a spare router.
2. ~~Install `slic-fxs` r6 on the live router~~: done 2026-11-17, together
   with `luci-app-slic-fxs` (doc 16). The r5 files are in
   `/root/backups/slic-fxs-r5-20261117-160223.tgz`.
3. Take a fresh LuCI backup now: the last one predates the prune, the
   firewall work, HEP and the IoT/guest networks (without it, a rebuild
   generates new Wi-Fi passwords, step 7b).
4. `router_networks.sh` was run live on 2026-12-08 (doc 19) but never on a
   freshly reset router, and not across a reboot.

## How obtained

- `/proc/mounts`, `block info`, `uci show fstab`, `/proc/mtd`, `df`, the
  ROM vs live package databases (`/rom/lib/apk/db/installed`,
  `/lib/apk/db/installed`, both `world` files).
- The 2026-11-14 boot log (`logread`: `block: attempting to load …`).
  Asterisk module change times (`ls -lc --full-time`) for when packages
  arrived: 2026-10-25 18:30–19:44 and 2026-11-05 00:12.
- Prune: `apk info -r` (reverse dependencies) before `apk del`; afterwards
  `module show`, `http show status`, `wget` on `/ari/asterisk/info`, and a
  call file to `Local/601@house`.
