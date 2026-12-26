#!/bin/sh
# Runs ON THE ROUTER (OpenWrt 25.x, BusyBox ash).
#
# LTE as the fibre's backup: when the fibre (PPPoE) goes down, the house's
# traffic moves to LTE; when the fibre comes back, it moves back (doc 18).
#
#   status        routes, costs, the hook, and which link carries traffic now
#                 (read-only; the default)
#   apply         give LTE a standby default route, install the failback
#                 hook, the noise-proof modem identify script, the standby
#                 watchdog and its quick re-dial hook; backs up first
#   test [SECS]   simulate a fibre cut for SECS seconds (default 60), watch
#                 the switch both ways, and report. The cut removes itself
#                 after SECS even if this session dies.
#
#   /usr/bin/ssh root@<router> sh -s < scripts/router_lte_failover.sh
#   /usr/bin/ssh root@<router> 'sh -s -- apply' < scripts/router_lte_failover.sh
#   /usr/bin/ssh root@<router> 'sh -s -- test 60' < scripts/router_lte_failover.sh
#
# How it works: two default routes with different costs (metrics).
# - The fibre's route costs 10 and LTE's costs 20, so while both exist,
#   everything takes the fibre and LTE carries nothing.
# - pppd sends the ISP an LCP echo every second and gives up after 5 missed
#   replies (OpenWrt's default keepalive "5 1"). Then netifd removes the
#   fibre's route, and LTE's is the only one left: failover in ~5 s.
# - netifd keeps re-dialling PPPoE. When the fibre answers again, its cheaper
#   route returns and wins: failback.
# - Connections opened over LTE would keep LTE's address after failback and
#   stall. The hook (/etc/hotplug.d/iface/25-lte-failback) clears connection
#   tracking when the fibre comes up, so every device reconnects over the
#   fibre at once. When the fibre goes, the kernel already drops the
#   connections that used it.
#
# Keeping LTE standing by (found 2026-12-07, after a reboot left LTE dead
# for 9 hours):
# - netifd's dial first asks the modem its maker (AT+CGMI, via
#   /etc/gcom/getcardinfo.gcom) and takes the FIRST line back as the answer.
#   A leftover unsolicited line on the dial port (+CRING from a call, +CREG)
#   becomes the "maker", the dial fails "Unsupported modem" and netifd marks
#   LTE unavailable. The replacement script skips such lines.
# - netifd never retries after that. /usr/sbin/lte-standby (cron, every
#   5 min) re-dials if LTE is down for any reason. To keep LTE down on
#   purpose, set network.wwan.auto=0 (a plain ifdown is undone in 5 min).
# - "Up" isn't enough (found 2026-12-08): the carrier can drop the data
#   session while netifd and the modem still say up, and nothing passes.
#   So the watchdog also pings out of the LTE port itself (1.1.1.1, then
#   8.8.8.8; about 5 MB a month), unless LTE received 50+ packets since the
#   last run (then it's busy and alive, and a ping could time out). Two
#   misses in a row (10 min) re-dial; while it stays dead, once an hour
#   after that. status runs the same ping.
#
# - Quick re-dial (2026-12-22): a text sent from the SIM makes Carrier A push a
#   balance pop-up; the modem drops to 2G for it and the data session ends about
#   10-15 s after the text (seen after 2 of 6 texts). netifd takes wwan_4 down but
#   keeps wwan "up", so the watchdog needed 5-10 min. The hook
#   /etc/hotplug.d/iface/26-lte-redial now runs "lte-standby drop" at that
#   moment: one re-dial 20 s later. If it fails, the 5-min checks take over.
#
# What it doesn't catch: the fibre and PPPoE staying up while the ISP
# beyond them is broken. That needs ping-based health checks (mwan3, which
# is installed but off; doc 18).

FIBRE=isp_internet_wan LTE=wwan LTE_METRIC=20
# LTE speed cap (SQM cake on the LTE port), kbit/s. Carrier A LTE since
# 2026-12-20, measured 0.9-7.9 Mbit/s down / 1.3-3.4 up (doc 23 §7). The rate
# swings too much for a cap near it, so this one sits well above and leaves the
# radio as the only limit. It was 80/48 while the SIM was on 2G (doc 18).
# Written only when the section is created; edit in LuCI (Network -> SQM QoS)
# afterwards.
LTE_DOWN=20000 LTE_UP=10000
HOOK=/etc/hotplug.d/iface/25-lte-failback
REDIAL=/etc/hotplug.d/iface/26-lte-redial
TEST_TABLE=lte_failover_test
GCOM=/etc/gcom/getcardinfo.gcom
WATCH=/usr/sbin/lte-standby
CRON='*/5 * * * * /usr/sbin/lte-standby'
problems=0

