#!/bin/sh
# Tests for the lte-standby cron script (the here-document in
# router_lte_failover.sh). Run: busybox sh scripts/tests/lte-standby.test.sh
# BusyBox sh prefers built-in applets over PATH, so ping/ifup/logger/find stubs
# must be shell functions in the shell that sources the script (R14).
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../router_lte_failover.sh
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PASS=0 FAIL=0
check() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); else FAIL=$((FAIL+1)); echo "FAIL $1: got [$2] want [$3]"; fi; }

awk '/cat > "\$WATCH.new" <<.EOF.$/{f=1;next} f&&/^EOF$/{exit} f' "$SRC" > "$T/ls.sh"
[ -s "$T/ls.sh" ] || { echo "could not extract here-document"; exit 1; }

# run NAME: runs the extracted script in a subshell with function stubs.
# Knobs (env): ST (ifstatus wwan), ST4 (ifstatus wwan_4), PINGOK, MR (1 = stub installed)
setup() {
	rm -rf "$T/w"; mkdir -p "$T/w"; : > "$T/w/dev"; : > "$T/w/calls"
	ST='{"up": false, "pending": false}' ST4='{"l3_device": "wwan0"}' PINGOK=0 MR=1
	LOCK=0 FLAG=0
}
run() {	# run [ARGS]: ARGS go to the script, as on its command line
	(
		LS_MISSES=$T/w/misses LS_LOCK=$T/w/lock LS_MR=$T/w/mr MOBILE_CALL_FLAG=$T/w/flag
		[ "$MR" = 1 ] && { printf '#!/bin/sh\necho "mr $*" >> "%s"\n' "$T/w/calls" > "$T/w/mr"; chmod 755 "$T/w/mr"; }
		uci() { case "$*" in
			*network.wwan.device*) echo "$T/w/dev" ;;
			*network.wwan.auto*) [ "$OFF" = auto=0 ] && echo 0 || return 1 ;;
			*network.wwan.disabled*) [ "$OFF" = disabled=1 ] && echo 1 || return 1 ;;
			*lte_dead_checks*) [ -n "$LIM" ] && echo "$LIM" || return 1 ;;
			*) return 1 ;; esac; }
		ifstatus() { case "$1" in wwan_4) echo "$ST4" ;; *) echo "$ST" ;; esac; }
		ifup() { echo "ifup $*" >> "$T/w/calls"; }
		ping() { echo "ping $*" >> "$T/w/calls"; [ "$PINGOK" = 1 ]; }
		logger() { :; }
		[ "$1" = drop ] && sleep() { echo "sleep $*" >> "$T/w/calls"; [ ! -e "$T/w/onsleep" ] || . "$T/w/onsleep"; }
		. "$T/ls.sh"
	)
	[ "$1" = drop ] || sleep 1	# the escalation runs backgrounded
}
calls() { cat "$T/w/calls"; }
misses() { cat "$T/w/misses" 2>/dev/null || echo none; }

setup; run
check down_counts_and_redials "$(misses)|$(calls)" "1|ifup wwan"

setup; ST='{"up": false, "pending": true}'; run
check pending_counts_no_redial "$(misses)|$(calls)" "1|"

setup; echo 11 > "$T/w/misses"; run
check escalates_at_12 "$(misses)|$(calls)" "0|mr auto lte-standby LTE dead for 60 min; re-dials didn't help"

setup; echo 11 > "$T/w/misses"; ST='{"up": false, "pending": true}'; run
check pending_escalates "$(misses)|$(calls)" "0|mr auto lte-standby LTE dead for 60 min; re-dials didn't help"

setup; echo 11 > "$T/w/misses"; ST='{"up": true}'; ST4='{}'; run
check up_dead_escalates "$(misses)|$(calls)" "0|mr auto lte-standby LTE dead for 60 min; re-dials didn't help"

setup; echo 4 > "$T/w/misses"; LIM=5; run
check limit_from_uci "$(misses)|$(calls)" "0|mr auto lte-standby LTE dead for 25 min; re-dials didn't help"
LIM=

setup; echo 11 > "$T/w/misses"; MR=0; run
check no_modem_restart_installed "$(misses)|$(calls)" "12|ifup wwan"

setup; echo 11 > "$T/w/misses"; : > "$T/w/lock"; run
check lock_fresh_exits "$(misses)|$(calls)" "11|"

setup; echo 11 > "$T/w/misses"; : > "$T/w/lock"; touch -d "$(date -d @$(( $(date +%s) - 7200 )) '+%Y-%m-%d %H:%M:%S')" "$T/w/lock"; run
check lock_stale_ignored "$(misses)|$(calls)" "0|mr auto lte-standby LTE dead for 60 min; re-dials didn't help"

