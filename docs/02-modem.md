# 02 — Modem inventory

## What

| Property | Value |
|---|---|
| Identity | `sl8563-cpe-2h10` — UNISOC/Spreadtrum SL8563 LTE CPE |
| Arch | armv7l, kernel 4.4.83, proprietary firmware build 2025-07-09 |
| Serial (adb) | `<modem-serial>` |
| Storage | 128 MB NAND (124 MB `ubipac` UBI + boot chain) |
| Rootfs | ubifs, **read-only** (`ubi0:system on / type ubifs (ro)`) |
| Persistent writable | `/mnt/userdata` (a.k.a. `/mnt/data`, `/home`, `/var` — bind mounts of the same `userdata` UBI volume) |
| Free on userdata | 15.6 MB volume, 496 KB used, **14.6 MB free** |
| Init | full sysvinit (`/etc/init.d/*`) |
| adb | adbd running; USB functionfs + **adb over TCP on :5555** |
| ssh | **OpenSSH sshd RUNNING on :22** — see below |

## NAND / UBI layout (`cat /proc/mtd`, `/sys/class/ubi/ubi0/*`)

```
mtd0 splloader 256k   mtd4 ubootbak 1280k   mtd7 ubipac 124672k (UBI, mtd_num=7)
mtd1 uboot    1280k   mtd5 smlbak    768k
mtd2 sml       768k   mtd6 trustosbak 1M
mtd3 trustos    1M
```

16 UBI volumes inside `ubipac`: system 36.8M (ro root), **userdata 19.7M**,
prodnv 5.3M, recovery 14.7M, boot 9.5M, l_modem 14.7M, l_gdsp 6.3M, l_ldsp
4.3M, misc/pm_sys/fixnv/runtimenv/deltanv ~1.1M each. Sum ≈ 116M of 124M;
~8M unallocated (bad-block reserve). We will **not** touch the volume layout —
userdata's 14.6M free is plenty and safe.

## Userland (surprisingly rich)

BusyBox 1.27.2 plus a full userland: `sshd`, `scp`, `ssh`, `curl`, `tar`,
`losetup`, `python2.7`, `perl`, `sqlite3`, `strace`, `gdbserver`, `opkg` (no
feeds, useless), `nc`, `tftp` (client only). **No httpd/ftpd/tftpd, no
sftp-server binary** (`sshd_config` references `/usr/libexec/sftp-server`,
which does not exist — only `sshd_check_keys` is in `/usr/libexec/openssh/`).

## sshd details (stopped since 2026-12-13, see Security below)

From `/etc/ssh/sshd_config_readonly` (the config the running daemon uses):

```
Port 22 (listening 0.0.0.0 — netstat confirmed)
PermitRootLogin yes
PermitEmptyPasswords yes
AuthorizedKeysFile .ssh/authorized_keys
HostKey /var/run/ssh/ssh_host_*_key     (var = persistent userdata!)
```

Root's home is `/home/root` (per `/etc/passwd`) — **on persistent userdata**,
so an `authorized_keys` dropped there survives modem reboots. A router
dropbear ed25519 keypair (`/root/.ssh/id_dropbear` on the router) was generated
and its pubkey pushed to the modem at `/home/root/.ssh/authorized_keys`
(verified working — see 03).

## USB gadget — the hard constraint

- Gadget managed via configfs at `/sys/kernel/config/usb_gadget/g1`.
- Only function driver available: **`usb_f_rndis`** (`ls /sys/module | grep usb_f`).
  No `f_mass_storage`, no `f_ncm` module (NCM functions are built-in).
- Composition is firmware-controlled via `/mnt/userdata/data/usbenum.ini`:
  `virtualcn=7` → NCM4 (four NCM data channels) + diag/vendor serial ports +
  adb. The ini is persistent and could switch composition (e.g. to RNDIS),
  but **no mass-storage function exists to switch to**.
- Gadget-side network interfaces `usb0`–`usb3` exist on the modem but have no
  addresses (only `lo` configured).

**Consequence: the modem cannot present its storage as a USB block device to
the router. The only transports are adb (shell/push/pull/forward) and TCP over
the (currently unconfigured) NCM link.**

## Filesystems on the modem kernel

`/proc/filesystems`: vfat, msdos, exfat, ubifs + pseudo-fs. **No ext4, no
nfsd, no 9p** — so it can't serve NFS or host an ext4 image natively; it
would only store bytes (which is all we need).

## Security: audit and hardening (2026-12-13)

The chip and build: `UNISOC sl8563` (device tree: Spreadtrum
`sl8563-2h10`, compatible `sprd,sc9850`), distro `unisoc-initgc` 1.0 on
Yocto *sumo* (2018), build `W25.28.3`, a **userdebug** build, kernel
4.4.83. Unisoc's 8563 page calls it a Cat 6 LTE platform.

What the audit found (read over adb):

| Door | State before |
|---|---|
| root password | empty |
| sshd (OpenSSH 7.6) | `PermitRootLogin yes`, `PermitEmptyPasswords yes`, on 0.0.0.0:22 and :::22 |
| adbd | also on TCP 0.0.0.0:5555 (a root shell) |
| engpc (engineering mode) | TCP 0.0.0.0:10056 and 10057. Unisoc published CVE-2025-31713, a command injection in its "engineer mode service", for the sister chips SL8521E/SL8541E. That engpc is that service is likely, not confirmed |
| firewall | none: iptables and ip6tables empty, policy ACCEPT; `ip_forward=1` |