say() { printf '%s\n' "$*"; }
warn() { say "WARN: $*"; problems=$((problems + 1)); }
die() { say "ERROR: $*" >&2; exit 1; }
up() { ifstatus "$1" 2>/dev/null | grep -q '"up": true'; }
now_dev() { ip -4 route get 1.1.1.1 2>/dev/null | sed -n 's/.* dev \([^ ]*\).*/\1/p' | head -n 1; }
defaults() {	# "device metric" for each IPv4 default route
	ip -4 route show default | awk '{d = m = "-"; for (i = 1; i < NF; i++) { if ($i == "dev") d = $(i + 1); if ($i == "metric") m = $(i + 1) } print d, m }'
}
fibre_dev() { ifstatus "$FIBRE" 2>/dev/null | sed -n 's/.*"l3_device": "\([^"]*\)".*/\1/p'; }
lte_dev() { ifstatus "${LTE}_4" 2>/dev/null | sed -n 's/.*"l3_device": "\([^"]*\)".*/\1/p'; }
lte_data() {	# does LTE carry traffic? ping out of its own port, not the default route
	d=$(lte_dev); [ -n "$d" ] || return 1
	for t in 1.1.1.1 8.8.8.8; do ping -q -c 3 -W 10 -I "$d" $t >/dev/null 2>&1 && return 0; done
	return 1
}
lte_has_default() { d=$(lte_dev); [ -n "$d" ] && defaults | grep -q "^$d "; }

status() {
	fm=$(uci -q get network.$FIBRE.metric); lm=$(uci -q get network.$LTE.metric)
	dr=$(uci -q get network.$LTE.defaultroute)
	say "fibre ($FIBRE): $(up $FIBRE && echo up || echo DOWN), cost ${fm:-0}"
	say "LTE ($LTE, address on ${LTE}_4): $(up ${LTE}_4 && echo up || echo DOWN), cost ${lm:-0}, defaultroute ${dr:-1 (default)}"
	[ -n "$(find "${MOBILE_CALL_FLAG:-/tmp/mobile-call}" -type f -user "$(id -u)" -mmin -120 2>/dev/null)" ] && say "LTE watchdog paused: mobile call in progress"
	say "default routes (device cost):"
	defaults | sed 's/^/  /'
	d=$(now_dev)
	case "$d" in
	"$(fibre_dev)") say "traffic now goes over: the fibre ($d)" ;;
	"$(lte_dev)") say "traffic now goes over: LTE ($d)" ;;
	*) say "traffic now goes over: ${d:-nothing}" ;;
	esac
	[ "$dr" = 0 ] && warn "LTE has defaultroute 0: it can never take over (apply fixes this)"
	[ -n "$fm" ] && [ -n "$lm" ] && [ "$lm" -le "$fm" ] && warn "LTE's cost ($lm) isn't above the fibre's ($fm): LTE could carry traffic while the fibre is up"
	if up ${LTE}_4 && [ "$dr" != 0 ] && ! lte_has_default; then
		warn "LTE is up but has no default route: no failover until it re-dials (doc 18, 'route vanish')"
	fi
	if up ${LTE}_4; then
		if lte_data; then say "LTE passes data: ping out of $(lte_dev) answered"
		else warn "LTE is up but passes NO data (ping out of $(lte_dev) failed): if the fibre fails now, the house goes offline. The watchdog re-dials after two misses; or: ifup $LTE"; fi
	fi
	if ! up ${LTE}_4 && up $LTE; then
		warn "LTE is 'up' but has no IPv4 side (${LTE}_4 missing; a call on the SIM or the network ended the data session): if the fibre fails now, the house goes offline. The watchdog re-dials after two misses; or: ifup $LTE"
	else
		up ${LTE}_4 || warn "LTE is DOWN: if the fibre fails now, the house goes offline ($(ifstatus $LTE | grep -q '"available": false' && echo 'marked unavailable after a failed dial' || echo 'not marked unavailable'))"
	fi
	lte_sqm_status
	[ -x "$HOOK" ] && say "failback hook: installed" || warn "failback hook $HOOK missing"
	grep -q 'goto plus' "$GCOM" 2>/dev/null && say "modem identify script: noise-proof version" || warn "$GCOM is the stock version: a leftover +CRING/+CREG line can fail the dial (apply fixes this)"
	if [ -x "$WATCH" ] && grep -qF "$CRON" /etc/crontabs/root 2>/dev/null; then
		if ! grep -q 'ping' "$WATCH"; then warn "standby watchdog is the old version: it re-dials only when LTE is down, not when LTE is up but dead (apply fixes this)"
		elif ! grep -q 'no IPv4 side' "$WATCH"; then warn "standby watchdog misses a vanished ${LTE}_4 (LTE 'up' with no IPv4 side, as after a call on the SIM; apply fixes this)"
		else say "standby watchdog: installed (every 5 min, with a data check)"; fi
	else warn "standby watchdog missing: a failed LTE dial is never retried (apply fixes this)"; fi
	if [ -x "$REDIAL" ] && grep -q '"$1" = drop' "$WATCH" 2>/dev/null; then say "quick re-dial hook: installed (20 s after the data session drops)"
	else warn "quick re-dial hook missing or the watchdog is too old for it: a sent text can leave LTE dead for 5-10 min (apply fixes this)"; fi
	for f in "$HOOK" "$REDIAL" "$GCOM" "$WATCH" /etc/crontabs/root; do
		grep -qx "$f" /etc/sysupgrade.conf 2>/dev/null || warn "$f isn't in /etc/sysupgrade.conf, so a backup won't keep it"
	done
	/etc/init.d/mwan3 enabled 2>/dev/null && warn "mwan3 is enabled: its policies would override this route-cost failover"
	[ "$problems" -eq 0 ] && say "OK: LTE stands by for the fibre" || say "$problems problem(s)"
	return "$problems"
}