setup; echo 11 > "$T/w/misses"; : > "$T/w/flag"; run
check call_flag_pauses "$(misses)|$(calls)" "11|"

setup; echo 5 > "$T/w/misses"; ST='{"up": true}'; PINGOK=1; run
check success_resets "$(test -e "$T/w/misses" && echo present || echo gone)|$(calls)" "gone|ping -q -c 3 -W 10 -I wwan0 1.1.1.1"

# the streak flag house-notify reads (C1): from the 2nd miss on, and at escalation; only success clears it
dead() { test -e "$T/w/misses.dead" && echo dead || echo none; }
setup; run
check dead_not_at_first_miss "$(dead)" "none"
setup; echo 1 > "$T/w/misses"; run
check dead_at_second_miss "$(dead)|$(misses)" "dead|2"
setup; echo 11 > "$T/w/misses"; run
check dead_kept_at_escalation "$(dead)|$(misses)" "dead|0"
setup; echo 11 > "$T/w/misses"; ST='{"up": false, "pending": true}'; run
check dead_at_pending_escalation "$(dead)" "dead"
setup; echo 11 > "$T/w/misses"; MR=0; run
check dead_without_modem_restart "$(dead)|$(misses)" "dead|12"
setup; echo 3 > "$T/w/misses"; : > "$T/w/misses.dead"; ST='{"up": true}'; PINGOK=1; run
check dead_removed_on_ping_success "$(dead)|$(test -e "$T/w/misses" && echo present || echo gone)" "none|gone"
setup; echo 3 > "$T/w/misses"; : > "$T/w/misses.dead"; ST='{"up": true}'; echo 1000 > "$T/w/misses.rx"
(
	LS_MISSES=$T/w/misses LS_LOCK=$T/w/lock LS_MR=$T/w/mr MOBILE_CALL_FLAG=$T/w/flag
	uci() { case "$*" in *network.wwan.device*) echo "$T/w/dev" ;; *) return 1 ;; esac; }
	ifstatus() { case "$1" in wwan_4) echo "$ST4" ;; *) echo "$ST" ;; esac; }
	ifup() { :; }; ping() { return 1; }; logger() { :; }
	cat() { case "$1" in /sys/class/net/wwan0/statistics/rx_packets) echo 1100 ;; *) command cat "$@" ;; esac; }
	. "$T/ls.sh"
)
check dead_removed_on_busy_success "$(dead)|$(test -e "$T/w/misses" && echo present || echo gone)" "none|gone"
setup; : > "$T/w/misses.dead"; echo 3 > "$T/w/misses"; : > "$T/w/lock"; run
check dead_untouched_when_lock_fresh "$(dead)|$(misses)" "dead|3"

# I2: lte_dead_checks must be a decimal integer >= 2, else 12
for v in 0 1 abc -4 08 ""; do
	setup; echo 4 > "$T/w/misses"; LIM=$v; run
	check "lte_dead_checks=[$v] falls back to 12" "$(misses)|$(calls)" "5|ifup wwan"
done
setup; echo 1 > "$T/w/misses"; LIM=2; run
check lte_dead_checks_2_is_valid "$(misses)|$(calls)" "0|mr auto lte-standby LTE dead for 10 min; re-dials didn't help"
LIM=

# M1: a lock dated in the future is not fresh
setup; echo 11 > "$T/w/misses"; : > "$T/w/lock"; touch -d "$(date -d @$(( $(date +%s) + 7200 )) '+%Y-%m-%d %H:%M:%S')" "$T/w/lock"; run
check lock_future_ignored "$(misses)|$(calls)" "0|mr auto lte-standby LTE dead for 60 min; re-dials didn't help"

