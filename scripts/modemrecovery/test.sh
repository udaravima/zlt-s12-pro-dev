#!/bin/sh
# PC/router test harness for modem-restart. Hermetic: every external command is
# stubbed in $T/bin and every MR_* path points into $T. Run: busybox sh test.sh
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/mrtest.XXXXXX) && [ -n "$T" ] && [ -d "$T" ] || { echo "ABORT: mktemp failed; refusing to run" >&2; exit 1; }
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/bin" "$T/bb" "$T/poison"
# R28: this suite also runs ON THE ROUTER (install.sh selftest), where a forgotten
# stub would be a real adb reboot, ifup or mail. So: (a) where busybox has no
# --install (the router's), fall back to the system's own applets, which are
# already BusyBox there; (b) PATH ends in poison scripts that record the call
# and fail, and the run fails if any were hit; (c) world() refuses any MR_* path
# outside $T.
busybox --install -s "$T/bb" >/dev/null 2>&1 || : # no --install: system applets
for c in adb ifup ifdown reboot poweroff house-notify logger gcom; do
	printf '#!/bin/sh\necho "UNSTUBBED %s $*" >> "%s/unstubbed"\nexit 1\n' "$c" "$T" > "$T/poison/$c"
	chmod +x "$T/poison/$c"
	rm -f "$T/bb/$c"	# an installed applet of that name must not hide the poison
done
PATH="$T/bin:$T/poison:$T/bb:$PATH"
export PATH T
t_pass=0 t_fail=0
check() { if [ "$2" = "$3" ]; then t_pass=$((t_pass + 1)); echo "  pass  $1"; else t_fail=$((t_fail + 1)); echo "  FAIL  $1: got '$2', want '$3'"; fi; }
truth() { # truth <name> <want yes|no> <cmd...>
	_n=$1 _w=$2; shift 2
	if "$@"; then _g=yes; else _g=no; fi
	check "$_n" "$_g" "$_w"
}

stub() { # stub <cmd> [script body]
	{ echo '#!/bin/sh'; echo "echo \"$1 \$*\" >> \"\$T/calls\""; [ -n "$2" ] && echo "$2"; echo 'exit 0'; } > "$T/bin/$1"
	chmod +x "$T/bin/$1"
	# busybox sh runs applets (ifup, logger, pidof, kill, reboot...) ahead of PATH;
	# a function wins over both, so the stub is what runs in this shell.
	eval "$1() { \"$T/bin/$1\" \"\$@\"; }"
	echo "$1() { \"$T/bin/$1\" \"\$@\"; }" >> "$T/stubfuncs.sh"
}
mkstubs() {
	for c in adb ifup ifdown ping logread kill reboot; do stub $c; done
	stub uci 'if [ "$1" = -q ] && [ "$2" = get ]; then v=$(grep "^$3=" "$T/uci" | head -n 1); [ -n "$v" ] || exit 1; echo "${v#*=}"; fi'
	stub pidof '[ -s "$T/pidof_out" ] && { cat "$T/pidof_out"; exit 0; }; exit 1'
	stub ifstatus 'cat "$T/ifstatus_out" 2>/dev/null'
	stub logger 'echo "$*" >> "$T/log_lines"'
	stub house-notify 'echo "$*" >> "$T/mails"'
	stub smstools3 '[ "$1" = enabled ] && [ -f "$T/smsd_enabled" ] && exit 0; [ "$1" = enabled ] && exit 1'
	# gcom: runcommand.gcom sends $COMMAND; any other script is the APN question
	stub gcom 'case "$*" in *runcommand.gcom) echo "at $COMMAND" >> "$T/calls"; [ ! -f "$T/gcom_hook" ] || . "$T/gcom_hook"; [ ! -f "$T/at_refused" ] || exit 1 ;; *) echo "at APN?" >> "$T/calls"; [ ! -f "$T/apn_hook" ] || . "$T/apn_hook"; cat "$T/apn_out" 2>/dev/null ;; esac'
	mkdir -p "$T/init"; cp "$T/bin/smstools3" "$T/init/smstools3"; rm "$T/bin/smstools3"
	mv "$T/bin/house-notify" "$T/house-notify"
	# mr: run modem-restart in a child shell WITH the stub functions loaded
	# (functions do not cross into a plain `sh modem-restart`). Use: sh "$T/bin/mr" <args>
	cat > "$T/bin/mr" <<MREOF
. "$T/stubfuncs.sh"
MR_LIB=1 . "$HERE/modem-restart"
if [ "\$1" = --run ]; then shift; "\$@"; else main "\$@"; fi
MREOF
}

