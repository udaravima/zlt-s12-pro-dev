# Module 1: Hardware Architecture & Embedded Linux (Weeks 1–3)

## Learning Outcomes

By the end of Module 1, students will be able to:
1. **Explain** the architectural division of labor in a dual-SoC embedded router/modem appliance (control-plane MIPS router vs. baseband ARM modem) (`Understand`).
2. **Analyze** embedded flash storage layouts (NOR/NAND MTD partitions, SquashFS + OverlayFS, UBI/UBIFS, and USB extroot) and their failure modes (`Analyze`).
3. **Trace** USB composite gadget enumeration (`configfs`, CDC-NCM, multiplexed AT serial ports, and ADB) across host and device kernels (`Analyze`).
4. **Apply** cross-compilation toolchains (`musl` vs. `glibc`, static linking, and 32-bit `time_t` / `off_t` ABI constraints) to build portable binaries for legacy embedded kernels (`Apply`).
5. **Describe** how analog telephony hardware (FXS / SLIC chips) interfaces with Linux via SPI control buses and PCM time-division multiplexed audio buses (`Understand`).

---

## 1. Dual-SoC Embedded Appliance Architecture

Consumer and industrial cellular routers (such as the ZLT S12 Pro reference platform) are rarely single-chip systems. Instead, they pair two independent Linux computers inside one plastic enclosure:

| Subsystem | Router SoC (Host) | Modem SoC (Device / Peer) |
|---|---|---|
| **Processor** | MediaTek MT7621 (Dual-core MIPS32 `mipsel_24kc`, 4 threads) | UNISOC SL8563 (ARMv7-A `armv7l`, Cortex-A7 class + Baseband DSP) |
| **Operating System** | OpenWrt (Linux 6.12, `musl` libc, `procd` init, `apk` package manager) | Vendor Yocto Linux (Linux 4.4, `glibc`, SysVinit) |
| **Memory** | 256 MB RAM (248 MB usable), `/tmp` on `tmpfs` (~121 MB) | Constrained RAM (~10 MB free after baseband & Android/Yocto daemons) |
| **Non-Volatile Storage** | 16 MB SPI NOR Flash (90% full out-of-box) | 128 MB Raw NAND Flash (UBI/UBIFS, 16 volumes) |
| **Primary Role** | Routing, Wi-Fi, NAT/Firewall, SIP PBX (Asterisk), FXS Handset | LTE Radio, Baseband DSP, SIM management, Cellular Voice & SMS |
| **Interconnect** | Internal USB 2.0/3.0 Host (`xhci`) + SPI/PCM to SLIC | USB Device Gadget (`configfs`) presenting NCM + Serial + ADB |

```mermaid
flowchart TB
    subgraph RouterSoC["Router SoC: MT7621 (MIPS, Linux 6.12, musl)"]
        CPU1["MIPS32r2 Dual-Core"]
        NOR["16 MB SPI NOR (SquashFS + JFFS2)"]
        USB_EXT["External USB Extroot (ext4)"]
        SPI_PCM["SPI Control + PCM Audio Bus"]
        XHCI["Internal USB Host (xhci)"]
    end

    subgraph SLIC_HW["Analog Telephony Front-End"]
        SLIC["Le9641 SLIC (FXS)"]
        RJ11["RJ11 Analog Phone Port"]
    end

    subgraph ModemSoC["Modem SoC: UNISOC (ARMv7l, Linux 4.4, glibc)"]
        CPU2["ARMv7l Application Processor"]
        NAND["128 MB Raw NAND (UBI / UBIFS)"]
        GADGET["USB Gadget (configfs)"]
        DSP["Cellular Baseband DSP + RF"]
    end

    CPU1 --- NOR
    CPU1 --- USB_EXT
    CPU1 --- SPI_PCM
    SPI_PCM --- SLIC
    SLIC --- RJ11
    XHCI <-->|"Internal PCB USB Traces"| GADGET
    GADGET --- CPU2
    CPU2 --- NAND
    CPU2 <-->|"Shared Memory IPC (SIPC)"| DSP
```

### Why Two SoCs?
1. **Regulatory & Proprietary Isolation:** Cellular baseband stacks require carrier certification and rely on closed-source DSP firmware and vendor-locked legacy kernels (Linux 4.4).
2. **Lifecycles:** The router SoC can run mainline-adjacent open-source firmware (OpenWrt with Linux 6.12) while treating the modem as a peripheral—or, in advanced designs, as a **networked compute peer**.

