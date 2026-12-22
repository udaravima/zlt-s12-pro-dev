#!/bin/sh
# Runs ON THE ROUTER (OpenWrt 25.x, BusyBox ash).
#
# Close the LTE modem's open doors (doc 02 §security, doc 17).
#
#   status    what is open on the modem and whether the guard is in place (read-only; default)
#   apply     install the guard on the modem and the router's re-apply hook; backs up first
#   rollback  remove all of it and turn engpc back on at the modem's next boot
#
#   /usr/bin/ssh root@<router> sh -s < scripts/router_modem_harden.sh
#   /usr/bin/ssh root@<router> 'sh -s -- apply' < scripts/router_modem_harden.sh
#
# Why (audit 2026-12-13): the modem is a Unisoc SL8563 (Spreadtrum SC9850
# family) running a vendor "userdebug" Linux 4.4.83. root has no password, and
# sshd allows root with an empty password; adbd also listens on TCP 5555 (a
# root shell); the engineering server engpc listens on TCP 10056/10057 (Unisoc
# published CVE-2025-31713, command injection in engineer mode, for sister
# chips SL8521E/SL8541E). No firewall rules at all. Who could reach them:
# - the router and anything it forwards to the modem's USB-side address
#   (verified: the router got the OpenSSH banner);
# - the mobile network, whenever the modem holds the carrier address itself
#   (it does while the router has no lease, e.g. the 2026-12-12 outage), and
#   over IPv6 (it keeps a global address); not verified from outside.
#
# What the guard does:
# - modem: /mnt/userdata/hardening/harden.sh drops every NEW TCP connection
#   arriving on any interface except loopback (IPv4 and IPv6); they are
#   dropped, so a client waits until it times out. It also stops sshd.
#   One exception: DNS (TCP 53) from the router's side, where the modem runs
#   a DNS server on its USB-side address.
#   Replies, ICMP, UDP (the router's DHCP lease) and all forwarded traffic
#   (the router's LTE data) are untouched. adb rides USB, and `adb forward`
#   lands on the modem's loopback, so both keep working.
# - the router's helper repeats harden.sh until the modem has been up for 90 s:
#   adb answers before the modem has started sshd and engpc, so a single run
#   stops neither (found 2026-12-22, after it had logged success for 9 days).
# - modem: harden.sh also stops engpc on every run. It serves only
#   ttyUSB1/ttyUSB2 (diagnostics, log stream), which nobody uses.
#   TRAP: don't turn engpc off with its boot switch (/mnt/data/engpc.ini).
#   /etc/init.d/usbenumfirst reads the same file: without "engpcenable" it
#   falls back to /etc/engpc/engpc.ini, which says "engpcdisable", and then
#   builds the USB layout WITHOUT the diag and log ports. ttyUSB3/ttyUSB4
#   would renumber, breaking the LTE dial and smsd at the next modem start.
# - router: the modem's / is read-only, so the guard lives in RAM there and is
#   lost when the modem restarts (a router reboot doesn't restart it; a power
#   cut does). /etc/hotplug.d/usb/40-modem-harden runs /usr/sbin/modem-harden
#   whenever the modem (USB 1782:4055) appears, including at boot, and that
#   re-runs harden.sh over adb. No polling.
#
# Not done, and why: root keeps its empty password (/etc/shadow is on the
# read-only system partition); with sshd stopped and new TCP dropped, no
# remote login path is left. The serial console (ttyS1) needs the case open.

set -u
HDIR=/mnt/userdata/hardening
HARDEN=$HDIR/harden.sh
ENGINI=/mnt/data/engpc.ini
HELPER=/usr/sbin/modem-harden
HOOK=/etc/hotplug.d/usb/40-modem-harden
problems=0
say()  { echo "  $*"; }
warn() { echo "! $*"; problems=$((problems + 1)); }
die()  { echo "ERROR: $*" >&2; exit 1; }
m()    { adb shell "$1" 2>/dev/null | tr -d '\r'; }

adb devices 2>/dev/null | grep -q 'device$' || die "the modem isn't on adb (adb devices)"