lte_sqm_status() {
	[ "$(uci -q get sqm.lte.enabled)" = 1 ] || { warn "LTE speed cap missing or off (sqm.lte): nothing orders the router's queue while on LTE (apply creates it)"; return; }
	d=$(lte_dev)
	if [ -z "$d" ]; then say "LTE speed cap: configured (sqm.lte), LTE not up"
	elif tc qdisc show dev "$d" 2>/dev/null | grep -q cake && tc qdisc show dev "ifb4$d" 2>/dev/null | grep -q cake; then
		say "LTE speed cap: cake on $d, $(uci -q get sqm.lte.download) down / $(uci -q get sqm.lte.upload) up kbit/s"
	else warn "LTE speed cap configured but no cake qdisc on $d / ifb4$d (try: /usr/lib/sqm/run.sh start $d)"; fi
}

write_lte_sqm() {	# create once; afterwards the section is the owner's
	command -v tc >/dev/null && [ -x /usr/lib/sqm/run.sh ] || { warn "sqm-scripts not installed: no LTE speed cap"; return; }
	if uci -q get sqm.lte >/dev/null; then say "LTE speed cap: sqm.lte exists, left as is"; return; fi
	d=$(lte_dev); [ -n "$d" ] || d=usb0	# usb0: the modem's NCM port, also when LTE is down
	uci set sqm.lte=queue
	uci set sqm.lte.interface="$d"
	uci set sqm.lte.download=$LTE_DOWN	# WAN port: download = ingress (via ifb)
	uci set sqm.lte.upload=$LTE_UP
	uci set sqm.lte.qdisc=cake
	uci set sqm.lte.script=piece_of_cake.qos
	uci set sqm.lte.linklayer=none
	uci set sqm.lte.qdisc_advanced=1
	uci set sqm.lte.eqdisc_opts='nat dual-srchost'
	uci set sqm.lte.iqdisc_opts='nat dual-dsthost ingress'
	uci set sqm.lte.verbosity=5
	uci set sqm.lte.enabled=1
	uci commit sqm
	/etc/init.d/sqm enable
	[ -e /sys/class/net/$d ] && /usr/lib/sqm/run.sh start "$d" >/dev/null 2>&1
	say "LTE speed cap: sqm.lte created on $d, $LTE_DOWN down / $LTE_UP up kbit/s"
}

