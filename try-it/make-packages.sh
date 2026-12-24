#!/bin/sh
# Builds all packages for the ZLT S12 Pro on your own PC, inside a container.
#
#   sh try-it/make-packages.sh 25.12.7             for this OpenWrt release
#   sh try-it/make-packages.sh root@192.168.1.1    asks the router which release it runs
#   sh try-it/make-packages.sh 25.12.7 --test      also runs the mobile line's own tests
#
# Needs podman or docker, about 5 GB of disk while it runs, and the internet.
# Nothing is installed on your PC. The packages land in try-it/packages/<release>/.
#
# Why you build them yourself: slic-fxs contains Microsemi's chip library, which nobody but
# Microsemi may hand out. This fetches it to your PC. So keep slic-fxs for yourself.
#
# The kernel modules fit only the release they were built for. After an OpenWrt
# upgrade, build again.
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
die() { echo "make-packages: $*" >&2; exit 1; }
say() { echo "== $*"; }

want=${1:-} tests=0
[ "${2:-}" = --test ] && tests=1
case "$want" in
*@*)	board=$(ssh -o ConnectTimeout=8 "$want" 'cat /tmp/sysinfo/board_name; . /etc/openwrt_release; echo "$DISTRIB_RELEASE"') || die "can't ask $want"
	[ "$(echo "$board" | head -n 1)" = tozed,zlt-s12-pro ] || die "that router is a '$(echo "$board" | head -n 1)', not a tozed,zlt-s12-pro"
	want=$(echo "$board" | tail -n 1) ;;
esac
echo "$want" | grep -Eq '^25\.12\.[0-9]+$' || die "give an OpenWrt release (25.12.x) or your router's address, for example root@192.168.1.1"

ENGINE=${ENGINE:-}
if [ -z "$ENGINE" ]; then
	for e in podman docker; do "$e" info >/dev/null 2>&1 && ENGINE=$e && break; done
fi
[ -n "$ENGINE" ] || die "no working podman or docker found"
SDK=docker.io/openwrt/sdk:ramips-mt7621-$want	# OpenWrt's own build image
ARM=docker.io/library/debian:trixie-slim	# for the one program that runs on the modem

W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; trap 'exit 1' INT TERM
OUT=$HERE/try-it/packages/$want

# The sources go in and the results come out as a tar stream. No folder of
# yours is opened to the container, and no file ends up owned by someone else.
run() {	# run <image> <script> <input.tar> <output.tar> <log> [setting...]
	i=$1 s=$2 in=$3 out=$4 l=$5; shift 5
	"$ENGINE" run --rm -i --platform linux/amd64 $(printf ' -e %s' "$@") "$i" \
		sh -c "$(cat "$HERE/try-it/$s")" < "$in" > "$out" 2> "$l" ||
		{ tail -n 25 "$l" >&2; cp "$l" "$HERE/try-it/failed.log"; die "stopped in $s; the whole log is try-it/failed.log"; }
}
(cd "$HERE" && tar -cf "$W/src.tar" --exclude=.git --exclude=build --exclude=vendor --exclude=vpapi --exclude=tinyalsa \
	--exclude=.venv --exclude=__pycache__ --exclude='*.apk' fxs trunk try-it/in-sdk.sh \
	scripts/router_lte_failover.sh)	# one of the tests reads the last one

for i in "$SDK" "$ARM"; do
	"$ENGINE" image inspect "$i" >/dev/null 2>&1 && continue
	say "Downloading $i"
	"$ENGINE" pull -q --platform linux/amd64 "$i" >/dev/null || die "can't download $i (is there an OpenWrt $want?)"
done

say "Building the modem's program$([ $tests = 0 ] || echo ' and running the tests')"
run "$ARM" in-debian.sh "$W/src.tar" "$W/modem.tar" "$W/arm.log" TESTS=$tests
say "Building the packages for OpenWrt $want (a few minutes)"
mkdir "$W/in"; tar -xf "$W/src.tar" -C "$W/in"; tar -xf "$W/modem.tar" -C "$W/in"
tar -cf "$W/src2.tar" -C "$W/in" fxs trunk
run "$SDK" in-sdk.sh "$W/src2.tar" "$W/out.tar" "$W/sdk.log" RELEASE="$want"

mkdir "$W/out"; tar -xf "$W/out.tar" -C "$W/out"
(cd "$W/out" && sha256sum -c --quiet SHA256SUMS) || die "the packages arrived damaged"
rm -rf "$OUT.old"; [ ! -e "$OUT" ] || mv "$OUT" "$OUT.old"
mkdir -p "$(dirname "$OUT")"; mv "$W/out" "$OUT"; rm -rf "$OUT.old"
say "Done: try-it/packages/$want"
ls "$OUT"
echo
echo "Next: sh try-it/install.sh root@<your router>"