Who could reach them:
- **The router, and whatever it forwards there.** Verified: the router got
  the OpenSSH banner from the modem's USB-side address. While the router
  holds the LTE lease, the modem's `usb0` has an address in the same /28.
- **The mobile network**, while the modem holds the carrier address itself
  (it did during the 2026-12-12 outage, doc 18 §2e), and over IPv6 (it
  keeps a global address). Not verified from outside: that needs an outside
  scanner, which would send the address to a third party.

The fix, `scripts/router_modem_harden.sh` (`status | apply | rollback`):
- `/mnt/userdata/hardening/harden.sh` on the modem drops every new TCP
  connection on every interface except loopback, IPv4 and IPv6, so a client
  waits until it times out. The one
  exception is DNS (TCP 53) on the USB side. It also stops sshd and engpc. Replies,
  ICMP, UDP and forwarded traffic (the router's LTE data) are untouched.
  adb rides USB and `adb forward` lands on loopback, so both still work.
- engpc only serves `ttyUSB1`/`ttyUSB2` (doc 17), which nobody uses.
  **Trap: don't switch it off at boot.** Its switch, `/mnt/data/engpc.ini`,
  is also read by `/etc/init.d/usbenumfirst` (rcS S04), which builds the USB
  layout. Without `engpcenable` it falls back to `/etc/engpc/engpc.ini`,
  which says `engpcdisable`, and leaves the diag and log ports out. The
  router's `ttyUSB3`/`ttyUSB4` would then renumber, and the LTE dial and
  smsd would break at the next modem start. (Tried for 10 min on
  2026-12-13, caught by reading the script, and reverted before any
  restart.) So the switch stays on, and `harden.sh` stops engpc each run.
- The modem's `/` is read-only UBIFS, so the rules live in its RAM and are
  lost when the modem restarts (a router reboot doesn't restart it; a power
  cut does). `/etc/hotplug.d/usb/40-modem-harden` runs
  `/usr/sbin/modem-harden` whenever USB `1782:4055` appears, boot included.
  That re-runs `harden.sh` over adb and logs `modem-harden: modem hardened`.
  Between a modem start and that re-run (under a minute), sshd, engpc and
  adbd's TCP port are open as before.

Verified after apply:
- the router's connection attempts to ports 22, 5555 and 10056 never
  complete (18 SYNs dropped by the guard; 53 still passes);
- LTE data still flows (ping out of usb0);
- adb works, and smsd logged no errors;
- a simulated hotplug event re-applied the guard;
- RAM available went from 9.6 to 10.4 MB.

Still open:
- root keeps its empty password (`/etc/shadow` is on the read-only partition);
- the serial console (`ttyS1`) needs the case open;
- ~~a real modem restart (power cut) re-applying the guard is not yet tested~~.
  Seen on 2026-12-22: the modem was restarted at least eight times, and the
  guard ran by itself each time. Its firewall rules were in place after the last one.
- **Until 2026-12-22 sshd and engpc came back after every modem restart**, although
  the log said they were stopped. adb answers and `harden.sh` ran 12 s after the
  modem started, but the modem starts sshd at 16 s and engpc at 19 s: there was
  nothing to stop yet. The guard still dropped every new TCP connection from
  outside. Now `/usr/sbin/modem-harden` repeats `harden.sh` every 5 s until the
  modem has been up for 90 s and a pass finds nothing left to stop. Only then does
  it log `modem hardened`; if one survives it logs `STILL RUNNING` with its name.
  **Seen at a real modem restart** (2026-12-22, 19:01): guard in at 14 s, engpc up
  at 17 s and gone by 22 s, success logged at 91 s, both still stopped after that.
- The same evening `harden.sh` learned to leave a correct guard alone and to wait
  for the firewall lock (`iptables -w`). Repeating the old version took the rule
  out and back in on every pass, and a command that lost the lock just failed.
  25 passes in a row on the modem: the rule never missing, no errors. (This last
  version has not been through a modem restart yet.)
- If the modem restarts *again* while the helper is at work, the helper starts over:
  new 5 minutes, and nothing it knew about the previous boot counts. Before that it
  could run out of time and report a guard that was gone. (Installed
  2026-12-22; tested on the PC, not at a real double restart.)
- Tests: `scripts/tests/modem-harden.test.sh`.

The SSH path in doc 03 (`adb forward tcp:2222 tcp:22`) needs sshd: start it
for a session with `adb shell /etc/init.d/sshd start`, and stop it again
(or re-run `harden.sh`) when done.

## How obtained

From the router: `adb shell '...'` — `uname -a`, `df -h`, `mount`, `cat
/proc/mtd`, `cat /proc/partitions`, `cat /proc/cmdline`, `/sys/class/ubi/ubi0/*`
walk, `ls /sys/kernel/config/usb_gadget/`, `ls /sys/module | grep usb_f`, `cat
/mnt/userdata/data/usbenum.ini`, `ps w`, `netstat -tln`, `cat
/etc/ssh/sshd_config_readonly`, `grep root /etc/passwd`, `ls
/usr/libexec/openssh/`, `ip -o addr`, `ls /sys/class/net`, `cat
/etc/inittab`, `ls /etc/init.d`.
