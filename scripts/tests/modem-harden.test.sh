#!/bin/sh
# Tests for the two scripts router_modem_harden.sh installs: harden.sh (runs on
# the modem) and the router's helper. Run: busybox sh scripts/tests/modem-harden.test.sh
# Why the helper repeats itself: adb answers about 11 s after the modem starts,
# but the modem starts sshd at 16 s and engpc at 19 s (measured 2026-12-22). One
# run at 12 s found nothing to stop and still logged "sshd and engpc stopped".
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../router_modem_harden.sh
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PASS=0 FAIL=0
check() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); else FAIL=$((FAIL+1)); echo "FAIL $1: got [$2] want [$3]"; fi; }
doc() { awk -v s="cat > \$t/$1 <<'EOF'" 'index($0, s){f=1;next} f&&/^EOF$/{exit} f' "$SRC"; }
doc harden.sh > "$T/harden.sh"; doc helper > "$T/helper.sh"
[ -s "$T/harden.sh" ] && [ -s "$T/helper.sh" ] || { echo "could not extract the here-documents"; exit 1; }

# --- harden.sh on a pretend modem: $T/m/<name> exists = that service runs
modem() {	# modem [STUBBORN]: STUBBORN = a service that ignores killall
	(
		iptables() { :; }; ip6tables() { :; }; sleep() { :; }
		M=$T/m	# harden.sh uses $T itself
		pidof() { [ -e "$M/$1" ] && echo 1; }
		killall() { [ "$1" = "$STUB" ] || rm -f "$M/$1"; }
		STUB=$1; . "$T/harden.sh"
	) | tr '\n' ';'
}
rm -rf "$T/m"; mkdir "$T/m"
check harden_nothing_running "$(modem)" "harden: ok;"
: > "$T/m/sshd"; : > "$T/m/engpc"
check harden_stops_both "$(modem)" "stopped: sshd;stopped: engpc;harden: ok;"
: > "$T/m/engpc"
check harden_reports_survivor "$(modem engpc)" "stopped: engpc;running: engpc;harden: ok;"

# --- the firewall guard: a pass that finds it right must not touch it. Taking the
# rule out and back in leaves a moment without a guard, once per pass (seen
# 2026-12-22 at a real modem restart).
fw() {	# fw: run harden.sh against a pretend iptables that keeps its rules in files
	: > "$T/fwlog"
	(
		M=$T/m F=$T/fw; pidof() { return 1; }; killall() { :; }; sleep() { :; }
		ipt() {
			t=$1; shift
			[ "$1" = -w ] && shift || echo "$t without -w: $*" >> "$F.log"	# must wait for the lock
			case "$1" in -S) cat "$F/$t.$2" 2>/dev/null; return ;; -C) grep -q MODEM_GUARD "$F/$t.INPUT"; return ;; esac
			echo "$t $*" >> "$F.log"
			case "$1" in
			-N) [ ! -e "$F/$t.$2" ] && echo "-N $2" > "$F/$t.$2" ;;
			-F) echo "-N $2" > "$F/$t.$2" ;;
			-A) c=$2; shift 2; case "$*" in *--syn*) echo "-A $c -p tcp -m tcp --tcp-flags FIN,SYN,RST,ACK SYN -j DROP" ;; *) echo "-A $c $*" ;; esac >> "$F/$t.$c" ;;
			-D) grep -q MODEM_GUARD "$F/$t.INPUT" && sed -i "/MODEM_GUARD/d" "$F/$t.INPUT" ;;
			-I) sed -i "1a -A INPUT -j MODEM_GUARD" "$F/$t.INPUT" ;;
			esac
		}
		iptables() { ipt v4 "$@"; }; ip6tables() { ipt v6 "$@"; }
		. "$T/harden.sh"
	) | tr '\n' ';'
}
newfw() { rm -rf "$T/fw" "$T/fw.log"; mkdir "$T/fw"; for t in v4 v6; do echo "-P INPUT ACCEPT" > "$T/fw/$t.INPUT"; done; }
newfw; check fw_first_run_ok "$(fw)" "harden: ok;"
check fw_always_waits_for_the_lock "$(grep -c 'without -w' "$T/fw.log")" 0
check fw_first_run_builds "$(for t in v4 v6; do sed -n 2p "$T/fw/$t.INPUT"; grep -c 'SYN -j DROP' "$T/fw/$t.MODEM_GUARD"; done | tr '\n' ';')" "-A INPUT -j MODEM_GUARD;1;-A INPUT -j MODEM_GUARD;1;"
rm -f "$T/fw.log"; check fw_second_run_ok "$(fw)" "harden: ok;"
check fw_second_run_touches_nothing "$(cat "$T/fw.log" 2>/dev/null)" ""
echo "-P INPUT ACCEPT" > "$T/fw/v6.INPUT"; rm -f "$T/fw.log"; fw >/dev/null	# something flushed IPv6
check fw_repairs_only_what_is_gone "$(cut -d' ' -f1 "$T/fw.log" | sort -u)|$(grep -c MODEM_GUARD "$T/fw/v6.INPUT")" "v6|1"
printf '%s\n' "-P INPUT ACCEPT" "-A INPUT -p tcp -j ACCEPT" "-A INPUT -j MODEM_GUARD" > "$T/fw/v4.INPUT"; fw >/dev/null
check fw_guard_goes_back_on_top "$(sed -n 2p "$T/fw/v4.INPUT")" "-A INPUT -j MODEM_GUARD"