# --- drop mode: the hook calls "lte-standby drop" when netifd takes wwan_4 down
# (a sent text does this). One re-dial, 20 s later, only if wwan is still "up"
# with wwan_4 gone; the miss counter belongs to the cron runs and isn't touched.
UP='{"up": true, "pending": false}' GONE='{"up": false}'
dsetup() { setup; ST=$UP ST4=$GONE; }
age() { touch -d "$(date -d @$(( $(date +%s) - $2 )) '+%Y-%m-%d %H:%M:%S')" "$1"; }
dsetup; run drop
check drop_redials_once "$(misses)|$(calls | tr '\n' ' ')" "none|sleep 20 ifup wwan "
check drop_leaves_stamp "$(test -e "$T/w/misses.redial" && echo yes)" yes
dsetup; ST4='{"up": true}'; run drop
check drop_link_came_back "$(calls)" "sleep 20"
dsetup; ST='{"up": false, "pending": false}'; run drop
check drop_ignores_manual_ifdown "$(misses)|$(calls)" "none|sleep 20"
dsetup; ST='{"up": false, "pending": true}'; run drop
check drop_ignores_dial_in_progress "$(misses)|$(calls)" "none|sleep 20"
dsetup; echo 1 > "$T/w/misses"; run drop
check drop_keeps_miss_counter "$(misses)|$(calls | grep -c ifup)" "1|1"
dsetup; : > "$T/w/lock"; run drop
check drop_modem_restart_running "$(calls)" "sleep 20"
dsetup; rm "$T/w/dev"; run drop
check drop_modem_gone "$(calls)" "sleep 20"
dsetup; : > "$T/w/misses.redial"; age "$T/w/misses.redial" 10
echo 'age "$T/w/misses.redial" 60' > "$T/w/onsleep"; run drop	# time passes while it sleeps
check drop_soon_after_redial_waits_longer "$(calls | sed 's/sleep \(49\|50\)$/sleep ~50/' | tr '\n' ' ')" "sleep ~50 ifup wwan "
dsetup; : > "$T/w/misses.redial"; age "$T/w/misses.redial" 300; run drop
check drop_old_stamp_normal_wait "$(calls | tr '\n' ' ')" "sleep 20 ifup wwan "
dsetup; : > "$T/w/misses.redial"; age "$T/w/misses.redial" -7200; run drop
check drop_future_stamp_ignored "$(calls | tr '\n' ' ')" "sleep 20 ifup wwan "
# during a call: wait for its end, then re-dial (the 3rd sleep ends the call here)
dsetup; : > "$T/w/flag"
echo '[ "$(grep -c sleep "$T/w/calls")" -lt 3 ] || rm -f "$T/w/flag"' > "$T/w/onsleep"; run drop
check drop_waits_for_call_end "$(calls | tr '\n' ' ')" "sleep 20 sleep 10 sleep 10 ifup wwan "
# another worker re-dialled while this one slept
dsetup; echo ': > "$T/w/misses.redial"' > "$T/w/onsleep"; run drop
check drop_second_worker_stands_down "$(calls)" "sleep 20"
# switched off on purpose
for k in auto=0 disabled=1; do
	dsetup; OFF=$k; run drop; OFF=
	check "drop_respects_$k" "$(calls | grep -c ifup)" 0
done

# the call flag must be ours (root's on the router): /tmp is world-writable
setup; ln -s /etc/passwd "$T/w/flag"; run
check call_flag_symlink_ignored "$(misses)|$(calls)" "1|ifup wwan"

# the hook: only wwan_4 going down starts it, and it never blocks hotplug
awk '/cat > "\$REDIAL.new" <<.EOF.$/{f=1;next} f&&/^EOF$/{exit} f' "$SRC" > "$T/hook.sh"
check hook_extracted "$([ -s "$T/hook.sh" ] && echo yes)" yes
printf '#!/bin/sh\necho "$*" >> "%s"\nsleep 3\n' "$T/hooked" > "$T/fake"; chmod 755 "$T/fake"
hook() { : > "$T/hooked"; ( INTERFACE=$1 ACTION=$2 LS_BIN=$T/fake; . "$T/hook.sh" ); }
t0=$(date +%s); hook wwan_4 ifdown; t1=$(date +%s); sleep 1
check hook_runs_drop "$(cat "$T/hooked")" drop
check hook_does_not_block "$([ $((t1 - t0)) -le 1 ] && echo yes)" yes
for a in "wwan_4 ifup" "wwan ifdown" "slt_internet_wan ifdown" "wwan_4 ifupdate"; do
	hook $a; sleep 1; check "hook_ignores [$a]" "$(cat "$T/hooked")" ""
done

# the stubs really are in force: the real ping/ifup is never reached
setup; ST='{"up": true}'; PINGOK=1; run
check stubs_in_force "$(calls | grep -c '^ping ')" "1"

# usb-add in modem-restart deletes this file, so the two defaults must match
a=$(grep -o 'S=\${LS_MISSES:-[^}]*}' "$SRC" | sed 's/.*:-//; s/}//')
b=$(grep -o 'MR_LTE_MISSES:=[^}]*}' "$HERE/../modemrecovery/modem-restart" | sed 's/.*:=//; s/}//')
check misses_default_equal "$a" "$b"
check misses_default_value "$a" "/var/run/lte-standby.misses"
a=$(grep -o 'LS_LOCK=\${LS_LOCK:-[^}]*}' "$SRC" | sed 's/.*:-//; s/}//')
b=$(grep -o 'MR_LOCK:=[^}]*}' "$HERE/../modemrecovery/modem-restart" | sed 's/.*:=//; s/}//')
check lock_default_equal "$a" "$b"

echo "lte-standby tests: $PASS passed, $FAIL failed"
[ "$FAIL" = 0 ]
