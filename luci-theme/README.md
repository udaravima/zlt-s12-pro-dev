# Three looks for LuCI

They work on any router with OpenWrt 25.12, not only on the ZLT S12 Pro that the rest of this project is about.

LuCI is the web page you use to set up an OpenWrt router. These three looks change how it appears, and nothing about how it works: same menus, same pages, same settings.

**[Try them in your browser](https://udaravima.github.io/zlt-s12-pro-dev/)**: real LuCI pages, frozen, with no router behind them.

### Black Forest

![A polar bear standing in a dark forest made of dots, with the sign-in form beside it](pictures/blackforest.jpg)

The trees, the ground and the bear are clouds of dots. Your pointer carries a lantern. A few seconds after you stop, the wind dies down and nothing is drawn any more.

At night there are fireflies, and some of them gather round your lantern. Click or tap a tree and a ring of light runs out from it through the forest, throwing the fireflies aside.

The *Forest* button holds its choices; the fireflies can be turned off there. Under *Advanced* are sliders for dot size, density, branching trees, leaves, mist, the number of fireflies and the strength of the ring. They are remembered in your browser; *Start again* takes them back.

### Polaris

![The northern sky around the pole star, with the sign-in form beside it](pictures/polaris.jpg)

The real night sky, turned to where it is at this moment. Drag it like a star wheel.

### polarbear

![A white bear looking over the edge of the sign-in form](pictures/polarbear.jpg)

The quiet one: white fur on sea ice by day, dark water by night. The bear shuts its eyes while you type your password.

All three have a day and a night version, and a menu that folds away on a phone. [Black Forest](pictures/blackforest-overview.jpg), [Polaris](pictures/polaris-overview.jpg) and [polarbear](pictures/polarbear-overview.jpg) on an ordinary page.

## Install

You need OpenWrt 25.12 with LuCI, its standard Bootstrap theme, and about 550 KB of free space. Sign in to the router with SSH, then:

```sh
cd /root
wget -O /tmp/looks.tar.gz https://codeload.github.com/udaravima/zlt-s12-pro-dev/tar.gz/refs/heads/main
tar -xzf /tmp/looks.tar.gz zlt-s12-pro-dev-main/luci-theme/theme
sh zlt-s12-pro-dev-main/luci-theme/theme/install.sh apply
```

The download is the whole project, a few MB in the router's memory; only the looks are unpacked.

This installs all three and switches to polarbear. The installer asks LuCI for its sign-in page before and after. If the page doesn't come up with the new look, it switches back by itself.

The address starts with `codeload` on purpose. GitHub's usual download link answers with a redirect, and the `wget` in a fresh OpenWrt 25.12.6 hangs on it.

**Change the look:** in LuCI, open *System*, *System*, *Language and Style* and pick a *Design*. Or:

```sh
sh /root/zlt-s12-pro-dev-main/luci-theme/theme/install.sh apply --look blackforest    # or polaris, polarbear
```

**Show your network's name and your internet links** in the menu, best link first. `wan` and `wwan` are the names under *Network*, *Interfaces*:

```sh
sh /root/zlt-s12-pro-dev-main/luci-theme/theme/install.sh apply --network "Example home" --link wan=Fibre --link wwan=4G
```

## Go back

```sh
sh /root/zlt-s12-pro-dev-main/luci-theme/theme/install.sh rollback
```

LuCI returns to the theme you had before, and the files of the looks are removed. If you can't open the web page at all, this is enough:

```sh
uci set luci.main.mediaurlbase=/luci-static/bootstrap; uci commit luci
```

## What it changes on the router

- It adds its own files in `/www/luci-static` and `/usr/share/ucode/luci/template/themes`, about 270 KB. Bootstrap isn't touched: the looks load its stylesheet underneath their own.
- It adds the three looks to `/etc/config/luci`, after saving a copy in `/root/backups`.
- It lists its files in `/etc/sysupgrade.conf`, so they survive an upgrade that keeps your settings.

Nothing is loaded from the internet while you use it. The font, the stars and the forest all come from your router.

## What it costs

The router only hands out files. The drawing is done by the device you look at it with. For Black Forest while it moves, on a laptop with built-in Intel graphics:

| Quality | Dots on the sign-in page | One processor core |
|---|---|---|
| Full | 1.39 million | 18 % |
| Medium | 0.66 million | 15 % |
| Light | 0.26 million | 8 % |

A few dots come first and the rest fills in, so a page doesn't wait for the forest. More density means more dots on every page you open.

An empty page takes 4 % in the same measurement. By itself it picks a level that suits the device, and the *Forest* button lets you choose. Without a graphics chip it shows a still picture. The fireflies and the ring add about 5 % to the graphics chip's time per picture; the table was measured without them. "Reduce motion" in your device's settings stops the wind, the fireflies and the ring.

## Tested, and not tested

Tested in Chrome, on OpenWrt 25.12.6: 19 LuCI pages in each look, by day, by night and at phone size, plus installing, switching and going back.

Black Forest also runs smoothly on one recent top phone. That was before the fireflies and the ring.

Not tested yet: Firefox, Safari, ordinary and older phones, battery use, other OpenWrt versions, and the pages of most add-ons. If you try one of these, please open an issue and say how it went, also if it simply worked.

## For developers

All of this runs on your PC, from this folder, and needs podman. The page tests also need Chrome and `playwright-core`.

```sh
sh theme/test-install.sh                          # install, switch, go back, in a throwaway OpenWrt
LOOK=blackforest node theme/check-pages.js        # real LuCI pages; LOOK=polaris, or leave it out for polarbear
node tools/make-demo.js                           # make demo/ again
node tools/check-demo.js                          # try the demo as a visitor would
```

## Licences

The looks are under the [Apache License 2.0](LICENSE), the same as LuCI, whose page frame they build on. The font is [Schibsted Grotesk](https://github.com/schibsted/schibsted-grotesk), under the [SIL Open Font License](theme/static/SchibstedGrotesk-LICENSE.txt). The stars come from [d3-celestial](https://github.com/ofrohn/d3-celestial) by Olaf Frohn, under the [BSD 3-Clause licence](theme/polaris/STARS-LICENSE.txt).
