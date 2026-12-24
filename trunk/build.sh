#!/bin/sh
# Build the mobile-line trunk package into trunk/build/:
#   modemaudio   (ARM, static, runs on the modem; shipped inside the package)
#   mobiletrunk-*.apk  (mobiled, trunkd, housecall and its voice, trunk-setup, init/hotplug, modemaudio)
#
#   sh trunk/build.sh               tests, modemaudio, package
#   sh trunk/build.sh modemaudio    only the modem's program
#   sh trunk/build.sh package       only the package, with the modemaudio that is there
#
# Prereqs: OpenWrt SDK 25.12.6 ramips/mt7621 at $SDK, arm-linux-gnueabihf-gcc,
# and `sh trunk/modemaudio/fetch-tinyalsa.sh` run once.
set -e
PART=${1:-all}
JOBS=${JOBS:-$(n=$(nproc 2>/dev/null || echo 1); [ "$n" -le 8 ] || n=8; echo "$n")}
case "$PART" in all|modemaudio|package) ;; *) echo "usage: build.sh [modemaudio|package]"; exit 2 ;; esac
SDK=${SDK:-$HOME/owrt-sdk/openwrt-sdk-25.12.6-ramips-mt7621_gcc-14.3.0_musl.Linux-x86_64}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/build
TA=$HERE/modemaudio/tinyalsa
mkdir -p "$OUT"

# --- 1. tests must pass ---
[ "$PART" != all ] || make -C "$HERE" test

if [ "$PART" != package ]; then
# --- 2. tinyalsa fetched ---
[ -f "$TA/include/tinyalsa/pcm.h" ] || { echo "run sh trunk/modemaudio/fetch-tinyalsa.sh first"; exit 1; }

# --- 3. modemaudio for the modem (ARM, static). -U_TIME_BITS/-U_FILE_OFFSET_BITS
# keep 32-bit time and file offsets: the modem's old kernel rejects the 64-bit ALSA ioctls.
arm-linux-gnueabihf-gcc -std=gnu11 -Wall -Wextra -Os -s -static -U_TIME_BITS -U_FILE_OFFSET_BITS \
	-I"$TA/include" -I"$HERE/modemaudio" -o "$OUT/modemaudio" "$HERE/modemaudio/modemaudio.c" "$HERE/modemaudio/dtmf.c" "$HERE/modemaudio/keylog.c" \
	"$TA/src/pcm.c" "$TA/src/pcm_hw.c" "$TA/src/limits.c" "$TA/src/mixer.c" "$TA/src/mixer_hw.c" \
	"$HERE/modemaudio/stub.c" -lm
echo "built modemaudio: $(file -b "$OUT/modemaudio" | cut -d, -f1-2)"
fi
[ "$PART" != modemaudio ] || exit 0
[ -s "$OUT/modemaudio" ] || { echo "no $OUT/modemaudio: run sh trunk/build.sh modemaudio first"; exit 1; }

# --- 4. the package, through the SDK (same feed steps as fxs/build.sh) ---
REPO=$(cd "$HERE/.." && pwd)
[ -f "$SDK/feeds.conf" ] || cp "$SDK/feeds.conf.default" "$SDK/feeds.conf"
sed -i '/^src-link zltphone /d' "$SDK/feeds.conf"
echo "src-link zltphone $REPO" >> "$SDK/feeds.conf"
(cd "$SDK" && ./scripts/feeds update zltphone >/dev/null &&
	./scripts/feeds install -p zltphone mobiletrunk >/dev/null)
linked=$(readlink -f "$SDK/feeds/zltphone")
[ "$linked" = "$REPO" ] || { echo "SDK feed zltphone -> $linked, expected $REPO"; exit 1; }
echo "feed zltphone -> $linked"
grep -q '^CONFIG_PACKAGE_mobiletrunk=m' "$SDK/.config" 2>/dev/null || {
	[ -f "$SDK/.config" ] || make -C "$SDK" defconfig >/dev/null
	echo 'CONFIG_PACKAGE_mobiletrunk=m' >> "$SDK/.config"
	make -C "$SDK" defconfig >/dev/null
}
make -C "$SDK" package/mobiletrunk/clean >/dev/null
# Only a package newer than this stamp is this build's. (Not -newer the build
# log: make writes to it after the package exists, so it is always newer.)
: > "$OUT/.compile-start"
if ! make -C "$SDK" -j"$JOBS" package/mobiletrunk/compile V=s > "$OUT/mobiletrunk-build.log" 2>&1; then
	grep -E 'error|Error' "$OUT/mobiletrunk-build.log" | head -n 20; exit 1
fi

# --- collect the package ---
rm -f "$OUT"/*.apk
apks=$(find "$SDK/bin" -name 'mobiletrunk-[0-9]*.apk' -newer "$OUT/.compile-start")
# with nothing found, ls -t would list the cwd and pick a random file
[ -n "$apks" ] || { echo "no package built for mobiletrunk"; exit 1; }
apk=$(ls -t $apks | head -n 1)
cp "$apk" "$OUT/"
echo "package $(basename "$apk")"
echo "install on the router: scp -O $OUT/mobiletrunk-*.apk root@ROUTER:/tmp/ && ssh root@ROUTER 'apk add --allow-untrusted /tmp/mobiletrunk-*.apk'"
echo "then, with no call active: trunk-setup apply   (an upgrade keeps the old programs running and the old dialplan; this renews both)"
echo "before the first apply: set the emergency list / enabled in /etc/config/mobiletrunk"