write_hook() {
	cat > "$HOOK.new" <<'EOF'
#!/bin/sh
# Installed by scripts/router_lte_failover.sh (doc 18): LTE backs up the fibre.
# The switch itself is two default routes with different costs. This hook
# only clears connection tracking when the fibre comes back, so connections
# opened over LTE (which would keep LTE's address and stall) are re-made
# over the fibre at once. It also logs both directions.
[ "$INTERFACE" = isp_internet_wan ] || exit 0
case "$ACTION" in
ifup)
	logger -t lte-failover "fibre up: traffic back on the fibre; clearing connection tracking"
	[ -e /proc/net/nf_conntrack ] && echo f > /proc/net/nf_conntrack
	;;
ifdown)
	logger -t lte-failover "fibre down: traffic moves to LTE if it's up"
	;;
esac
exit 0
EOF
	chmod 755 "$HOOK.new" && mv "$HOOK.new" "$HOOK"
}

write_redial_hook() {
	cat > "$REDIAL.new" <<'EOF'
#!/bin/sh
# Installed by scripts/router_lte_failover.sh (doc 18): the modem dropped LTE's
# data session (a sent text does this), so netifd took wwan_4 down while wwan
# still says "up". Hand over to the watchdog's quick path, in the background:
# hotplug runs its scripts one after another and must not wait for this.
[ "$INTERFACE" = wwan_4 ] && [ "$ACTION" = ifdown ] || exit 0
( "${LS_BIN:-/usr/sbin/lte-standby}" drop </dev/null >/dev/null 2>&1 & )
exit 0
EOF
	chmod 755 "$REDIAL.new" && mv "$REDIAL.new" "$REDIAL"
}

write_gcom() {
	cat > "$GCOM.new" <<'EOF'
opengt
 set com 115200n81
 set comecho off
 set senddelay 0.02
 waitquiet 1 0.2
 flash 0.1
 let n=0
 send "AT+CGMI^m"
:next
 let n=n+1
 if n > 12 goto fail
 get 1 "^j" $s
 if len($s) < 3 goto next
 if $left($s,2) = "OK" goto next
 if $left($s,2) = "AT" goto next
 if $left($s,1) = "+" goto plus
 if len($s) < 5 goto found
 if $left($s,4) = "RING" goto next
 if len($s) < 6 goto found
 if $left($s,5) = "ERROR" goto next
 goto found
:plus
 if len($s) < 6 goto next
 if $left($s,5) = "+CGMI" goto found
 goto next
:found
 print $s
 exit 0
:fail
 exit 1
EOF
	chmod 644 "$GCOM.new" && mv "$GCOM.new" "$GCOM"
}