---

## 2. Embedded Flash, Filesystems, and the Extroot Pattern

Unlike desktop SSDs with Flash Translation Layers (FTLs), embedded systems expose raw flash via Linux **Memory Technology Devices (MTD)**.

### Router Storage: NOR Flash + SquashFS + OverlayFS
On a 16 MB SPI NOR flash, partitions are tightly packed:
- `mtd0`–`mtd3`: Bootloader (`u-boot`), environment, vendor config, and RF calibration (`factory`).
- `mtd4` (`firmware`): Container holding `mtd5` (`kernel`, ~3.2 MB) and `mtd6` (`rootfs`, ~12.5 MB).
- `mtd6` splits into a read-only compressed **SquashFS** image (~9 MB) and `mtd7` (`rootfs_data`, ~3.6 MB writable **JFFS2**).

Linux mounts SquashFS as `/rom` and JFFS2 as `/overlay`, combining them via **OverlayFS** into `/`. Writes copy-up to `/overlay/upper`; deletes create whiteout entries.

> [!WARNING]
> **The Extroot Fallback Trap:** To install large packages (such as Asterisk PBX, ~15–20 MB), engineers pivot `/overlay` onto an external USB `ext4` stick (**extroot**). However:
> 1. `/var` on OpenWrt is usually a symlink to `/tmp` (`tmpfs` in RAM). Any daemon storing spools, CDRs, or logs under `/var` loses them on reboot.
> 2. If the USB stick fails to mount at boot, the router silently falls back to the 3.6 MB internal JFFS2 overlay. Persistent logs written to `/srv/log` will then land on internal flash unless strictly size-capped (e.g., 1 MiB circular log cap).

### Modem Storage: Raw NAND + UBI/UBIFS
Raw NAND flash suffers from bad blocks and requires wear leveling. Linux solves this with **UBI** (Unsorted Block Images) layered over MTD, and **UBIFS** layered over UBI. On the reference modem, a 124 MB `ubipac` MTD partition hosts 16 UBI volumes—including a **read-only** `system` rootfs, baseband DSP images (`l_modem`, `l_gdsp`, `l_ldsp`), and a writable `userdata` volume (~19 MB).

Because `/` is read-only UBIFS:
- System configuration files (like `/etc/shadow` or `/etc/init.d/*`) cannot be permanently modified without reflashing.
- Runtime hardening rules (`iptables`, stopped daemons) live only in RAM and vanish on modem power loss, requiring the host router to re-apply them via USB hotplug events.

---

## 3. USB Composite Gadgets & Serial Port Multiplexing

The physical link between the Router SoC and Modem SoC is an internal USB bus. On the modem side, the Linux **USB Gadget (`configfs`)** framework composes a single USB device into multiple simultaneous interfaces:

1. **CDC-NCM Network Interfaces (`usb0`–`usb3`):** High-throughput Ethernet-over-USB frames carrying IPv4/IPv6 cellular WAN data.
2. **Multiple Serial Interfaces (`ttyUSB0`–`ttyUSB4`):**
   - **3 Independent AT Command Channels (`ttyUSB0`, `ttyUSB3`, `ttyUSB4`):** Routed inside the modem to an AT multiplexer (`atrouter`).
   - **2 Binary Diagnostics/Logging Channels (`ttyUSB1`, `ttyUSB2`):** Served by the vendor engineering daemon (`engpc`).
3. **ADB (`functionfs`):** Android Debug Bridge providing shell execution, file push/pull, and TCP port forwarding (`adb forward tcp:4580 tcp:4580`).

### Case Study 1.1: The Contended AT Port & Unsolicited `+CREG` Trap
In an early deployment of the reference platform, both the LTE WAN dialer (`wwan`) and the SMS daemon (`smsd`) were accidentally configured to use the same serial port (`ttyUSB4`). It appeared to work only by coincidence: `wwan` dialed at boot before `smsd` started.

When the engineers separated workloads—assigning one job per AT channel (`ttyUSB3` for LTE dial, `ttyUSB4` for `smsd`, `ttyUSB0` for voice/tools)—the very first LTE dial on `ttyUSB3` failed with `"Unsupported modem"`.

