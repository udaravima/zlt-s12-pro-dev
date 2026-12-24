#!/bin/sh
# Installs the packages from make-packages.sh on your router, over ssh.
#
#   sh try-it/install.sh root@192.168.1.1          the phone jack, and its pages in LuCI
#   sh try-it/install.sh root@192.168.1.1 --pbx    also the phone system (Asterisk):
#                                                  the phone is extension 100, SIP phones 201 to 203
#   sh try-it/install.sh root@192.168.1.1 --check  looks only, changes nothing
#   sh try-it/install.sh root@192.168.1.1 --remove takes the phone jack's packages off again
#
# It checks the router first and asks before it changes anything (--yes: doesn't
# ask). The mobile line (package mobiletrunk) isn't installed by this: read
# docs/22-mobile-line.md first, it needs your own emergency numbers.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
die() { echo "install: $*" >&2; exit 1; }

router='' pbx=0 yes=0 mode=install
for a; do case "$a" in
	--pbx) pbx=1 ;; --yes) yes=1 ;; --check) mode=check ;; --remove) mode=remove ;;
	-*) die "unknown option $a" ;; *) router=$a ;;
esac; done
[ -n "$router" ] || { sed -n '2,/^set/s/^# \{0,1\}//p' "$0" | sed '$d'; exit 2; }

W=$(mktemp -d)
r() { ssh -o ConnectTimeout=8 -o ControlMaster=auto -o ControlPath="$W/s" -o ControlPersist=120 "$router" "$@"; }	# asks for the password once
trap 'ssh -o ControlPath="$W/s" -O exit "$router" 2>/dev/null; rm -rf "$W"' EXIT
trap 'exit 1' INT TERM
ask() { [ $yes = 1 ] && return; printf '%s [y/N] ' "$1"; read -r a </dev/tty || a=; case "$a" in [yY]*) ;; *) echo "Nothing was changed."; exit 0 ;; esac; }

facts=$(r '
	echo "board=$(cat /tmp/sysinfo/board_name 2>/dev/null)"
	(. /etc/openwrt_release; echo "release=$DISTRIB_RELEASE")
	echo "kernel=$(uname -r)"
	echo "free=$(df -k /overlay 2>/dev/null | awk "NR==2 {print \$4}")"
	echo "ram=$(awk "/^MemAvailable/ {print \$2}" /proc/meminfo)"
	echo "asterisk=$(command -v asterisk)"
	echo "state=$(sed -n s/^state=//p /var/run/slic.state 2>/dev/null)"
	echo "have=$(apk list -I 2>/dev/null | sed -n "s/^\(slic-fxs-[^ ]*\).*/\1/p")"
') || die "can't log in to $router"
get() { echo "$facts" | sed -n "s/^$1=//p"; }

[ "$(get board)" = tozed,zlt-s12-pro ] || die "this router is a '$(get board)'. These packages are only for the ZLT S12 Pro (tozed,zlt-s12-pro); on another router they could drive the wrong pins."

if [ $mode = remove ]; then
	ask "Remove slic-fxs, its web pages and its two kernel modules from $router?"
	r 'for p in luci-app-slic-fxs slic-fxs kmod-slic-spi-cs1 kmod-mt7621-pcm-raw; do apk info -e $p >/dev/null && apk del $p; done; true'
	echo "Removed. Asterisk and /etc/config/slic stay, if you had them."
	exit 0
fi

P=$HERE/packages/$(get release)
[ -d "$P" ] || die "no packages for OpenWrt $(get release). First: sh try-it/make-packages.sh $(get release)"
(cd "$P" && sha256sum -c --quiet SHA256SUMS) || die "the packages in $P are damaged: build them again"
grep -q "kernel $(get kernel)\$" "$P/BUILD-INFO.txt" || die "the router runs kernel $(get kernel), the packages are for another one: $(head -n 1 "$P/BUILD-INFO.txt")"

need=1500; [ $pbx = 0 ] || need=20000	# KiB
echo "Router:     ZLT S12 Pro, OpenWrt $(get release), kernel $(get kernel)"
echo "Free space: $(( $(get free) / 1024 )) MiB (needs about $(( need / 1000 )) MB)"
echo "Phone jack: ${have:=$(get have)}${have:+, line state: $(get state)}$([ -n "$have" ] || echo 'not installed yet')"
[ "$(get free)" -ge $need ] || die "not enough space. $([ $pbx = 1 ] && echo 'The phone system needs a USB stick as storage (extroot): docs/15-rebuild-after-reset.md, step 2.')"
[ $pbx = 0 ] || [ "$(get ram)" -ge 40000 ] || die "only $(( $(get ram) / 1024 )) MiB of memory free; the phone system needs about 40"
[ $mode = check ] && { echo "All checks passed. Nothing was changed."; exit 0; }

ask "Install the phone jack$([ $pbx = 0 ] || echo ' and the phone system (Asterisk)') on $router?"
for f in kmod-slic-spi-cs1 kmod-mt7621-pcm-raw slic-fxs luci-app-slic-fxs; do
	set -- "$P/$f"-[0-9]*.apk
	r "mkdir -p /tmp/try-it && cat > /tmp/try-it/${1##*/}" < "$1"
done
r 'apk update >/dev/null 2>&1 || echo "(the package list could not be renewed: is the router online?)"
	apk add --allow-untrusted /tmp/try-it/*.apk && rm -rf /tmp/try-it' || die "apk refused; its message is above. The router is as before, apart from files in /tmp/try-it"
i=0; until [ "$(r 'sed -n s/^state=//p /var/run/slic.state 2>/dev/null')" = idle ]; do
	i=$((i + 1)); [ $i -lt 15 ] || die "the packages are on, but the phone line isn't ready. Look at: ssh $router logread -e slic   (docs/09-phone-port-fxs.md, §8)"
	sleep 2
done
if [ $pbx = 1 ]; then r slic-asterisk-setup || die "the phone system's setup stopped; its message is above"; fi
echo
echo "Done. Lift the handset: you should hear a dial tone."
echo "Ring the phone from here: ssh $router 'echo \"ring 8\" > /var/run/slic.ctl'"
if [ $pbx = 1 ]; then echo "Dial 601 for a test sound. The SIP accounts and passwords are listed above, and in LuCI under Services, Phone, Accounts."; fi