write_watch() {
	cat > "$WATCH.new" <<'EOF'
#!/bin/sh
# Installed by scripts/router_lte_failover.sh (doc 18), run by cron every
# 5 min. netifd never retries an LTE dial that fails at setup, so one bad
# dial (e.g. at boot) would leave the fibre without a backup until someone
# notices. This re-dials when LTE is down, and when LTE is "up" but passes
# no data (the carrier can drop the session silently; 2026-12-08). A re-dial
# can't cure a stuck modem, so every kind of failure feeds ONE counter, and
# after modemrecovery.main.lte_dead_checks checks (default 12 = 1 h) this
# hands over to modem-restart instead of dialling again. To keep LTE down on
# purpose: uci set network.wwan.auto=0 (or disabled=1) && uci commit network.
#
# "lte-standby drop" is the quick path, run by /etc/hotplug.d/iface/26-lte-redial
# the moment netifd takes wwan_4 down: one re-dial 20 s later instead of at the
# 2nd check (5-10 min). Same guards; it never touches the miss counter.
I=wwan
# Run state lives in /var/run (root-only), not /tmp: a planted symlink in a
# world-writable dir could make this root script clobber a file. LS_LOCK must
# equal modem-restart's MR_LOCK and LS_MISSES its MR_LTE_MISSES (usb-add
# deletes it when the modem returns) and house-notify's HN_MISSES; the
# contracts test (scripts/tests/contracts.test.sh) checks all three.
# $S.dead is the "still dead" streak flag house-notify reads: touched from the
# 2nd miss on, removed only by a success. The counter itself is zeroed at each
# escalation and deleted by usb-add, so it can't tell "recovered" from "restarted".
S=${LS_MISSES:-/var/run/lte-standby.misses}
LS_MR=${LS_MR:-/usr/sbin/modem-restart}
LS_LOCK=${LS_LOCK:-/var/run/modem-restart.lock}
# seconds since the last quick re-dial; 9999 if never (or dated in the future)
redial_age() {
	[ -e $S.redial ] || { echo 9999; return; }
	a=$(( $(date +%s) - $(date -r $S.redial +%s) ))
	[ $a -ge 0 ] && echo $a || echo 9999
}
# A call on the mobile line (trunk/, doc 22). A flag older than 2 h is stale. It
# must be a plain file of our own (root's): anyone can write to /tmp, and a
# planted flag would switch this watchdog off.
in_call() { [ -n "$(find "${MOBILE_CALL_FLAG:-/tmp/mobile-call}" -type f -user "$(id -u)" -mmin -120 2>/dev/null)" ]; }
if [ "$1" = drop ]; then
	# 20 s for the modem to finish what dropped the session; after a recent
	# re-dial, long enough to keep them a minute apart (texts come in bursts)
	w=20 a=$(redial_age)
	[ $((60 - a)) -le $w ] || w=$((60 - a))
	sleep $w
	while in_call; do sleep 10; done
fi
[ "$(uci -q get network.$I.disabled)" = 1 ] && exit 0
[ "$(uci -q get network.$I.auto)" = 0 ] && exit 0
in_call && exit 0	# a re-dial would cut the call
[ -e "$(uci -q get network.$I.device)" ] || exit 0	# modem not attached
# A modem restart in progress (its lock under 10 min old) owns the modem: stay
# out of its way, a re-dial or a count now would only confuse it.
# Fresh means -600 < age < 600 (a lock dated in the future is not fresh).
if [ -e "$LS_LOCK" ]; then
	a=$(( $(date +%s) - $(date -r "$LS_LOCK" +%s) ))
	[ $a -lt 600 ] && [ $a -gt -600 ] && exit 0
fi
st=$(ifstatus $I) || exit 0
redial() {
	logger -t lte-failover "$1; re-dialling"
	case "$st" in *'"available": false'*)
		. /lib/netifd/netifd-proto.sh; proto_set_available $I 1 ;;
	esac
	ifup $I		# ifup = down + up
}
if [ "$1" = drop ]; then
	# Only the case netifd can't see: wwan "up", its IPv4 side gone. Anything
	# else is a dial in progress, an ifdown on purpose, or already cured.
	case "$st" in *'"pending": true'*) exit 0 ;; *'"up": true'*) ;; *) exit 0 ;; esac
	case "$(ifstatus ${I}_4 2>/dev/null)" in *'"up": true'*) exit 0 ;; esac
	[ "$(redial_age)" -ge 20 ] || exit 0	# another run was faster
	: > $S.redial
	redial "the modem dropped LTE's data session (a sent text does this)"
	exit 0