# fake-world pieces
add_iface() { # add_iface <dev> <hexif> <tty>
	d=$T/w/sys/devices/$1/$1:1.$(printf %d "0x$2")
	mkdir -p "$d/$3"; echo "$2" > "$d/bInterfaceNumber"
	mkdir -p "$T/w/sys/class/tty/$3"; ln -s "$d/$3" "$T/w/sys/class/tty/$3/device"
	: > "$T/w/dev/$3"
}
world_modem() { # world_modem [product]   ttyUSB0..4 = 08 09 0a 0b 0d
	mkdir -p "$T/w/sys/bus/usb/devices" "$T/w/sys/devices/1-1"
	echo 1782 > "$T/w/sys/devices/1-1/idVendor"; echo "${1:-4055}" > "$T/w/sys/devices/1-1/idProduct"
	ln -s "$T/w/sys/devices/1-1" "$T/w/sys/bus/usb/devices/1-1"
	add_iface 1-1 08 ttyUSB0; add_iface 1-1 09 ttyUSB1; add_iface 1-1 0a ttyUSB2
	add_iface 1-1 0b ttyUSB3; add_iface 1-1 0d ttyUSB4
}
world_shifted() { # smsd interface 0d now shows up as ttyUSB5
	rm -rf "$T/w/sys/class/tty/ttyUSB4" "$T/w/dev/ttyUSB4" "$T/w/sys/devices/1-1/1-1:1.13/ttyUSB4"
	add_iface 1-1 0d ttyUSB5
	add_iface 1-1 0e ttyUSB4
}
world_gsm() { # world_gsm [fdtarget]: smsd GSM1 child as pid 99999999
	mkdir -p "$T/w/proc/99999999/fd"
	printf '/usr/bin/smsd\0-t\0-n\0GSM1_______\0' > "$T/w/proc/99999999/cmdline"
	ln -s "${1:-/dev/ttyUSB4}" "$T/w/proc/99999999/fd/5"
	echo 99999999 > "$T/pidof_out"
}
guard_paths() { # every path override must point under $T, or the suite touches the real system
	[ -n "${T:-}" ] && [ -d "$T" ] || { echo "ABORT: T is empty or missing; refusing to run" >&2; return 1; }
	for _v in MR_SYSFS MR_PROC MR_DEV MR_RUN MR_LOCK MR_LOG MR_SMSD_CONF MR_INIT MR_CALLFLAG MR_TRUNK_APPLIED MR_LTE_MISSES MR_NOTIFY MR_NETIFD_PROTO MR_MOBILED_PID; do
		eval "_p=\${$_v:-}"
		case "$_p" in "$T"/*) ;; *) echo "ABORT: $_v='$_p' is not under $T; refusing to run" >&2; return 1 ;; esac
	done
}
world() { # fresh world, sources modem-restart in library mode
	rm -rf "$T/stubfuncs.sh" "$T/w" "$T/calls" "$T/log_lines" "$T/mails" "$T/uci" "$T/pidof_out" "$T/ifstatus_out" "$T/smsd_enabled" "$T/init" "$T/house-notify" "$T/apn_out" "$T/apn_hook" "$T/gcom_hook" "$T/at_refused"
	mkdir -p "$T/w/dev" "$T/w/proc" "$T/w/sys" "$T/w/run" "$T/w/etc"
	mkstubs
	: > "$T/calls"
	echo 'device = /dev/ttyUSB4' > "$T/w/etc/smsd.conf"
	MR_SYSFS=$T/w/sys MR_PROC=$T/w/proc MR_DEV=$T/w/dev MR_RUN=$T/w/run MR_LOCK=$T/w/lock
	MR_LOG=$T/w/restarts.log MR_SMSD_CONF=$T/w/etc/smsd.conf MR_INIT=$T/init
	MR_CALLFLAG=$T/w/mobile-call MR_TRUNK_APPLIED=$T/w/trunk.applied MR_LTE_MISSES=$T/w/lte.misses
	MR_NOTIFY=$T/house-notify MR_NETIFD_PROTO=$T/w/netifd-proto.sh MR_MOBILED_PID=$T/w/mobiled.pid
	MR_TICK=0 MR_LIB=1
	unset MR_NOW MR_TEST_TICK
	export MR_SYSFS MR_PROC MR_DEV MR_RUN MR_LOCK MR_LOG MR_SMSD_CONF MR_INIT MR_CALLFLAG MR_TRUNK_APPLIED MR_LTE_MISSES MR_NOTIFY MR_NETIFD_PROTO MR_MOBILED_PID MR_TICK MR_LIB
	. "$HERE/modem-restart"
	guard_paths || exit 1
}
# the only place that depends on file mtimes: age_of F N -> MR_NOW = mtime(F)+N
age_of() { MR_NOW=$(( $(date -r "$1" +%s) + $2 )); export MR_NOW; }
healthy() { world; world_modem; world_gsm; : > "$T/smsd_enabled"; }

[ -f "$HERE/modem-restart" ] || { echo "FAIL: modem-restart missing"; echo "0 passed, 1 failed"; exit 1; }

echo "== harness"
world
for c in adb ifup ifdown uci reboot logger pidof kill; do
	_r=$(command -v $c); $c _probe >/dev/null 2>&1
	if grep -q "^$c _probe\$" "$T/calls"; then _r=stub; fi
	check "harness_hermetic_$c" "$_r" stub
done

echo "== router safety (R28)"
( MR_LOG=/srv/log/x; guard_paths ) >/dev/null 2>&1; check guard_rejects_real_path "$?" 1
( unset MR_NOTIFY; guard_paths ) >/dev/null 2>&1; check guard_rejects_unset "$?" 1
( T=; guard_paths ) >/dev/null 2>&1; check guard_rejects_empty_T "$?" 1
guard_paths; check guard_accepts_harness "$?" 0
# BusyBox on the PC prefers its own applets over PATH (ifup, reboot, logger...), so
# those poison scripts are run by path here; adb and house-notify are no applets and
# prove the PATH lookup itself. The router's BusyBox does follow PATH.
check poison_first_on_path_after_stubs "$(case "$PATH" in "$T/bin:$T/poison:"*) echo yes ;; *) echo no ;; esac)" yes
rm -f "$T/unstubbed" "$T/bin/adb"; env adb probe-adb 2>/dev/null; _rc=$?
check poison_catches_unstubbed_by_path "$_rc|$(cat "$T/unstubbed" 2>/dev/null)" "1|UNSTUBBED adb probe-adb"
rm -f "$T/unstubbed"
for c in adb ifup ifdown reboot poweroff house-notify logger; do
	"$T/poison/$c" probe-$c 2>/dev/null; _rc=$?
	check "poison_${c}_fails_and_records" "$_rc|$(tail -n 1 "$T/unstubbed" 2>/dev/null)" "1|UNSTUBBED $c probe-$c"
done
world; : > "$T/unstubbed"	# restores the stubs; the deliberate misses above are cleared

echo "== presence and ports"
world; world_modem;           truth present_by_usb_id yes modem_present
world; world_modem 9999;      truth present_by_usb_id_wrong no modem_present
world;                        truth present_none no modem_present
world; world_modem;           check ifnum_0d "$(ifnum ttyUSB4)" 0d
world; world_modem;           check ifnum_missing "$(ifnum ttyUSB9)" -
world; world_modem;           truth port_map_ok_true yes port_map_ok
world; world_modem; echo 0c > "$T/w/sys/devices/1-1/1-1:1.11/bInterfaceNumber"; truth port_map_dial_port_wrong no port_map_ok
world; world_modem; rm -rf "$T/w/sys/class/tty/ttyUSB2"; truth port_map_port_missing no port_map_ok
world; world_modem; world_shifted; truth port_map_shifted no port_map_ok
world; check smsd_device "$(smsd_device)" /dev/ttyUSB4

echo "== smsd_state"
world;                                   check smsd_state_absent "$(smsd_state)" absent
world; world_modem;                      check smsd_state_off "$(smsd_state)" off
world; world_modem; world_shifted; world_gsm; : > "$T/smsd_enabled"
                                         check smsd_state_renumbered "$(smsd_state)" renumbered
world; world_modem; world_gsm '/dev/ttyUSB4 (deleted)'; : > "$T/smsd_enabled"
                                         check smsd_state_stale "$(smsd_state)" stale
world; world_modem; world_gsm; : > "$T/smsd_enabled"; rm "$T/w/dev/ttyUSB4"
                                         check smsd_state_nodev "$(smsd_state)" nodev
healthy; echo '# no device line' > "$MR_SMSD_CONF"
                                         check smsd_state_nodev_noconf "$(smsd_state)" nodev
healthy; rm "$MR_SMSD_CONF"
                                         check smsd_state_nodev_missingconf "$(smsd_state)" nodev
healthy; echo 1000 > "$MR_RUN/smsd-noreg"; MR_NOW=1060; export MR_NOW
                                         check smsd_state_noreg "$(smsd_state)" noreg
healthy; echo 1000 > "$MR_RUN/smsd-noreg"; MR_NOW=1400; export MR_NOW
                                         check smsd_state_noreg_old "$(smsd_state)" ok
world; world_modem; : > "$T/smsd_enabled"; mkdir -p "$MR_RUN"; : > "$MR_RUN/smsd-stopped"; age_of "$MR_RUN/smsd-stopped" 30
                                         check smsd_state_starting "$(smsd_state)" starting
world; world_modem; : > "$T/smsd_enabled"; mkdir -p "$MR_RUN"; : > "$MR_RUN/smsd-stopped"; age_of "$MR_RUN/smsd-stopped" 200
                                         check smsd_state_stopped "$(smsd_state)" stopped
world; world_modem; : > "$T/smsd_enabled"
                                         check smsd_state_stopped_nomarker "$(smsd_state)" stopped
healthy;                                 check smsd_state_ok "$(smsd_state)" ok
healthy;                                 check smsd_gsm_pid "$(smsd_gsm_pid)" 99999999
world; world_modem; world_gsm; printf '/usr/bin/smsd\0-t\0-n\0OTHER\0' > "$T/w/proc/99999999/cmdline"
                                         check smsd_gsm_pid_other "$(smsd_gsm_pid)" ""
healthy; check smsd_state_cli "$(main smsd-state)" ok

echo "== wrapper"
healthy; sh "$T/bin/mr" --run logger -t x probe; check hermetic_wrapper_logger "$(grep -c '^logger -t x probe$' "$T/calls")" 1
healthy; _o=$(sh "$T/bin/mr" status); check cli_status_runs "$?:$(echo "$_o" | grep -c '^Modem:\|^SMS:')" "0:2"
sh "$T/bin/mr" bogus >/dev/null 2>&1; check cli_unknown_subcommand "$?" 2

echo "== call, fibre, lock, cfg"
world; : > "$MR_CALLFLAG";            truth call_active_now yes call_active
world; : > "$MR_CALLFLAG"; age_of "$MR_CALLFLAG" 10800; truth call_active_3h no call_active
# /tmp is world-writable: only a plain file of our own (root's on the router) counts
world; : > "$T/w/fresh"; ln -s "$T/w/fresh" "$MR_CALLFLAG"; truth call_active_symlink no call_active
world;                                truth call_active_none no call_active
world; echo '    "up": true,' > "$T/ifstatus_out"; truth fibre_up_yes yes fibre_up
world; echo '    "up": false,' > "$T/ifstatus_out"; truth fibre_up_no no fibre_up
world; echo 'housemsg.watch.fibre_iface=other' > "$T/uci"; echo '"up": true' > "$T/ifstatus_out"; fibre_up
check fibre_up_iface_from_uci "$(grep '^ifstatus' "$T/calls")" "ifstatus other"
world; truth lock_fresh_absent no lock_fresh
world; mkdir "$MR_LOCK"; truth lock_fresh_fresh yes lock_fresh
world; mkdir "$MR_LOCK"; age_of "$MR_LOCK" 700; truth lock_fresh_700s no lock_fresh
world; check cfg_default "$(cfg daily_cap 3)" 3
world; echo 'modemrecovery.main.daily_cap=7' > "$T/uci"; check cfg_set "$(cfg daily_cap 3)" 7

echo "== mask and status"
world; check mask_number "$(echo 'RING +15555550123' | mask)" 'RING ******123'
world; check mask_short "$(echo 'code 123456 ok' | mask)" 'code 123456 ok'
world; log_line "hello"; check log_line "$(cat "$T/log_lines")" "-t modem-restart hello"
healthy; echo 'modemrecovery.main.auto=1' > "$T/uci"
_s=$(main status)
check status_sms "$(echo "$_s" | grep '^SMS:')" "SMS: ok"
check status_lock "$(echo "$_s" | grep '^Lock:')" "Lock: none"
check status_auto "$(echo "$_s" | grep '^Automatic restarts:')" "Automatic restarts: on"
check status_last "$(echo "$_s" | sed -n '/^Last restarts:/,$p' | tail -n 1)" "  none"
echo 'modemrecovery.main.auto=0' > "$T/uci"
check status_auto_off "$(main status | grep '^Automatic restarts:')" "Automatic restarts: off"
main bogus >/dev/null 2>&1; check unknown_subcommand_rc "$?" 2

echo "== restart_modem"
rworld() { # healthy modem + scripted reboot world (vanish, 3 ticks away, back with lower uptime)
	healthy
	cat > "$T/init/smstools3" <<'SEOF'
#!/bin/sh
echo "smstools3 $*" >> "$T/calls"
case $1 in
enabled) [ -f "$T/smsd_enabled" ]; exit $? ;;
stop) if [ -f "$T/slow_stop" ]; then echo 2 > "$T/stop_pending"; else rm -f "$T/pidof_out"; fi ;;
start)
	[ -f "$T/smsd_dead" ] && exit 0
	mkdir -p "$T/w/proc/99999999/fd"
	printf '/usr/bin/smsd\0-t\0-n\0GSM1_______\0' > "$T/w/proc/99999999/cmdline"
	ln -sf /dev/ttyUSB4 "$T/w/proc/99999999/fd/5"
	echo 99999999 > "$T/pidof_out" ;;
esac
exit 0
SEOF
	cat > "$T/bin/adb" <<'AEOF'
#!/bin/sh
echo "adb $*" >> "$T/calls"
mode=$(cat "$T/adb_mode" 2>/dev/null)
case "$*" in
"shell cat /proc/uptime")
	[ -f "$T/adb_hang" ] && { echo $$ > "$T/hang.pid"; exec sleep 6007; }
	[ -f "$T/call_on_uptime" ] && : > "$MR_CALLFLAG"
	[ -f "$T/uptime" ] || exit 1
	cat "$T/uptime" ;;
"reboot") [ -f "$T/call_on_reboot" ] && : > "$MR_CALLFLAG"; echo "pidof_present=$([ -f "$T/pidof_out" ] && echo yes || echo no)" > "$T/at_reboot"; [ "$mode" = shellonly ] || [ "$mode" = none ] || : > "$T/rebooted" ;;
"shell reboot") [ "$mode" = none ] || : > "$T/rebooted" ;;
esac
exit 0
AEOF
	cat > "$T/bin/ping" <<'PEOF'
#!/bin/sh
echo "ping $*" >> "$T/calls"
[ -f "$T/ping_fail" ] && exit 1
echo "round-trip min/avg/max = 40.1/42.7/45.0 ms"
PEOF
	chmod +x "$T/bin/adb" "$T/bin/ping" "$T/init/smstools3"
	rm -f "$T/rebooted" "$T/sim_n" "$T/adb_mode" "$T/adb_hang" "$T/call_on_uptime" "$T/call_on_reboot" "$T/slow_stop" "$T/stop_pending" "$T/at_reboot" "$T/hang.pid" "$T/no_return" "$T/ping_fail" "$T/smsd_dead"
	echo "5000.12 9000.00" > "$T/uptime"; echo "10.30 20.00" > "$T/uptime_after"
	# the router's own running time and boot id (the two files above are the modem's)
	mkdir -p "$T/w/proc/sys/kernel/random"
	echo "700.41 1200.00" > "$T/w/proc/uptime"; echo 11111111-2222-3333-4444-555555555555 > "$T/w/proc/sys/kernel/random/boot_id"
	printf '"up": true,\n"l3_device": "wwan0",\n' > "$T/ifstatus_out"
	echo 'proto_set_available() { echo "proto_set_available $*" >> "$T/calls"; }' > "$MR_NETIFD_PROTO"
	MR_TEST_TICK=sim_tick MR_ADB_TICK=1 MR_ADB_STEPS=3; export MR_TEST_TICK MR_ADB_TICK MR_ADB_STEPS
	MR_FORCE=
}
sim_tick() {
	local n
	if [ -f "$T/stop_pending" ]; then
		n=$(( $(cat "$T/stop_pending") - 1 ))
		if [ $n -le 0 ]; then rm -f "$T/stop_pending" "$T/pidof_out"; else echo $n > "$T/stop_pending"; fi
	fi
	[ -f "$T/rebooted" ] || return 0
	if [ ! -f "$T/sim_n" ]; then
		echo 0 > "$T/sim_n"; rm -rf "$T/w/sys" "$T/w"/dev/ttyUSB*; return 0
	fi
	[ -f "$T/no_return" ] && return 0
	n=$(( $(cat "$T/sim_n") + 1 )); echo $n > "$T/sim_n"
	if [ $n -ge 3 ]; then
		world_modem; cp "$T/uptime_after" "$T/uptime"; [ -z "$MR_NOW" ] || MR_NOW=$((MR_NOW + ${SIM_ADVANCE:-0})); rm -f "$T/rebooted" "$T/sim_n"
	fi
}
callsum() { grep -E "$1" "$T/calls" | tr '\n' ,; }
mails() { grep -c '^notice ' "$T/mails" 2>/dev/null || echo 0; }

rworld; restart_modem manual manual test; check restart_ok_rc "$?" 0
check restart_ok_calls "$(callsum '^(smstools3 (stop|start)|adb reboot)')" "smstools3 stop,adb reboot,smstools3 start,"
check restart_ok_log "$(awk -F'\t' '{print $2"|"$3"|"$4"|"$6}' "$MR_LOG")|$(wc -l < "$MR_LOG")" "manual|manual|ok|test|1"
check restart_ok_mail_count "$(mails)" 1
check restart_ok_mail_subject "$(grep -c '^notice modem-restart [0-9]* Modem restarted: test ' "$T/mails")" 1
for _l in 'SMS: ok' 'LTE: ok (ping 42 ms)' 'Mobile line: not installed' 'Proof: ok' 'Started by: manual' 'Reason: test'; do
	check "restart_ok_body_$_l" "$(grep -c "^\(notice .* \)\?$_l\|$_l" "$T/mails")" 1
done
truth restart_ok_lock_gone no test -e "$MR_LOCK"
truth restart_ok_marker_gone no test -e "$MR_RUN/smsd-stopped"
check restart_ok_adb_uptime_twice "$(grep -c '^adb shell cat /proc/uptime' "$T/calls")" 2

world; restart_modem manual manual x; check restart_modem_absent_rc "$?" 2
check restart_modem_absent_logline "$(grep -c "restart refused" "$T/log_lines")" 1
check restart_modem_absent_calls "$(grep -c '^adb' "$T/calls")|$(test -e "$MR_LOG" && echo log || echo nolog)" "0|nolog"
rworld; mkdir "$MR_LOCK"; echo mine > "$MR_LOCK/who"; restart_modem manual manual x; check restart_lock_held_rc "$?" 2
check restart_lock_held_intact "$(cat "$MR_LOCK/who")" mine
check restart_lock_held_logline "$(grep -c "restart refused" "$T/log_lines")" 1
check restart_lock_held_calls "$(grep -c '^adb\|^smstools3 stop' "$T/calls")" 0
rworld; mkdir "$MR_LOCK"; age_of "$MR_LOCK" 700; restart_modem manual manual x; check restart_lock_stale_taken_over "$?" 0
rworld; : > "$MR_CALLFLAG"; restart_modem manual manual x; check restart_call_active_manual_rc "$?" 3
truth restart_call_active_lock_gone no test -e "$MR_LOCK"
check restart_call_active_logline "$(grep -c "restart deferred" "$T/log_lines")" 1
check restart_call_active_manual_calls "$(grep -c '^smstools3 stop\|^adb' "$T/calls")|$(test -e "$MR_LOG" && echo log || echo nolog)" "0|nolog"
rworld; : > "$MR_CALLFLAG"; MR_FORCE=1; restart_modem manual manual x; check restart_call_active_force "$?" 0
rworld; : > "$T/call_on_uptime"; restart_modem manual manual x; check call_starts_mid_restart_rc "$?" 3
check call_starts_mid_restart_calls "$(grep -c '^smstools3 start' "$T/calls")|$(grep -c '^adb reboot' "$T/calls")|$(mails)|$(test -e "$MR_LOG" && echo log || echo nolog)|$(test -e "$MR_RUN/smsd-stopped" && echo marker || echo nomarker)" "1|0|0|nolog|nomarker"
rworld; echo shellonly > "$T/adb_mode"; : > "$T/call_on_reboot"; restart_modem manual manual x; check call_starts_before_second_reboot_rc "$?" 3
check call_starts_before_second_reboot "$(grep -c '^adb shell reboot' "$T/calls")|$(grep -c '^smstools3 start' "$T/calls")|$(test -e "$MR_LOG" && echo log || echo nolog)|$(test -e "$MR_RUN/smsd-stopped" && echo marker || echo nomarker)|$(mails)" "0|1|nolog|nomarker|0"
truth call_starts_before_second_reboot_lock_gone no test -e "$MR_LOCK"
rworld; echo shellonly > "$T/adb_mode"; restart_modem manual manual x; check fallback_shell_reboot_rc "$?" 0
check fallback_shell_reboot_calls "$(callsum '^adb (shell )?reboot')" "adb reboot,adb shell reboot,"
rworld; echo none > "$T/adb_mode"; restart_modem manual manual x; check no_at_fallback_rc "$?" 1
truth no_at_fallback_lock_gone no test -e "$MR_LOCK"
check no_at_fallback_mobile "$(grep -c "Mobile line: not installed" "$T/mails")" 1
check no_at_fallback_dev "$(wc -c < "$T/w/dev/ttyUSB4")" 0
check failed_vanish_log "$(awk -F'\t' '{print $4}' "$MR_LOG")" failed:vanish
check failed_vanish_mail "$(grep -c '^notice modem-restart-failed [0-9]* Modem restart failed (vanish): x ' "$T/mails")|$(mails)" "1|1"
check failed_vanish_text "$(grep -c "adb couldn't restart the modem; check adb devices on the router" "$T/mails")" 1
check failed_vanish_smsd "$(grep -c '^smstools3 start' "$T/calls")|$(test -e "$MR_RUN/smsd-stopped" && echo marker || echo nomarker)" "1|nomarker"
rworld; : > "$T/no_return"; restart_modem manual manual x; check failed_back_rc "$?" 1
truth failed_back_lock_gone no test -e "$MR_LOCK"
check failed_back_log "$(awk -F'\t' '{print $4}' "$MR_LOG")" failed:back
check failed_back_smsd "$(grep -c '^smstools3 start' "$T/calls")|$(test -e "$MR_RUN/smsd-stopped" && echo marker || echo nomarker)" "0|marker"
check failed_back_mail "$(grep -c '^notice modem-restart-failed ' "$T/mails")" 1
rworld; rm "$T/smsd_enabled"; restart_modem manual manual x; check smsd_disabled_restart_rc "$?" 0
check smsd_disabled_restart "$(grep -c '^smstools3 start' "$T/calls")|$(grep -c 'SMS: off on purpose' "$T/mails")" "0|1"
rworld; echo 'network.wwan.auto=0' > "$T/uci"; restart_modem manual manual x; check lte_off_on_purpose_rc "$?" 0
check lte_off_on_purpose "$(grep -c '^ifup' "$T/calls")|$(grep -c 'LTE: off on purpose' "$T/mails")" "0|1"
rworld; echo 'network.wwan.disabled=1' > "$T/uci"; restart_modem manual manual x
check lte_disabled_off_on_purpose "$(grep -c '^ifup' "$T/calls")|$(grep -c 'LTE: off on purpose' "$T/mails")" "0|1"
rworld; : > "$T/ifstatus_out"; restart_modem manual manual x; check lte_redial_once_rc "$?" 0
check lte_redial_once "$(grep -c '^ifup wwan' "$T/calls")|$(grep -c '^proto_set_available wwan 1' "$T/calls")|$(grep -c 'Modem restarted, but LTE not back: x' "$T/mails")" "1|1|1"
rworld; : > "$T/trunk.applied"; : > "$T/w/trunk.applied"; echo 99999998 > "$MR_MOBILED_PID"
restart_modem manual manual x; check mobile_usr2_rc "$?" 0
check mobile_usr2 "$(grep -c '^kill -USR2 99999998$' "$T/calls")|$(grep -c 'Mobile line: not back' "$T/mails")|$(grep -c 'Modem restarted, but mobile line not back: x' "$T/mails")" "1|1|1"
rworld; : > "$T/w/trunk.applied"; echo 99999998 > "$MR_MOBILED_PID"; mkdir -p "$T/w/proc/99999998/fd"; ln -s "$T/w/dev/ttyUSB0" "$T/w/proc/99999998/fd/3"
restart_modem manual manual x
check mobile_ok "$(grep -c '^kill' "$T/calls")|$(grep -c 'Mobile line: ok' "$T/mails")" "0|1"
rworld; restart_modem manual manual x; check mobile_not_installed "$(grep -c 'Mobile line: not installed' "$T/mails")" 1
rworld; echo "60.0 1" > "$T/uptime"; echo "200.0 1" > "$T/uptime_after"; MR_NOW=1000000; SIM_ADVANCE=300; export MR_NOW; restart_modem manual manual x; check proof_after_recent_restart_rc "$?" 0
check proof_after_recent_restart "$(grep -c 'Proof: ok (uptime 200 s, was 60 s)' "$T/mails")" 1
SIM_ADVANCE=
rworld; rm "$T/uptime"; restart_modem manual manual x; check proof_no_before "$(grep -c 'Proof: not available (no uptime before restart)' "$T/mails")" 1
rworld; cp "$T/uptime" "$T/uptime_after"; restart_modem manual manual x; check proof_failed_rc "$?" 1
check proof_failed "$(awk -F'\t' '{print $4}' "$MR_LOG")|$(grep -c '^notice modem-restart-failed .*(proof)' "$T/mails")" "failed:proof|1"
rworld; : > "$T/slow_stop"; restart_modem manual manual x; check slow_stop_rc "$?" 0
check slow_stop_waits "$(cat "$T/at_reboot")" "pidof_present=no"
rworld; restart_modem manual manual "call +15555550123	x"; check reason_masked_rc "$?" 0
check reason_masked "$(awk -F'\t' '{print NF"|"$6}' "$MR_LOG")|$(grep -c 'Modem restarted: call \*\*\*\*\*\*123 x ' "$T/mails")" "6|call ******123 x|1"
rworld; : > "$T/adb_hang"; restart_modem manual manual x; check adb_hang_bounded_rc "$?" 0
check adb_hang_bounded "$(grep -c 'Proof: not available' "$T/mails")" 1
check adb_hang_stub_ran "$(test -s "$T/hang.pid" && echo yes || echo no)" yes
truth adb_hang_no_leftover no sh -c 'command kill -0 "$(cat "$1")" 2>/dev/null' x "$T/hang.pid"
world; sh "$T/bin/mr" restart --force --reason foo >/dev/null; check cli_restart_absent_rc "$?" 2
rworld; : > "$MR_CALLFLAG"; sh "$T/bin/mr" restart >/dev/null; check cli_restart_call_active_rc "$?" 3
rworld; : > "$MR_CALLFLAG"; check cli_restart_call_active_msg "$(sh "$T/bin/mr" restart | grep -c 'call is in progress')" 1
world; check cli_restart_absent_msg "$(sh "$T/bin/mr" restart | grep -c '^Refused')" 1
rworld; : > "$MR_CALLFLAG"; sh "$T/bin/mr" restart --bogus 2>/dev/null; check cli_restart_bad_arg_rc "$?" 2

echo "== automatic restarts"
NOW=1000000
seed() { printf '%s\t%s\t%s\tok\t20\t%s\n' "$1" "$2" "${3:-watchdog}" "${4:-reason $1}" >> "$MR_LOG"; }
awrld() { rworld; MR_NOW=$NOW; export MR_NOW; }
awrld; echo 'modemrecovery.main.auto=0' > "$T/uci"; main auto lte-standby wedged >/dev/null; check auto_disabled_rc "$?" 4
check auto_disabled "$(grep -c '^adb' "$T/calls")|$(grep -c 'disabled' "$T/log_lines")|$(mails)" "0|1|0"
awrld; seed $((NOW - 3600)) auto; seed $((NOW - 7200)) auto; seed $((NOW - 10000)) auto
main auto lte-standby wedged >/dev/null; check auto_cap_rc "$?" 4
check auto_cap_no_adb "$(grep -c '^adb' "$T/calls")" 0
check auto_cap_mail "$(grep -c '^notice modem-restart-cap 0 Automatic modem restarts paused until '"$(date -d @$((NOW - 10000 + 86400)) +%H:%M)" "$T/mails")|$(mails)" "1|1"
check auto_cap_mail_body "$(grep -c 'Restart: .* - reason '$((NOW - 10000))'$' "$T/mails")|$(grep -c '^Paused until: ' "$T/mails")|$(grep -c 'Restart: ' "$T/mails")" "1|1|3"
check auto_cap_mailed_file "$(cat "$MR_RUN/cap-mailed")" "$((NOW - 10000 + 86400))"
main auto lte-standby wedged >/dev/null; check auto_cap_second_rc "$?" 4
check auto_cap_once_per_pause "$(mails)" 1
MR_NOW=$((NOW + 90000)); seed $((NOW + 87000)) auto; seed $((NOW + 88000)) auto; seed $((NOW + 89000)) auto; main auto lte-standby wedged >/dev/null; check auto_cap_next_pause_rc "$?" 4
check auto_cap_next_pause_mails "$(mails)" 2
awrld; seed $((NOW - 3600)) auto; seed $((NOW - 7200)) auto; seed $((NOW - 90000)) auto
main auto lte-standby wedged >/dev/null; check auto_old_entries_not_counted_rc "$?" 0
check auto_report_count "$(grep -c '^Automatic restarts in the last 24 h: 3 of 3$' "$T/mails")" 1
awrld; echo 'modemrecovery.main.daily_cap=5' > "$T/uci"; seed $((NOW - 3600)) auto; seed $((NOW - 7200)) auto; seed $((NOW - 10000)) auto
main auto lte-standby wedged >/dev/null; check auto_cap_from_uci_rc "$?" 0
awrld; seed $((NOW - 3600)) manual; seed $((NOW - 7200)) manual; seed $((NOW - 10000)) manual
main auto lte-standby wedged >/dev/null; check auto_cap_manual_not_counted_rc "$?" 0
check auto_cap_manual_not_counted "$(callsum '^adb reboot')" "adb reboot,"
awrld; seed $((NOW - 600)) auto
main auto lte-standby wedged >/dev/null; check auto_gap_after_auto_rc "$?" 4
check auto_gap_after_auto "$(grep -c '^adb' "$T/calls")|$(mails)|$(grep -c 'gap' "$T/log_lines")" "0|0|1"
awrld; seed $((NOW - 2400)) auto
main auto lte-standby wedged >/dev/null; check auto_gap_old_enough_rc "$?" 0
awrld; mkdir -p "$MR_RUN"; echo $((NOW - 600)) > "$MR_RUN/returned"
main auto lte-standby wedged >/dev/null; check auto_gap_after_return_rc "$?" 4
check auto_gap_after_return "$(grep -c '^adb' "$T/calls")|$(mails)" "0|0"
awrld; mkdir -p "$MR_RUN"; echo $((NOW - 100000)) > "$MR_RUN/returned"; seed $((NOW - 2400)) auto
main auto lte-standby wedged >/dev/null; check auto_gap_uses_later_rc "$?" 0
awrld; mkdir -p "$MR_RUN"; echo garbage > "$MR_RUN/returned"
main auto lte-standby wedged >/dev/null; check auto_gap_garbage_returned_rc "$?" 0
awrld; seed $((NOW + 3600)) auto; seed $((NOW + 3600)) auto; seed $((NOW + 3600)) auto
main auto lte-standby wedged >/dev/null; check cap_future_entries_count_rc "$?" 4
check cap_future_entries_count "$(grep -c '^adb' "$T/calls")|$(mails)" "0|1"
awrld; seed $((NOW + 3600)) auto
main auto lte-standby wedged >/dev/null; check gap_future_entry_blocks_rc "$?" 4
awrld; mkdir -p "$MR_RUN"; echo $((NOW + 3600)) > "$MR_RUN/returned"
main auto lte-standby wedged >/dev/null; check gap_future_returned_blocks_rc "$?" 4
awrld; MR_LOG=$T/nodir/log; export MR_LOG
main auto lte-standby wedged >/dev/null; check cap_log_unwritable_auto_rc "$?" 4
check cap_log_unwritable_auto "$(grep -c "can't write $T/nodir/log; automatic restarts off until it can" "$T/log_lines")|$(grep -c '^adb' "$T/calls")" "1|0"
_o=$(main restart 2>&1); check cap_log_unwritable_manual_rc "$?" 0
awrld; mkdir "$T/w/logdir"; MR_LOG=$T/w/logdir; export MR_LOG
_o=$(main restart 2>&1); check log_append_fails_rc "$?" 0
check log_append_fails_quiet "$_o" "Modem restarted; a report was mailed."
check log_append_fails_logged "$(grep -c "can't write $T/w/logdir" "$T/log_lines")" 1
awrld; main auto lte-standby "wedged for 5 min" >/dev/null; check auto_ok_rc "$?" 0
check auto_ok_log "$(awk -F'\t' '{print $2"|"$3"|"$6}' "$MR_LOG")" "auto|lte-standby|wedged for 5 min"
check report_has_auto_count "$(grep -c '^Automatic restarts in the last 24 h: 1 of 3$' "$T/mails")" 1
check report_count_after_proof "$(grep -A1 '^Proof: ' "$T/mails" | tail -n 1)" "Automatic restarts in the last 24 h: 1 of 3"
awrld; restart_modem manual manual x; check report_manual_not_counted "$(grep -c '^Automatic restarts in the last 24 h: 0 of 3$' "$T/mails")" 1
awrld; : > "$MR_CALLFLAG"; main auto lte-standby x >/dev/null; check auto_call_in_progress_rc "$?" 3
main auto >/dev/null 2>&1; check auto_usage_rc "$?" 2
awrld; seed 1700000000 manual manual "call +15555550123 x"; seed $((NOW - 100)) auto
_s=$(main status)
check status_last_readable "$(echo "$_s" | grep -c "^  $(date -d @1700000000 '+%Y-%m-%d %H:%M') manual manual ok 20s call \*\*\*\*\*\*123 x$")" 1
check status_auto_count "$(echo "$_s" | grep '^Automatic restarts in the last 24 h:')" "Automatic restarts in the last 24 h: 1 of 3"

echo "== auto: log must be appendable"
awrld; mkdir "$T/w/logdir"; MR_LOG=$T/w/logdir; export MR_LOG
main auto lte-standby wedged >/dev/null; check auto_nolog_log_is_dir_rc "$?" 4
check auto_nolog_log_is_dir "$(grep -c "can't write $T/w/logdir; automatic restarts off until it can" "$T/log_lines")|$(grep -c '^adb' "$T/calls")" "1|0"

echo "== check"
ncalls() { grep -c '^\(adb\|smstools3 \(stop\|start\|restart\)\)' "$T/calls"; }	# restart-type calls only
awrld; mkdir "$MR_LOCK"; touch "$MR_LOCK"; unset MR_NOW; echo "$NOW call=no" > "$MR_RUN/unplanned"
main check; check check_lock_fresh_noop "$?|$(ncalls)|$(mails)|$(test -e "$MR_RUN/unplanned" && echo kept)" "0|0|0|kept"
awrld; rm -rf "$T/w/sys"; echo "$NOW call=no" > "$MR_RUN/unplanned"
main check; check check_absent_noop "$?|$(ncalls)|$(mails)|$(test -e "$MR_RUN/unplanned" && echo kept)" "0|0|0|kept"
awrld; echo "$NOW call=yes" > "$MR_RUN/unplanned"
printf '#!/bin/sh\necho "logread $*" >> "$T/calls"\necho "mobiled: RING +15555550123"\n' > "$T/bin/logread"; chmod +x "$T/bin/logread"
main check; check check_unplanned_mail_rc "$?" 0
check check_unplanned_mail_count "$(grep -c "^notice modem-unplanned 6 The modem restarted on its own at $(date -d @$NOW +%H:%M) When: " "$T/mails")|$(mails)" "1|1"
check check_unplanned_mail_body "$(grep -c 'When: ' "$T/mails")|$(grep -c '^Mobile-line call at the time: yes$' "$T/mails")|$(grep -c '^Last mobile-line log lines:$' "$T/mails")|$(grep -c '\*\*\*\*\*\*123' "$T/mails")|$(grep -c 15555550123 "$T/mails")" "1|1|1|1|0"
truth check_unplanned_file_removed no test -e "$MR_RUN/unplanned"
check check_unplanned_logread_args "$(grep '^logread' "$T/calls")" "logread -e mobiled"
awrld; rm "$T/w/proc/99999999/fd/5"; world_gsm '/dev/ttyUSB4 (deleted)'
main check; main check; MR_NOW=$((NOW + 300)); export MR_NOW; main check
check check_stale_restarts_smsd_once "$(grep -c '^smstools3 restart' "$T/calls")" 1
MR_NOW=$((NOW + 601)); export MR_NOW; main check
check check_stale_restarts_again_after_600 "$(grep -c '^smstools3 restart' "$T/calls")" 2
awrld; world_shifted; main check
check check_renumbered_fibre_up "$(grep -c '^adb reboot' "$T/calls")|$(awk -F'\t' '{print $2"|"$3"|"$6}' "$MR_LOG")" "1|auto|sms-check|SMS port renumbered"
awrld; world_shifted; : > "$T/ifstatus_out"; main check; _rc=$?
check check_renumbered_fibre_down "$(grep -c '^adb' "$T/calls")|$(grep -c '^smstools3 \(stop\|start\|restart\)' "$T/calls")|$_rc" "0|0|0"
awrld; world_shifted; echo 'modemrecovery.main.auto=0' > "$T/uci"; main check; _rc=$?
check check_renumbered_auto_blocked "$_rc|$(grep -c '^adb' "$T/calls")|$(grep -c 'automatic restart not done (disabled)' "$T/log_lines")" "0|0|1"
awrld; rm -f "$T/smsd_enabled" "$T/pidof_out"; main check
check smsd_disabled_check "$(ncalls)|$(mails)" "0|0"
awrld; rm -f "$T/w/dev/ttyUSB4"; main check; main check; MR_NOW=$((NOW + 100)); export MR_NOW; main check
check check_nodev_logged_hourly "$(grep -c 'no SMS device' "$T/log_lines")|$(ncalls)" "1|0"
MR_NOW=$((NOW + 3700)); export MR_NOW; main check
check check_nodev_logged_again "$(grep -c 'no SMS device' "$T/log_lines")" 2
awrld; echo "$((NOW - 10))" > "$MR_RUN/smsd-noreg"; main check; MR_NOW=$((NOW + 120)); export MR_NOW; echo "$((NOW + 100))" >> "$MR_RUN/smsd-noreg"; main check
check check_noreg_noop "$(grep -c 'not registered' "$T/log_lines")|$(ncalls)|$(mails)" "1|0|0"
# the alarm ladder: smsd healthy, an alarm every 60 s
alarms() { # alarms <from> <to>: one epoch per 60 s, appended
	_a=$1; while [ "$_a" -le "$2" ]; do echo "$_a" >> "$MR_RUN/smsd-alarms"; _a=$((_a + 60)); done
}
awrld; alarms $((NOW - 660)) $NOW; main check
check alarm_ladder_step1 "$(grep -c '^smstools3 restart' "$T/calls")|$(grep -c '^adb' "$T/calls")|$(cat "$MR_RUN/alarm-step")" "1|0|smsd $NOW"
awrld; alarms $((NOW - 540)) $NOW; main check
check alarm_streak_too_short "$(ncalls)|$(test -e "$MR_RUN/alarm-step" && echo step)" "0|"
awrld; alarms $((NOW - 660)) $NOW; main check; : > "$T/calls"
alarms $((NOW + 60)) $((NOW + 720)); MR_NOW=$((NOW + 720)); export MR_NOW; main check
check alarm_ladder_step2 "$(grep -c '^adb reboot' "$T/calls")|$(grep -c '^smstools3 restart' "$T/calls")|$(test -e "$MR_RUN/alarm-step" && echo step)|$(awk -F'\t' '{print $2"|"$3"|"$6}' "$MR_LOG")" "1|0||auto|sms-check|smsd gets no answer from the modem"
awrld; alarms $((NOW - 660)) $NOW; main check; : > "$T/calls"
alarms $((NOW + 60)) $((NOW + 720)); MR_NOW=$((NOW + 720)); export MR_NOW; : > "$T/ifstatus_out"; main check
check alarm_ladder_fibre_down "$(grep -c '^adb' "$T/calls")|$(grep -c '^smstools3 \(stop\|start\|restart\)' "$T/calls")" "0|0"
awrld; alarms $((NOW - 660)) $NOW; echo "smsd $((NOW - 100))" > "$MR_RUN/alarm-step"; MR_NOW=$((NOW + 240)); export MR_NOW; main check
check alarm_gap_resets "$(test -e "$MR_RUN/alarm-step" && echo step)|$(ncalls)" "|0"
awrld; alarms $((NOW - 1000)) $((NOW - 800)); alarms $((NOW - 300)) $NOW; main check
check alarm_streak_breaks_at_gap "$(ncalls)" 0
awrld; i=0; while [ $i -lt 600 ]; do echo $((NOW - 100000 + i)) >> "$MR_RUN/smsd-alarms"; i=$((i + 1)); done; alarms $((NOW - 60)) $NOW; main check
check alarm_trim_500 "$(wc -l < "$MR_RUN/smsd-alarms" | tr -d ' ')" 500

echo "== run dir and lock must not be symlinks"
awrld; rm "$T/w/proc/99999999/fd/5"; world_gsm '/dev/ttyUSB4 (deleted)'
mkdir "$T/w/target"; rm -rf "$MR_RUN"; ln -s "$T/w/target" "$MR_RUN"
main check; _rc=$?
check run_dir_symlink_refused "$_rc|$(ls -A "$T/w/target" | wc -l | tr -d ' ')|$(ncalls)|$(grep -c 'is a symlink' "$T/log_lines")" "0|0|0|1"
main auto lte-standby x >/dev/null; check run_dir_symlink_refused_auto "$?|$(ncalls)|$(ls -A "$T/w/target" | wc -l | tr -d ' ')" "2|0|0"
awrld; mkdir "$T/w/target"; ln -s "$T/w/target" "$MR_LOCK"
restart_modem manual manual x; _rc=$?
check lock_symlink_refused "$_rc|$(ncalls)|$(ls -A "$T/w/target" | wc -l | tr -d ' ')|$(grep -c 'is a symlink' "$T/log_lines")" "2|0|0|1"
awrld; main check; check run_dir_mode_700 "$(ls -ld "$MR_RUN" | cut -c1-10)" "drwx------"

echo "== usb hook"
# the hook is sourced in a subshell by /sbin/hotplug-call; MR_BIN records the call
printf '#!/bin/sh\necho "mrbin $*" >> "$T/calls"\n' > "$T/bin/mrrec"; chmod +x "$T/bin/mrrec"
runhook() { # runhook <ACTION> <DEVTYPE> <PRODUCT> [MR_BIN]
	( ACTION=$1 DEVTYPE=$2 PRODUCT=$3 MR_BIN=${4:-$T/bin/mrrec}; . "$HERE/usb-hook" )
}
hookcalls() { grep -c '^mrbin' "$T/calls"; }
awrld; runhook remove usb_device 9999/1/1; check hook_other_product "$(hookcalls)" 0
awrld; runhook add usb_interface 1782/4055/100; check hook_add_interface_ignored "$(hookcalls)" 0
awrld; runhook remove usb_interface 1782/4055/100; check hook_remove_interface_fires "$(grep '^mrbin' "$T/calls")" "mrbin usb-remove"
awrld; runhook remove usb_device 1782/4055/100; check hook_remove_device_fires "$(grep '^mrbin' "$T/calls")" "mrbin usb-remove"
awrld; runhook add usb_device 1782/4055/100; _i=0
while [ "$(hookcalls)" = 0 ] && [ $_i -lt 5 ]; do sleep 1; _i=$((_i + 1)); done
check hook_add_device_fires "$(grep '^mrbin' "$T/calls")" "mrbin usb-add"
awrld; runhook change usb_device 1782/4055/100; check hook_other_action "$(hookcalls)" 0
awrld; runhook remove usb_device 1782/4055/100 "sh $T/bin/mr"
check hook_remove_runs_real "$(callsum '^smstools3 stop')" "smstools3 stop,"

awrld; main usb-remove; check remove_stops_smsd_and_marks "$(callsum '^smstools3 stop')|$(test -e "$MR_RUN/smsd-stopped" && echo marker)" "smstools3 stop,|marker"
awrld; main usb-remove; check remove_unplanned_recorded "$(cat "$MR_RUN/unplanned")" "$NOW call=no"
awrld; : > "$MR_CALLFLAG"; main usb-remove; check remove_unplanned_call_yes "$(cat "$MR_RUN/unplanned")" "$NOW call=yes"
awrld; mkdir "$MR_LOCK"; age_of "$MR_LOCK" 5; rm -f "$T/pidof_out"; main usb-remove   # the restart routine has already stopped smsd
check remove_during_restart_not_unplanned "$(test -e "$MR_RUN/unplanned" && echo file)|$(callsum '^smstools3 stop')" "|"
awrld; rm -f "$T/smsd_enabled"; main usb-remove
check smsd_disabled_remove "$(callsum '^smstools3 stop')|$(test -e "$MR_RUN/smsd-stopped" && echo marker)" "|"
awrld; main usb-remove; MR_NOW=$((NOW + 5)); export MR_NOW; main usb-remove
check remove_twice_idempotent "$(callsum '^smstools3 stop')|$(cat "$MR_RUN/unplanned")" "smstools3 stop,|$NOW call=no"
awrld; rm -rf "$MR_RUN"; ln -s "$T/w" "$MR_RUN"; main usb-remove; _rc=$?
check remove_symlink_run_dir "$_rc|$(callsum '^smstools3 stop')|$(grep -c 'is a symlink' "$T/log_lines")" "0||1"

awrld; mkdir -p "$MR_RUN"; : > "$MR_RUN/smsd-stopped"; rm -f "$T/pidof_out"; : > "$MR_LTE_MISSES"; main usb-add
check add_starts_smsd_when_marked "$(callsum '^smstools3 start')|$(test -e "$MR_RUN/smsd-stopped" && echo marker)|$(cat "$MR_RUN/returned")|$(test -e "$MR_LTE_MISSES" && echo misses)" "smstools3 start,||$NOW|"
awrld; main usb-add
check boot_add_no_marker "$(callsum '^smstools3 start')|$(test -e "$MR_RUN/unplanned" && echo file)|$(cat "$MR_RUN/returned")" "||$NOW"
awrld; mkdir -p "$MR_RUN"; : > "$MR_RUN/smsd-stopped"; main usb-add
check add_smsd_already_running "$(callsum '^smstools3 start')|$(test -e "$MR_RUN/smsd-stopped" && echo marker)" "|"
awrld; mkdir -p "$MR_RUN"; : > "$MR_RUN/smsd-stopped"; rm -f "$T/pidof_out" "$T/smsd_enabled"; main usb-add
check add_smsd_disabled "$(callsum '^smstools3 start')|$(test -e "$MR_RUN/smsd-stopped" && echo marker)" "|"
awrld; mkdir -p "$MR_RUN"; : > "$MR_RUN/smsd-stopped"; rm -f "$T/pidof_out"; rm -rf "$T/w/sys/class/tty/ttyUSB2"
_n=0; port_tick() { _n=$((_n + 1)); [ "$_n" -ne 3 ] || add_iface 1-1 0a ttyUSB2; }
MR_TEST_TICK=port_tick; main usb-add
check add_waits_for_ports "$_n|$(callsum '^smstools3 start')|$(test -e "$MR_RUN/smsd-stopped" && echo marker)" "3|smstools3 start,|"
awrld; mkdir -p "$MR_RUN"; : > "$MR_RUN/smsd-stopped"; rm -f "$T/pidof_out"; rm -rf "$T/w/sys/class/tty/ttyUSB2"; mkdir "$MR_LOCK"
_n=0; count_tick() { _n=$((_n + 1)); }; MR_TEST_TICK=count_tick
_m=$(date -r "$MR_LOCK" +%s); main usb-add
check add_ports_never_ok "$_n|$(callsum '^smstools3 start')|$(test -e "$MR_RUN/smsd-stopped" && echo marker)|$(grep -c 'ports not ready' "$T/log_lines")|$([ "$(date -r "$MR_LOCK" +%s)" = "$_m" ] && echo lock-untouched)" "60||marker|1|lock-untouched"
awrld; rm -rf "$MR_RUN"; ln -s "$T/w" "$MR_RUN"; main usb-add
check add_symlink_run_dir "$(test -e "$T/w/returned" && echo wrote)|$(grep -c 'is a symlink' "$T/log_lines")" "|1"

echo "== fix wave: settings, ages, refusals, trims"
# I1: one auto_on rule for status and for the gate
for vv in 1 on yes true enabled; do world; echo "modemrecovery.main.auto=$vv" > "$T/uci"; truth "auto_on_$vv" yes auto_on; done
for vv in 0 off no false disabled garbage ""; do world; echo "modemrecovery.main.auto=$vv" > "$T/uci"; truth "auto_on_off_[$vv]" no auto_on; done
world; truth auto_on_unset_is_on yes auto_on
for vv in off no false; do
	awrld; echo "modemrecovery.main.auto=$vv" > "$T/uci"
	check "auto_$vv: status says off" "$(main status | grep -c '^Automatic restarts: off$')" 1
	main auto lte-standby wedged >/dev/null; check "auto_$vv: gate refuses" "$?|$(grep -c '^adb' "$T/calls")" "4|0"
done
awrld; echo 'modemrecovery.main.auto=yes' > "$T/uci"; check auto_yes_status_on "$(main status | grep -c '^Automatic restarts: on$')" 1
# I2: numeric settings fail safe
cn() { echo "modemrecovery.main.$1=$2" > "$T/uci"; cfg_num "$1" "$3" "$4"; }
world
check cfg_num_valid "$(cn min_gap 5 30 1)" 5
check cfg_num_garbage "$(cn min_gap abc 30 1)" 30
check cfg_num_zero_below_min "$(cn min_gap 0 30 1)" 30
check cfg_num_one_below_min2 "$(cn lte_dead_checks 1 12 2)" 12
check cfg_num_two_ok "$(cn lte_dead_checks 2 12 2)" 2
check cfg_num_negative "$(cn min_gap -3 30 1)" 30
check cfg_num_empty "$(cn min_gap '' 30 1)" 30
check cfg_num_leading_zero "$(cn min_gap 08 30 1)" 30
check cfg_num_too_long "$(cn min_gap 12345678901234567890 30 1)" 30
check cfg_num_zero_legal "$(cn daily_cap 0 3 0)" 0
check cfg_num_unset "$(rm -f "$T/uci"; : > "$T/uci"; cfg_num min_gap 30 1)" 30
NOW=1000000
awrld; seed $((NOW - 600)) auto; echo 'modemrecovery.main.min_gap=0' > "$T/uci"; main auto x y >/dev/null
check min_gap_zero_keeps_default "$?|$(grep -c '^adb' "$T/calls")" "4|0"
awrld; seed $((NOW - 600)) auto; echo 'modemrecovery.main.min_gap=abc' > "$T/uci"; main auto x y >/dev/null
check min_gap_garbage_keeps_default "$?|$(grep -c '^adb' "$T/calls")" "4|0"
awrld; echo 'modemrecovery.main.daily_cap=0' > "$T/uci"; main auto x y >/dev/null
check daily_cap_zero_blocks "$?|$(grep -c '^adb' "$T/calls")" "4|0"
awrld; echo 'modemrecovery.main.daily_cap=junk' > "$T/uci"; main status | grep -q 'in the last 24 h: 0 of 3$'; check daily_cap_garbage_shows_default "$?" 0
for vv in 0 abc; do
	awrld; echo "modemrecovery.main.smsd_alarm_min=$vv" > "$T/uci"; alarms $((NOW - 120)) $NOW; main check
	check "smsd_alarm_min=$vv keeps default" "$(ncalls)|$(test -e "$MR_RUN/alarm-step" && echo step)" "0|"
done
awrld; echo 'modemrecovery.main.smsd_alarm_min=3' > "$T/uci"; alarms $((NOW - 240)) $NOW; main check
check smsd_alarm_min_valid_value "$(grep -c '^smstools3 restart' "$T/calls")" 1

# M1: one age rule
world; mkdir "$MR_LOCK"; age_of "$MR_LOCK" -700; truth lock_future_700_not_fresh no lock_fresh
world; mkdir "$MR_LOCK"; age_of "$MR_LOCK" -100; truth lock_future_100_still_fresh yes lock_fresh
world; mkdir "$MR_LOCK"; age_of "$MR_LOCK" -600; truth lock_future_600_not_fresh no lock_fresh
awrld; echo "$((NOW + 1000))" > "$MR_RUN/smsd-noreg"; check noreg_future_not_noreg "$(smsd_state)" ok
awrld; echo "$((NOW + 100))" > "$MR_RUN/smsd-noreg"; check noreg_future_100_counts "$(smsd_state)" noreg
awrld; echo "$((NOW - 100))" > "$MR_RUN/smsd-noreg"; check noreg_past_counts "$(smsd_state)" noreg
awrld; echo "$((NOW - 400))" > "$MR_RUN/smsd-noreg"; check noreg_old_not_noreg "$(smsd_state)" ok

# M2: refusal lines logged once an hour per reason
awrld; echo 'modemrecovery.main.auto=0' > "$T/uci"; main auto a x >/dev/null; main auto a x >/dev/null; MR_NOW=$((NOW + 100)); main auto a x >/dev/null
check auto_refusal_logged_hourly "$(grep -c 'automatic restart not done (disabled)' "$T/log_lines")" 1
MR_NOW=$((NOW + 3700)); main auto a x >/dev/null
check auto_refusal_logged_again_after_hour "$(grep -c 'automatic restart not done (disabled)' "$T/log_lines")" 2
awrld; seed $((NOW - 3600)) auto; seed $((NOW - 7200)) auto; seed $((NOW - 10000)) auto; main auto a x >/dev/null; main auto a x >/dev/null
check auto_cap_refusal_logged_once "$(grep -c 'automatic restart not done (cap)' "$T/log_lines")" 1
awrld; seed $((NOW - 600)) auto; main auto a x >/dev/null; echo 'modemrecovery.main.auto=0' > "$T/uci"; main auto a x >/dev/null
check auto_refusal_keyed_by_reason "$(grep -c 'not done (gap)' "$T/log_lines")|$(grep -c 'not done (disabled)' "$T/log_lines")" "1|1"

# I4: both run files are trimmed to 500 lines at every check, even when nothing else happens
awrld; rm -rf "$T/w/sys"; i=0; while [ $i -lt 600 ]; do echo $((NOW - 100000 + i)) >> "$MR_RUN/smsd-noreg"; echo $((NOW - 100000 + i)) >> "$MR_RUN/smsd-alarms"; i=$((i + 1)); done
main check
check check_trims_both_files "$(wc -l < "$MR_RUN/smsd-noreg" | tr -d ' ')|$(wc -l < "$MR_RUN/smsd-alarms" | tr -d ' ')|$(tail -n 1 "$MR_RUN/smsd-noreg")" "500|500|$((NOW - 100000 + 599))"
awrld; rm -rf "$T/w/sys"; mkdir "$MR_LOCK"; i=0; while [ $i -lt 600 ]; do echo $i >> "$MR_RUN/smsd-noreg"; i=$((i + 1)); done; main check
check check_trims_with_fresh_lock "$(wc -l < "$MR_RUN/smsd-noreg" | tr -d ' ')" 500

# M3: a manual restart must not recreate the log folder
awrld; MR_LOG=$T/w/nolog/restarts.log; export MR_LOG
restart_modem manual manual x; _rc=$?
check restart_does_not_create_log_dir "$_rc|$(test -d "$T/w/nolog" && echo created)|$(grep -c "can't write $T/w/nolog/restarts.log" "$T/log_lines")" "0||1"

# M5: a leftover step from an earlier streak is not step 2
awrld; alarms $((NOW - 660)) $NOW; echo "smsd $((NOW - 5000))" > "$MR_RUN/alarm-step"; main check
check alarm_stale_step_is_step1 "$(grep -c '^smstools3 restart' "$T/calls")|$(grep -c '^adb' "$T/calls")|$(cat "$MR_RUN/alarm-step")" "1|0|smsd $NOW"
awrld; alarms $((NOW - 1400)) $((NOW - 800)); alarms $((NOW - 760)) $NOW; echo "smsd $((NOW - 700))" > "$MR_RUN/alarm-step"; main check
check alarm_step_inside_streak_is_step2 "$(grep -c '^adb reboot' "$T/calls")" 1

# I6: a manual restart outlives a dropped ssh session (HUP)
hup_tick() { sim_tick; [ -f "$T/hup_done" ] && return 0; : > "$T/hup_done"; sh -c 'echo $PPID > "$1"' sh "$T/hup.pid"; command kill -HUP "$(cat "$T/hup.pid")"; }
rworld; rm -f "$T/hup_done"; MR_TEST_TICK=hup_tick; export MR_TEST_TICK
( cmd_restart --reason hup ) >/dev/null; _rc=$?
check manual_restart_survives_hup "$_rc|$(mails)|$(wc -l < "$MR_LOG" | tr -d ' ')|$(test -e "$MR_LOCK" && echo lock)" "0|1|1|"
rworld; rm -f "$T/hup_done"; MR_TEST_TICK=hup_tick; export MR_TEST_TICK
( restart_modem auto sms-check x ) >/dev/null; _rc=$?
check auto_restart_still_dies_on_hup "$_rc|$(test -e "$MR_LOCK" && echo lock)" "1|"

# T6: the hook's stop never touches the restart lock; the routine's own stop does
backdate() { touch -d "$(date -d "@$(( $(date +%s) - 1000 ))" '+%Y-%m-%d %H:%M:%S')" "$1"; }
awrld; : > "$T/slow_stop"; mkdir "$MR_LOCK"; backdate "$MR_LOCK"; _m=$(date -r "$MR_LOCK" +%s); main usb-remove
check hook_stop_waits_without_touching_lock "$([ "$(date -r "$MR_LOCK" +%s)" = "$_m" ] && echo untouched)|$(callsum '^smstools3 stop')" "untouched|smstools3 stop,"
age_tick() { sim_tick; [ ! -d "$MR_LOCK" ] || { echo $(( $(date +%s) - $(date -r "$MR_LOCK" +%s) )) >> "$T/ages"; backdate "$MR_LOCK"; }; }
rworld; : > "$T/slow_stop"; rm -f "$T/ages"; MR_TEST_TICK=age_tick; export MR_TEST_TICK
restart_modem manual manual x
check restart_ticks_refresh_lock "$(sort -n "$T/ages" | tail -n 1 | awk '{ print ($1 < 10) ? "fresh" : "stale" }')|$(wc -l < "$T/ages" | tr -d ' ' | awk '{ print ($1 > 5) ? "many" : "few" }')" "fresh|many"

echo "== APN rejoin (network.wwan.apn vs what the network assigned)"
# pworld <assigned>: a healthy modem that came back 200 s ago, fibre and LTE up
pworld() {
	awrld; world_gsm; : > "$T/smsd_enabled"; echo 'network.wwan.apn=carrierapn' >> "$T/uci"
	stub ifstatus 'grep -qx "$1" "$T/down" 2>/dev/null || printf "\"up\": true,\n\"l3_device\": \"usb0\",\n"'
	: > "$T/down"; mkdir -p "$MR_RUN"; echo $(( $(now) - 200 )) > "$MR_RUN/returned"; assigned "$1"
}
assigned() { printf '+CGCONTRDP: 1,5,%s,10.0.0.2\r\n' "$1" > "$T/apn_out"; }
asked() { grep -c '^at APN?$' "$T/calls"; }
rejoined() { grep -c '^at AT+SPREATTACH$' "$T/calls"; }
dialled() { grep -c '^ifup wwan$' "$T/calls"; }
lockst() { [ -d "$MR_LOCK" ] && echo locked || echo free; }
later() { MR_NOW=$((MR_NOW + $1)); export MR_NOW; }
P=prepaidapn.MNC092.MCC001.GPRS
pworld $P; main check
check apn_wrong_rejoins_and_dials "$(asked)|$(rejoined)|$(dialled)|$(lockst)" "1|1|1|free"
check apn_rejoin_logged "$(grep -c 'assigned APN prepaidapn.*carrierapn' "$T/log_lines")" 1
later 3600; main check; main check
check apn_one_rejoin_per_return "$(asked)|$(rejoined)" "1|1"
echo $(( $(now) - 130 )) > "$MR_RUN/returned"; main check
check apn_rejoins_after_next_return "$(rejoined)" 2
later 900; echo $(( $(now) - 130 )) > "$MR_RUN/returned"; main check
check apn_waits_half_an_hour_between_rejoins "$(rejoined)" 2
later 1000; main check; check apn_then_rejoins "$(rejoined)" 3
pworld CarrierAPN.MNC092.MCC001.GPRS; main check; main check
check apn_right_leaves_it_alone "$(asked)|$(rejoined)|$(dialled)|$(lockst)" "1|0|0|free"
pworld carrierapn2.MNC092.MCC001.GPRS; main check; check apn_prefix_is_not_a_match "$(rejoined)" 1
pworld x; : > "$T/apn_out"; main check; main check; main check; main check; main check
check apn_unreadable_three_tries "$(asked)|$(rejoined)|$(dialled)|$(lockst)" "3|0|0|free"
pworld x; : > "$T/apn_out"; main check; assigned $P; main check
check apn_second_try_can_work "$(asked)|$(rejoined)" "2|1"
pworld $P; : > "$T/at_refused"; main check; main check
check apn_refused_rejoin_no_dial "$(rejoined)|$(dialled)|$(grep -c 'refused to join' "$T/log_lines")|$(lockst)" "1|0|1|free"
pworld $P; : > "$T/uci"; main check; check apn_unset_asks_nothing "$(asked)" 0
pworld $P; rm -f "$MR_RUN/returned"; main check; check apn_no_return_asks_nothing "$(asked)" 0
pworld $P; echo garbage > "$MR_RUN/returned"; main check; check apn_garbage_return_asks_nothing "$(asked)" 0
pworld $P; echo $(( $(now) - 60 )) > "$MR_RUN/returned"; main check; check apn_waits_two_minutes "$(asked)" 0
pworld $P; echo $(( $(now) + 5000 )) > "$MR_RUN/returned"; main check; check apn_future_return_waits "$(asked)" 0
pworld $P; echo isp_internet_wan > "$T/down"; main check; check apn_not_while_the_fibre_is_down "$(asked)" 0
pworld $P; echo wwan > "$T/down"; main check; check apn_not_while_wwan_is_down "$(asked)" 0
pworld $P; echo wwan_4 > "$T/down"; main check; check apn_not_without_an_address "$(asked)" 0
pworld $P; echo 1 > "$MR_LTE_MISSES"; main check; check apn_not_while_lte_is_failing "$(asked)" 0
pworld $P; rm -f "$T/smsd_enabled"; main check; check apn_also_with_sms_off "$(smsd_state)|$(rejoined)" "off|1"
pworld $P; : > "$MR_CALLFLAG"; main check; check apn_never_during_a_call "$(asked)" 0
rm -f "$MR_CALLFLAG"; main check; check apn_runs_after_the_call "$(rejoined)" 1
pworld $P; echo ': > "$MR_CALLFLAG"' > "$T/apn_hook"; main check
check apn_call_before_the_rejoin_wins "$(asked)|$(rejoined)|$(dialled)|$(lockst)" "1|0|0|free"
pworld $P; echo ': > "$MR_CALLFLAG"' > "$T/gcom_hook"; main check
check apn_call_during_the_rejoin_is_not_cut "$(rejoined)|$(dialled)|$(lockst)" "1|0|free"
pworld $P; mkdir "$MR_LOCK"; ( unset MR_NOW; apn_rejoin_body carrierapn 1 0 )
check apn_stands_back_from_a_restart "$(asked)|$(lockst)" "0|locked"
backdate "$MR_LOCK"; ( unset MR_NOW; apn_rejoin_body carrierapn 1 0 )
check apn_takes_over_a_dead_lock "$(asked)|$(lockst)" "1|free"
pworld $P; echo 'sleep 2' > "$T/apn_hook"
( apn_rejoin_body carrierapn 1 0 ) & _p=$!
sleep 1; _l=$(lockst); command kill -TERM "$_p"; wait "$_p" 2>/dev/null
check apn_killed_midway_frees_the_lock "$_l|$(rejoined)|$(lockst)" "locked|0|free"

echo "== last-result"
BOOT=11111111-2222-3333-4444-555555555555
lr() { cat "$MR_RUN/last-result" 2>/dev/null; }
lrv() { sed -n "s/^$1=//p" "$MR_RUN/last-result" 2>/dev/null; }
# the router's running time moves on during the restart: up= is the time at the end
up_tick() { sim_tick; echo "812.93 1300.00" > "$MR_PROC/uptime"; }
rworld; MR_TEST_TICK=up_tick; restart_modem manual manual x
check result_ok "$(lr)" "up=812
boot=$BOOT
kind=manual
who=manual
res=ok
lte=ok (ping 42 ms)
sms=ok"
check result_ok_mode "$(ls -l "$MR_RUN/last-result" 2>/dev/null | cut -c1-10)" "-rw-------"
check result_ok_no_temp "$(ls -A "$MR_RUN" | grep -c '^\.last-result')" 0
rworld; restart_modem auto 'sms 0700000001' x
check result_auto_masked "$(lrv kind)|$(lrv who)" "auto|sms ******001"
rworld; : > "$T/ping_fail"; restart_modem manual manual x
check result_lte_not_back "$(lrv res)|$(lrv lte)|$(lrv sms)" "ok|not back|ok"
rworld; : > "$T/smsd_dead"; restart_modem manual manual x
check result_sms_not_back "$(lrv res)|$(lrv lte)|$(lrv sms)" "ok|ok (ping 42 ms)|not back"
rworld; : > "$T/no_return"; restart_modem manual manual x
check result_failed_back "$(lrv res)|$(lrv lte)|$(lrv sms)" "failed:back|not checked|not checked"
# the reader may look as soon as the mail is out: written by then, with the lock still held
rworld; printf '#!/bin/sh\n[ -f "$MR_RUN/last-result" ] && [ -d "$MR_LOCK" ] && echo ready >> "$T/at_mail"\n' > "$MR_NOTIFY"; rm -f "$T/at_mail"
restart_modem manual manual x
check result_before_mail "$(cat "$T/at_mail" 2>/dev/null)" ready
# a refused or deferred restart leaves the older file as it was
old_result() { mkdir -p "$MR_RUN"; echo old > "$MR_RUN/last-result"; }
rworld; old_result; rm -rf "$T/w/sys"; restart_modem manual manual x; _a="$?:$(lr)"
rworld; old_result; mkdir "$MR_LOCK"; restart_modem manual manual x; _b="$?:$(lr)"
rworld; old_result; : > "$MR_CALLFLAG"; restart_modem manual manual x; _c="$?:$(lr)"
rworld; old_result; : > "$T/call_on_uptime"; restart_modem manual manual x; _d="$?:$(lr)"
rworld; old_result; echo shellonly > "$T/adb_mode"; : > "$T/call_on_reboot"; restart_modem manual manual x; _e="$?:$(lr)"
check result_not_written_when_refused "$_a|$_b|$_c|$_d|$_e" "2:old|2:old|3:old|3:old|3:old"
# a failed write is logged and changes nothing else
gone_tick() { sim_tick; rm -rf "$MR_RUN"; }
rworld; MR_TEST_TICK=gone_tick; _o=$(restart_modem manual manual x 2>&1); _rc=$?
check result_write_fails "$_rc|$_o|$(mails)|$(grep -c "can't write $MR_RUN/last-result" "$T/log_lines")" "0||1|1"
rworld; old_result; rm "$MR_PROC/sys/kernel/random/boot_id"; _o=$(restart_modem manual manual x 2>&1); _rc=$?
check result_no_boot_id "$_rc|$_o|$(lr)|$(mails)|$(grep -c "can't write $MR_RUN/last-result" "$T/log_lines")" "0||old|1|1"

echo "== lint"
_bad=$(grep -v '^[[:space:]]*#' "$HERE/modem-restart" | grep -nE '(^|[^A-Za-z_-])(stat|timeout|usleep|stty|install|od|pkill)[[:space:]]|\[\[[[:space:]]')
check lint_no_forbidden_commands "$_bad" ""

_bad=$(grep -v '^[[:space:]]*#' "$HERE/modem-restart" "$HERE/test.sh" | grep -E 'sleep[[:space:]]+[0-9]*\.[0-9]|_TICK=[0-9]*\.[0-9]' | grep -v '_bad=')
check lint_no_fractional_sleep "$_bad" ""

# R28: any call that reached a poison script was a stub missing from this suite
if [ -s "$T/unstubbed" ]; then t_fail=$((t_fail + 1)); echo "  FAIL  unstubbed calls reached the poison scripts:"; sed 's/^/    /' "$T/unstubbed"; fi

echo
echo "$t_pass passed, $t_fail failed"
[ "$t_fail" = 0 ]