**Root Cause:** While `ttyUSB3` had no reader open, the modem kernel buffered unsolicited network registration reports (`+CREG: ...`) in its serial TX queue. When the dialer opened `ttyUSB3` and sent `ATI` (query manufacturer), it read the stale `+CREG` string instead of the manufacturer ID!  
**Fix:** Disable unsolicited registration reports modem-wide (`AT+CREG=0`) and flush stale input buffers before issuing AT handshakes.

### Case Study 1.2: USB Composition Coupling & Port Renumbering
During modem security hardening, engineers noticed `engpc` listening on open TCP ports and serving only unused diagnostic serial ports (`ttyUSB1`/`ttyUSB2`). Turning off `engpc` in its boot configuration file (`/mnt/data/engpc.ini`) seemed like an obvious win.

**The Trap:** Reading the modem's early init script (`/etc/init.d/usbenumfirst`) revealed that it reads `engpc.ini` to decide which USB gadget functions to bind. Disabling `engpc` at boot removes `ttyUSB1` and `ttyUSB2` from the USB descriptor—causing the router's kernel to **renumber** `ttyUSB3` and `ttyUSB4` to `ttyUSB1` and `ttyUSB2`, silently breaking both LTE internet and SMS on the next modem power cycle!  
**Engineering Lesson:** Never modify USB gadget composition without auditing host-side device enumeration (or binding by USB interface number / `bInterfaceNumber` rather than sequential `ttyUSB*` index).

### Case Study 1.3: The Port That Came Back Under Another Name
One evening the modem was restarted during unrelated work. Internet and voice recovered within two minutes. SMS stayed dead for **12.5 hours**, and the alerts said "modem missing" although the modem was working.

**Root Cause, link by link:**
1. The SMS daemon keeps its port open all the time. When the modem left the USB bus, the daemon still held a file descriptor on `/dev/ttyUSB4`.
2. The kernel can't give a minor number to a new device while a process still holds the old one. So when the modem returned, its SMS port got the next free name: `ttyUSB5`.
3. The daemon kept retrying the dead `ttyUSB4`. The device behind it no longer existed.
4. The monitoring searched for the *name* `ttyUSB4`, so it reported the wrong fault.

**The timing problem inside the fix:** a hotplug hook has to stop the daemon *before* the modem returns, about 17 s after it left. The obvious trigger is the `remove` event of the USB device itself. Measured on the router, one departure produced 15 `remove` events, handled at about two per second, and the device's own event came **last**, at +10 s. Waiting for it leaves 7 s. Acting on the *first* `remove` of any kind leaves about 16 s.

**Engineering Lessons:** a device name is not an identity (match the USB vendor/product ID). An open file descriptor outlives the hardware behind it. And measure the order of events before you choose which one to trust.

---

## 4. Cross-Compilation & The 32-Bit Kernel ABI Trap

Building software for a dual-SoC appliance requires juggling **three architectures** on one developer workstation:
1. **Host (`x86_64`, `glibc`, Linux 6.x):** Runs unit tests, sanitizers (ASan/UBSan), and integration suites.
2. **Router (`mipsel_24kc`, `musl`, Linux 6.12):** Built via the OpenWrt SDK (`gcc` + `musl`).
3. **Modem (`armv7l`, `glibc` static, Linux 4.4):** Built via `arm-linux-gnueabihf-gcc -static`.

### Static Linking vs. Dynamic Linking (`musl` vs. `glibc`)
- On the **router**, we compile dynamically against the target OpenWrt SDK's `musl` libc. `musl` is tiny, strictly POSIX-compliant, and matches the router's exact shared libraries.
- On the **modem**, the vendor's Yocto sysroot (circa 2018) is unavailable or mismatched with modern host toolchains. Compiling a **statically linked** ARM binary (`-static`) embeds the C library into the executable so it runs on the modem with zero external shared-library dependencies.

### Case Study 1.3: The 64-bit `time_t` (`Y2038`) Kernel `ioctl` Mismatch
Modern Linux distributions (Debian 12+/Ubuntu 24.04+) ship `arm-linux-gnueabihf-gcc` with **64-bit `time_t` and 64-bit file offsets enabled by default** (`_TIME_BITS=64`, `_FILE_OFFSET_BITS=64`) to mitigate the Year 2038 problem on 32-bit architectures.