fi
# Count one failed check. Returns 0 (after handing over to modem-restart and
# zeroing the counter) once the limit is reached and modem-restart is
# installed; 1 otherwise, and the caller then does its usual re-dial. Without
# modem-restart installed this behaves exactly as before.
miss() {
	n=$(( $(cat $S 2>/dev/null || echo 0) + 1 )); echo $n > $S
	[ $n -lt 2 ] || : > $S.dead
	# same rule as modem-restart's cfg_num: a plain decimal integer >= 2, else 12
	lim=$(uci -q get modemrecovery.main.lte_dead_checks || echo 12)
	case "$lim" in
	''|*[!0-9]*|0?*) lim=12 ;;
	*) { [ ${#lim} -le 9 ] && [ "$lim" -ge 2 ]; } || lim=12 ;;
	esac
	if [ $n -ge $lim ] && [ -x "$LS_MR" ]; then
		: > $S.dead
		logger -t lte-failover "LTE dead for $((n * 5)) min; handing over to modem-restart"
		# R30: modemrecovery/install.sh greps for this hand-over call (the line below)
		# to know the escalation is installed; keep the call's wording when editing it
		( "$LS_MR" auto lte-standby "LTE dead for $((n * 5)) min; re-dials didn't help" </dev/null >/dev/null 2>&1 & )
		echo 0 > $S
		return 0
	fi
	return 1
}
case "$st" in
# Pending used to be ignored forever (a stuck modem looked like "busy").
# It counts as a miss but gets no re-dial: netifd is still working on it.
*'"pending": true'*) miss; exit 0 ;;
*'"up": true'*) ;;
*) miss || redial "LTE standby is down"; exit 0 ;;
esac
# Up on paper: prove it. Ping out of the LTE port itself (not the default
# route, which is the fibre while the fibre is up).
d=$(ifstatus ${I}_4 2>/dev/null | sed -n 's/.*"l3_device": "\([^"]*\)".*/\1/p')
why="passed no data"
if [ -n "$d" ]; then
	# Busy LTE is alive LTE: if it received 50+ packets since the last run,
	# skip the ping. While LTE carries the house, replies can take 10+ s and
	# a ping would miss (seen 2026-12-08), and a re-dial then would cut the
	# house. A dead session received about 7 packets per 5 min.
	rx=$(cat /sys/class/net/$d/statistics/rx_packets 2>/dev/null || echo 0)
	prev=$(cat $S.rx 2>/dev/null || echo "$rx"); echo "$rx" > $S.rx
	[ "$rx" -ge "$prev" ] && [ $((rx - prev)) -ge 50 ] && { rm -f $S $S.dead; exit 0; }
	for t in 1.1.1.1 8.8.8.8; do
		ping -q -c 3 -W 10 -I "$d" $t >/dev/null 2>&1 && { rm -f $S $S.dead; exit 0; }
	done
else
	# wwan "up" but its IPv4 side (wwan_4) gone. Seen 2026-12-12: a call on
	# the SIM ended the 2G data session, netifd removed wwan_4, and LTE stayed
	# dead for 18 h because this script used to exit here without a word.
	why="has no IPv4 side (${I}_4 missing)"
fi
miss && exit 0
# re-dial at the 2nd miss in a row (10 min: one miss may be a slow moment),
# then once an hour while it stays dead (no credit, no signal)
if [ $n -eq 2 ] || [ $((n % 12)) -eq 0 ]; then
	redial "LTE is up but $why ($n checks in a row)"
else
	logger -t lte-failover "LTE is up but $why (check $n)"
fi
EOF
	chmod 755 "$WATCH.new" && mv "$WATCH.new" "$WATCH"
}

apply() {
	[ -z "$(uci changes network)" ] || die "network has uncommitted changes (uci changes network); won't commit someone else's edits"
	[ -z "$(uci changes sqm 2>/dev/null)" ] || die "sqm has uncommitted changes (uci changes sqm); won't commit someone else's edits"
	uci -q get network.$LTE >/dev/null || die "no network.$LTE"
	fm=$(uci -q get network.$FIBRE.metric)
	[ -n "$fm" ] || die "the fibre ($FIBRE) has no metric; set one (doc 08 §4) before adding a second default route"
	[ "$LTE_METRIC" -gt "$fm" ] || die "LTE's cost $LTE_METRIC must be above the fibre's $fm"
	b=/root/backups/lte-failover-$(date +%Y%m%d-%H%M%S)-$$
	mkdir -p "$b" && cp -p /etc/config/network /etc/sysupgrade.conf "$b/" || die "backup to $b failed"
	for f in "$HOOK" "$REDIAL" "$GCOM" "$WATCH" /etc/crontabs/root; do [ -e "$f" ] && cp -p "$f" "$b/"; done
	say "backup: $b"

	write_hook
	say "hook: $HOOK installed"
	write_gcom
	say "modem identify script: $GCOM replaced (skips leftover +CRING/+CREG lines)"
	write_watch
	write_redial_hook
	say "quick re-dial hook: $REDIAL installed"
	# the miss counter used to live in /tmp; a leftover there would be read by nothing now
	rm -f /tmp/lte-standby.misses /tmp/lte-standby.misses.rx
	grep -qF "$CRON" /etc/crontabs/root 2>/dev/null || { echo "$CRON" >> /etc/crontabs/root; /etc/init.d/cron restart; }
	say "standby watchdog: $WATCH, run by cron every 5 min"
	for f in "$HOOK" "$REDIAL" "$GCOM" "$WATCH" /etc/crontabs/root; do
		grep -qx "$f" /etc/sysupgrade.conf || echo "$f" >> /etc/sysupgrade.conf
	done
	say "all five kept by backups (/etc/sysupgrade.conf)"
	[ -e /etc/config/sqm ] && cp -p /etc/config/sqm "$b/"
	write_lte_sqm

	if [ "$(uci -q get network.$LTE.defaultroute)" != 1 ] || [ "$(uci -q get network.$LTE.metric)" != "$LTE_METRIC" ]; then
		uci set network.$LTE.defaultroute=1
		uci set network.$LTE.metric=$LTE_METRIC
		uci commit network
		say "LTE: defaultroute 1, cost $LTE_METRIC; re-dialling so the route is added"
		ifup $LTE
		i=0
		while [ $i -lt 90 ]; do
			sleep 3; i=$((i + 3))
			lte_has_default && break
			# a dial that read junk marks the interface unavailable (doc 17 §4)
			ifstatus $LTE | grep -q '"available": false' && {
				. /lib/netifd/netifd-proto.sh; proto_set_available $LTE 1; ifup $LTE; }
		done
		lte_has_default && say "LTE: default route added after ${i}s" || warn "LTE has no default route after ${i}s; old config in $b"
	else
		say "LTE: already defaultroute 1, cost $LTE_METRIC"
	fi
	say ""
	status
}

