# Try it on your own ZLT S12 Pro

Two commands on your PC bring the phone jack back to life on OpenWrt: dial tone, ringing with caller
ID, calls. The first builds the packages, the second puts them on the router.

**You need**

- a **ZLT S12 Pro** that already runs **OpenWrt 25.12.6 or 25.12.7** (its board name is
  `tozed,zlt-s12-pro`). These packages must not go on any other router: they switch pins by number;
- a PC with Linux, macOS, or Windows with WSL, and **podman or docker**. About 5 GB of free disk while
  it builds. The build took 15 minutes on our PC with a fast line, 25 with all the tests; an older PC
  or a slow line can need an hour;
- an ordinary analog phone in the router's phone jack;
- for the phone system (extensions, SIP phones): a USB stick as extra storage
  ([docs/15](../docs/15-rebuild-after-reset.md), step 2), because the router's own memory is too small.

**Do this**

```sh
git clone https://github.com/udaravima/zlt-s12-pro-dev.git && cd zlt-s12-pro-dev
sh try-it/make-packages.sh root@192.168.1.1      # your router's address; it only asks for the release
sh try-it/install.sh root@192.168.1.1 --check    # looks, changes nothing
sh try-it/install.sh root@192.168.1.1            # the phone jack
sh try-it/install.sh root@192.168.1.1 --pbx      # and the phone system
```

Lift the handset: you should hear a dial tone. With the phone system, dial `601` for a test sound,
or `100` from a SIP phone to ring the house phone.

**To take it off again:** `sh try-it/install.sh root@192.168.1.1 --remove`

## Why there is nothing to download ready-made

The phone's chip only answers to a library from its maker, Microsemi. That library has no licence that
lets anybody pass it on, so a finished `slic-fxs` package can't be offered here. `make-packages.sh`
fetches the library to your PC and builds the package there. **Keep that package for yourself.**

The build runs in OpenWrt's own build container. Your files aren't opened to it: the sources go in and
the packages come out through a pipe.

## What you get

| Package | What it does | Installed by `install.sh` |
|---|---|---|
| `kmod-slic-spi-cs1`, `kmod-mt7621-pcm-raw` | kernel modules: the phone chip and its sound | yes |
| `slic-fxs` | the phone jack's program, and the setup of the phone system | yes |
| `luci-app-slic-fxs` | the pages Services → Phone in the router's web page | yes |
| `mobiletrunk` | the SIM's calls on the house phone, and the phone menu "call your house" | **no**, see below |

**The mobile line** (`mobiletrunk`) is for the adventurous. Read [docs/22](../docs/22-mobile-line.md)
first. It was only ever used on one router with one mobile network (Dialog, Sri Lanka). Before you
start it, put **your country's emergency numbers** and the name of your internet connection into
`/etc/config/mobiletrunk`: the defaults are Sri Lanka's, `119 110 1990 112`.

**Safety:** the phone line carries up to about 100 V while the phone rings. Don't touch the bare wires, and plug in
only a phone, never a wall socket of the phone company ([docs/09](../docs/09-phone-port-fxs.md) §8).

## After an OpenWrt upgrade

Kernel modules fit exactly one release. After an upgrade the phone jack stays silent until you run
both commands again.

## When something goes wrong

| What you see | What to do |
|---|---|
| `no working podman or docker found` | start Docker Desktop, or install podman |
| `stopped in in-sdk.sh` | the end of the log is on the screen, all of it in `try-it/failed.log`. Please open an issue with its last 30 lines |
| `no packages for OpenWrt …` | the router runs another release than you built for: run `make-packages.sh` with the router's address |
| no dial tone | `ssh root@<router> 'cat /var/run/slic.state; logread -e slic'`, then [docs/09](../docs/09-phone-port-fxs.md) §6 and §8 |
| the phone is dead after the router crashed | on purpose: if loading the modules ever crashes the router, the next start skips them. How to switch them on again: [docs/09](../docs/09-phone-port-fxs.md) §10 |

**It was tested like this:** every package built for both releases in the container, and installed on
the factory-fresh OpenWrt system of this router running in an emulator. Only one real router has it so
far. If it works on yours, or doesn't, please say so in an issue.