When `modemaudio` (which opens ALSA PCM devices via `tinyalsa`) was compiled with default flags and deployed to the modem's **Linux 4.4.83** kernel, every ALSA `ioctl()` call failed immediately with `ENOTTY` or `EINVAL`.

**Why?** Linux `ioctl` command numbers encode `sizeof(struct ...)` directly into the 32-bit request integer using the `_IOWR(type, nr, datatype)` macro:
```c
// Kernel 4.4 expects struct snd_pcm_status with 32-bit struct timespec (8 bytes)
// Modern toolchain with _TIME_BITS=64 defines struct timespec as 16 bytes!
// Result: sizeof(struct snd_pcm_status) changes -> ioctl request ID changes -> Kernel rejects it!
```
**The Fix:** Explicitly undefine the 64-bit ABI macros when targeting pre-5.6 32-bit kernels:
```sh
arm-linux-gnueabihf-gcc -std=gnu11 -Wall -Wextra -Os -s -static \
    -U_TIME_BITS -U_FILE_OFFSET_BITS \
    -o modemaudio modemaudio.c dtmf.c ... -lm
```

---

## 5. Hardware Interfacing: Reviving an Analog RJ11 FXS Port

Many cellular routers include an RJ11 port driven by a **SLIC** (Subscriber Line Interface Circuit), such as the Microsemi/Microchip **Le9641**. Unlike a sound card, a SLIC must generate high-voltage analog telephony signals:
- **On-Hook DC Feed:** ~48 V DC battery voltage on the Tip/Ring pair.
- **Ringing Signal:** ~60–90 V RMS AC at 20–25 Hz.
- **Hook-Switch Supervision:** Detecting DC loop current when the user lifts the handset (off-hook).
- **Voice Audio:** Full-duplex 8 kHz PCM audio.

### Kernel vs. Userspace Split
To drive the Le9641 from OpenWrt without bloating the kernel:
1. **SPI Control Bus (Kernel Module 1):** Exposes low-level register read/write transactions to the SLIC's control registers.
2. **PCM / TDM Audio Bus (Kernel Module 2):** Configures the SoC's TDM/PCM DMA engine to stream 8 kHz linear or G.711 audio frames into a ring buffer accessible via a character device.
3. **Userspace FXS Daemon:** Runs Microsemi's VoicePath API (`VP-API-II`) in userspace—handling line states (ringing, dial tone, caller ID FSK modulation, DTMF decoding, and bridging audio to Asterisk). Keeping complex protocol state in userspace prevents a bug in caller-ID generation from panicking the Linux kernel.

---

## 6. Discussion Questions

1. **Storage Resilience:** If an embedded router's USB extroot fails to mount after a power outage, what architectural mechanisms (both in `init` scripts and in C daemons) can prevent the fallback 3.6 MB JFFS2 partition from filling to 100% and bricking configuration writes?
2. **ABI Evolution:** Why did the Linux kernel community choose to encode `sizeof(struct)` into `ioctl` request numbers? How does this trade off silent memory corruption against backward compatibility when `time_t` transitions from 32-bit to 64-bit?
3. **Device Naming:** In Case Study 1.2, disabling a USB gadget function renumbered `/dev/ttyUSB*`. How would you write a Linux `udev` or OpenWrt `hotplug.d` rule to create deterministic symlinks (e.g., `/dev/modem-at-voice`, `/dev/modem-at-sms`) independent of enumeration order?
4. **Static vs. Dynamic:** What are the security and operational trade-offs of deploying a statically linked `glibc` binary onto a read-only vendor modem filesystem versus building a dynamically linked `musl` binary?

---

## 7. Further Reading

- **Linux Kernel Documentation:** *USB Gadget Configfs* (`Documentation/usb/gadget_configfs.rst`) and *UBI / UBIFS* (`Documentation/filesystems/ubifs.rst`).
- **Y2038 & 32-bit Linux ABI:** Arnd Bergmann, *"Y2038: 64-bit time_t on 32-bit architectures"* (LWN.net / Linux 5.6 ABI notes).
- **OpenWrt Architecture:** OpenWrt Developer Guide — *Extroot configuration*, *procd init system*, and *SquashFS/OverlayFS*.
- **Embedded Linux Systems:** Chris Simmonds, *Mastering Embedded Linux Programming* (3rd Ed.), Chapters 1–7 (Toolchains, Bootloaders, Storage, Filesystems).