test_cut() {
	secs=${1:-60}
	case "$secs" in *[!0-9]* | "") die "test: SECS must be a number" ;; esac
	[ "$secs" -ge 20 ] && [ "$secs" -le 600 ] || die "test: SECS must be 20..600"
	up $FIBRE || die "the fibre is down already"
	lte_has_default || die "LTE has no default route; run apply first"
	dev=$(uci -q get network.$FIBRE.device)
	[ -n "$dev" ] || die "no device for $FIBRE"
	command -v nft >/dev/null || die "no nft"
	t0=$(date +%s)
	say "$(date +%T) cutting the fibre for ${secs}s: dropping PPPoE frames arriving on $dev"
	# the same thing a fibre cut does to pppd: no replies, discovery included
	nft -f - <<EOF || die "couldn't add the test table"
table netdev $TEST_TABLE {
	chain in {
		type filter hook ingress device "$dev" priority -500; policy accept;
		ether type { 0x8863, 0x8864 } drop
	}
}
EOF
	# restore even if this session dies
	( trap '' HUP; sleep "$secs"; nft delete table netdev $TEST_TABLE 2>/dev/null ) >/dev/null 2>&1 &
	fo="" fb="" checked=""
	while :; do
		sleep 2; t=$(( $(date +%s) - t0 )); d=$(now_dev)
		if [ -z "$fo" ] && [ "$d" = "$(lte_dev)" ]; then
			fo=$t; say "$(date +%T) +${t}s failover: traffic on LTE ($d)"
		fi
		if [ -n "$fo" ] && [ -z "$checked" ]; then
			checked=1
			ping -c 3 -W 3 1.1.1.1 >/dev/null 2>&1 && say "  ping 1.1.1.1 over LTE: ok" || warn "ping 1.1.1.1 over LTE failed"
			nslookup openwrt.org 127.0.0.1 >/dev/null 2>&1 && say "  DNS (router's resolver) over LTE: ok" || warn "DNS lookup over LTE failed"
		fi
		if [ "$t" -ge "$secs" ] && [ -z "$fb" ] && up $FIBRE && [ "$d" = "$(fibre_dev)" ]; then
			fb=$t; say "$(date +%T) +${t}s failback: traffic on the fibre ($d), $((t - secs))s after the cut ended"; break
		fi
		[ "$t" -ge $((secs + 180)) ] && { warn "the fibre isn't back 180 s after the cut ended"; break; }
	done
	nft delete table netdev $TEST_TABLE 2>/dev/null
	[ -n "$fo" ] || warn "traffic never moved to LTE"
	sleep 3
	lte_has_default && say "LTE default route still there after failback: ok" ||
		warn "LTE lost its default route after the fibre came back ('route vanish', doc 18)"
	logread -e lte-failover | tail -n 4
	say ""
	status
}

case "${1:-status}" in
status) status ;;
apply) apply ;;
test) test_cut "$2" ;;
*) die "usage: $0 [status|apply|test [SECS]]" ;;
esac