status() {
	echo "modem: $(m 'grep Hardware /proc/cpuinfo' | sed 's/.*: //'), $(m 'sed -n "s/^VERSION_ID=//p" /etc/os-release' | tr -d '"')"
	echo "modem: TCP services listening:"
	m "netstat -tln" | awk 'NR > 2 {print "    " $4}'
	for T in iptables ip6tables; do
		if m "$T -S INPUT" | grep -q -- '-j MODEM_GUARD' && m "$T -S MODEM_GUARD" | grep -q -- '--tcp-flags FIN,SYN,RST,ACK SYN -j DROP'; then
			say "$T guard: in place (new TCP dropped except on loopback; $(m "$T -L MODEM_GUARD -n -v" | awk '/DROP/ {print $1}') packets dropped)"
		else warn "$T guard: MISSING, so every TCP service above is open to whatever reaches the modem"; fi
	done
	[ -n "$(m 'pidof sshd')" ] && warn "sshd is running (root, empty password)" || say "sshd: stopped"
	if m "cat $ENGINI" | grep -q engpcenable; then say "engpc boot switch: left on, so the USB layout (ttyUSB numbering) stays as the router expects"
	else warn "$ENGINI lacks engpcenable: at the next modem start the USB layout drops the diag/log ports and ttyUSB3/ttyUSB4 renumber (LTE dial, smsd)"; fi
	[ -n "$(m 'pidof engpc')" ] && warn "engpc is running" || say "engpc: not running"
	[ "$(m "[ -f $HARDEN ] && echo yes")" = yes ] && say "modem: $HARDEN present" || warn "modem: $HARDEN missing"
	[ -x "$HELPER" ] && [ -f "$HOOK" ] && say "router: re-apply hook installed ($HOOK)" || warn "router: re-apply hook missing, so a modem restart reopens everything"
	for f in "$HELPER" "$HOOK"; do grep -qx "$f" /etc/sysupgrade.conf 2>/dev/null || warn "$f isn't in /etc/sysupgrade.conf"; done
	echo "modem: $(m 'grep MemAvailable /proc/meminfo' | awk '{print $2}') kB RAM available"
	[ "$problems" -eq 0 ] && say "OK: the modem's doors are shut" || say "$problems problem(s)"
	return "$problems"
}

write_files() {
	t=/tmp/modem-harden.$$
	mkdir -p $t
	cat > $t/harden.sh <<'EOF'
#!/bin/sh
# Installed by scripts/router_modem_harden.sh. The router runs this
# over adb each time the modem starts (/ is read-only, so nothing here sticks).
# Drop new TCP connections on every interface but loopback, IPv4 and IPv6,
# except DNS from the router side (the modem answers DNS on its USB address).
# -w: wait for the firewall lock. Without it a command fails when the modem's own
# boot is changing the rules at the same moment.
for T in "iptables -w" "ip6tables -w"; do
	# In place and first in line: leave it. This runs every 5 s while the modem
	# boots, and rebuilding it would open a gap each time.
	$T -S INPUT 2>/dev/null | sed -n 2p | grep -q -- '-j MODEM_GUARD' &&
		$T -S MODEM_GUARD 2>/dev/null | grep -q -- 'SYN -j DROP' && continue
	$T -N MODEM_GUARD 2>/dev/null
	$T -F MODEM_GUARD
	$T -A MODEM_GUARD -i lo -j RETURN
	$T -A MODEM_GUARD -i usb+ -p tcp --dport 53 -j RETURN
	$T -A MODEM_GUARD -p tcp --syn -j DROP
	$T -D INPUT -j MODEM_GUARD 2>/dev/null
	$T -I INPUT 1 -j MODEM_GUARD
done
s=
for P in sshd engpc; do
	pidof $P >/dev/null && { killall $P; s=1; echo "stopped: $P"; }
done
[ -z "$s" ] || sleep 1
for P in sshd engpc; do pidof $P >/dev/null && echo "running: $P"; done
iptables -w -C INPUT -j MODEM_GUARD 2>/dev/null && ip6tables -w -C INPUT -j MODEM_GUARD 2>/dev/null && echo "harden: ok"
EOF
	cat > $t/helper <<'EOF'
#!/bin/sh
# Installed by scripts/router_modem_harden.sh, run by
# /etc/hotplug.d/usb/40-modem-harden when the modem appears on USB.
# Re-applies the modem's guard (lost whenever the modem restarts).
#
# The guard goes in at the first adb answer, about 11 s after the modem starts.
# But the modem starts sshd at 16 s and engpc at 19 s (measured 2026-12-22), so
# one run stops neither. This repeats until the modem has been up for 90 s and
# a pass finds nothing left to stop; only then does it log success. If the modem
# restarts meanwhile, its uptime starts over and so does the wait.
L=${MH_LOCK:-/var/run/modem-harden.lock}	# root-only directory
if ! mkdir "$L" 2>/dev/null; then
	# a run takes 5 min at most per modem start; an older lock means its owner
	# died or hangs
	[ $(( $(date +%s) - $(date -r "$L" +%s) )) -gt 600 ] || exit 0
	rm -rf "$L"; mkdir "$L" 2>/dev/null || exit 0
fi
trap 'rmdir "$L"' EXIT
# The modem restarted under us: what we know is about the previous boot. Give the
# new one its own 5 min. (Its hotplug event found our lock and left it to us.)
again() { n=0 guard='' left='' seen='' was=0; touch "$L"; }
n=0 guard='' left='' r='' seen='' was=0
while [ $n -lt 60 ]; do
	n=$((n + 1))
	if adb devices 2>/dev/null | grep -q 'device$'; then
		up=$(adb shell cat /proc/uptime 2>/dev/null | sed -n '1s/[^0-9].*//p')
		[ -z "$up" ] || { [ "$up" -ge "$was" ] || again; was=$up; }
		seen=1
		r=$(adb shell sh /mnt/userdata/hardening/harden.sh 2>&1 | tr -d '\r')
		case "$r" in *"harden: ok"*)
			[ -n "$guard" ] || logger -t modem-harden "guard in place: new TCP dropped except loopback; watching for sshd and engpc"
			guard=1
			left=$(echo "$r" | sed -n 's/^running: //p' | tr '\n' ' ')
			case "$r" in *stopped:*|*running:*) ;; *)
				[ "${up:-0}" -ge 90 ] && {
					logger -t modem-harden "modem hardened: new TCP dropped except loopback, sshd and engpc stopped (checked ${up} s after the modem started)"
					exit 0; } ;;
			esac ;;
		*) guard='' ;;
		esac
	elif [ "$was" -gt 0 ]; then again	# it has just left
	fi
	sleep 5