# --- the helper against a pretend modem whose clock moves with sleep.
# sshd starts at 16 s, engpc at 19 s, unless SSHD/ENGPC say otherwise.
world() { rm -rf "$T/w"; mkdir "$T/w"; UP=$1 SSHD=16 ENGPC=19 STUB= BREAK= RESTART= HEAL= GONE= BREAKAT=; echo "$UP" > "$T/w/up"; echo 0 > "$T/w/t"; : > "$T/w/log"; }
helper() {
	(
		MH_LOCK=$T/w/lock
		logger() { shift 2; echo "$*" >> "$T/w/log"; }
		sleep() {
			echo $(( $(cat "$T/w/t") + $1 )) > "$T/w/t"; u=$(( $(cat "$T/w/up") + $1 ))
			[ -n "$RESTART" ] && [ "$(cat "$T/w/t")" -ge "$RESTART" ] && [ ! -e "$T/w/rs" ] && { : > "$T/w/rs"; u=0; rm -f "$T/w/k."*; [ -z "$HEAL" ] || STUB=; }
			echo "$u" > "$T/w/up"
		}
		svc() { u=$(cat "$T/w/up"); [ "$u" -ge "$2" ] && [ ! -e "$T/w/k.$1" ]; }	# running?
		adb() {
			[ "$(cat "$T/w/up")" -ge 11 ] || return 1	# adbd not up yet
			[ -z "$GONE" ] || [ "$(cat "$T/w/t")" -lt "$GONE" ] || return 1
			[ -z "$BREAKAT" ] || [ "$(cat "$T/w/t")" -lt "$BREAKAT" ] || BREAK=1
			case "$*" in
			devices) printf 'List of devices attached\nX\tdevice\n' ;;
			*harden.sh*)
				[ -z "$BREAK" ] || { echo "sh: can't open"; return 0; }
				for p in sshd engpc; do
					[ $p = sshd ] && at=$SSHD || at=$ENGPC
					svc $p $at || continue
					echo "stopped: $p"
					[ "$STUB" = $p ] && echo "running: $p" || : > "$T/w/k.$p"
				done
				printf 'harden: ok\r\n' ;;
			*uptime*) echo "$(cat "$T/w/up").33 99.10" ;;
			esac
		}
		. "$T/helper.sh"
	)
}
last() { tail -n 1 "$T/w/log"; }
stopped() { ls "$T/w" | grep '^k\.' | tr '\n' ' '; }

world 12; helper
check late_services_are_stopped "$(stopped)" "k.engpc k.sshd "
check late_success_names_both "$(last | grep -c 'modem hardened.*sshd and engpc stopped')" 1
check late_waits_past_boot "$([ "$(cat "$T/w/up")" -ge 90 ] && echo yes)" yes
check late_guard_logged_first "$(head -n 1 "$T/w/log" | grep -c 'guard in place')" 1
check late_lock_removed "$(test -e "$T/w/lock" && echo left || echo gone)" gone

world 5000; helper	# router reboot or a run by hand: the modem has been up for long
check old_modem_stops_both "$(stopped)" "k.engpc k.sshd "
check old_modem_is_quick "$([ "$(cat "$T/w/t")" -le 10 ] && echo yes)" yes

world 12; STUB=engpc; helper
check survivor_is_not_success "$(grep -c 'modem hardened' "$T/w/log")" 0
check survivor_named "$(last | grep -c 'STILL RUNNING.*engpc')" 1

world 12; BREAK=1; helper
check broken_script_is_failure "$(last | grep -c 'FAILED')" 1
check broken_script_gives_up "$([ "$(cat "$T/w/t")" -le 400 ] && echo yes)" yes

world 0; helper
check waits_for_adb "$(last | grep -c 'modem hardened')" 1

world 12; RESTART=40; helper	# the modem restarts again while the helper is at work
check second_restart_covered "$(stopped)|$(last | grep -c 'modem hardened')" "k.engpc k.sshd |1"

# The same near the end of the helper's 5 minutes (a stubborn engpc kept it going):
# the new boot needs its own 5 minutes, and nothing learned from the old one counts.
world 12; STUB=engpc RESTART=285 HEAL=1; helper
check late_restart_starts_over "$(stopped)|$(last | grep -c 'modem hardened')" "k.engpc k.sshd |1"
world 12; GONE=40; helper
check vanished_modem_is_not_guarded "$(last | grep -c 'NOT hardened')" 1
check vanished_modem_gives_up "$([ "$(cat "$T/w/t")" -le 400 ] && echo yes)" yes
world 12; BREAKAT=40; helper
check guard_lost_later_is_failure "$(last | grep -c 'FAILED')" 1

world 12; mkdir "$T/w/lock"; helper
check fresh_lock_stands_down "$(stopped)|$(cat "$T/w/log")" "|"
world 12; mkdir "$T/w/lock"; touch -d "$(date -d @$(( $(date +%s) - 1200 )) '+%Y-%m-%d %H:%M:%S')" "$T/w/lock"; helper
check stale_lock_taken_over "$(stopped)" "k.engpc k.sshd "

echo "modem-harden tests: $PASS passed, $FAIL failed"
[ "$FAIL" = 0 ]