done
if [ -z "$seen" ]; then logger -t modem-harden "modem not on adb after 5 min: NOT hardened"
elif [ -z "$guard" ]; then logger -t modem-harden "modem hardening FAILED: $r"
else logger -t modem-harden "guard in place, but STILL RUNNING on the modem: ${left:-unknown (no clean check in 5 min)}"; fi
exit 1
EOF
	cat > $t/hook <<'EOF'
# Installed by scripts/router_modem_harden.sh: re-harden the LTE
# modem whenever it (re)appears on USB, boot included.
[ "$ACTION" = add ] && [ "$DEVTYPE" = usb_device ] || exit 0
case "$PRODUCT" in 1782/4055/*) ( /usr/sbin/modem-harden </dev/null >/dev/null 2>&1 & ) ;; esac
EOF
	echo $t
}

apply() {
	t=$(write_files)
	b=/root/modem-harden.bak-$(date +%Y%m%d-%H%M%S); mkdir -p "$b"
	m "cat $ENGINI" > "$b/engpc.ini"
	for f in "$HELPER" "$HOOK" /etc/sysupgrade.conf; do [ -e "$f" ] && cp -p "$f" "$b/"; done
	say "backups: $b (engpc.ini from the modem, router files)"
	m "mkdir -p $HDIR" >/dev/null
	adb push $t/harden.sh $HARDEN >/dev/null 2>&1 || die "couldn't push $HARDEN"
	m "chmod 755 $HARDEN" >/dev/null
	r=$(m "sh $HARDEN")
	case "$r" in *"harden: ok"*) say "modem: guard in place, sshd and engpc stopped" ;; *) die "harden.sh failed: $r" ;; esac
	cp $t/helper "$HELPER" && chmod 755 "$HELPER"
	mkdir -p /etc/hotplug.d/usb && cp $t/hook "$HOOK" && chmod 644 "$HOOK"
	for f in "$HELPER" "$HOOK"; do grep -qx "$f" /etc/sysupgrade.conf || echo "$f" >> /etc/sysupgrade.conf; done
	say "router: $HELPER and $HOOK installed, and kept by sysupgrade"
	rm -rf "$t"
	echo; status
}

rollback() {
	for T in iptables ip6tables; do m "$T -D INPUT -j MODEM_GUARD; $T -F MODEM_GUARD; $T -X MODEM_GUARD" >/dev/null; done
	m "rm -rf $HDIR" >/dev/null
	m "/etc/init.d/sshd start" >/dev/null
	rm -f "$HELPER" "$HOOK"
	sed -i "\#^$HELPER\$#d; \#^$HOOK\$#d" /etc/sysupgrade.conf
	say "rolled back: guard removed, sshd started; engpc returns at the modem's next boot (start it now: adb shell /usr/bin/engpc &)"
}

case "${1:-status}" in
status) status ;;
apply) apply ;;
rollback) rollback ;;
*) die "usage: status | apply | rollback" ;;
esac
