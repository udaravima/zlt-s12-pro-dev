#!/bin/sh
# PC test for install.sh. Every path is under ROOT=$T/root; init scripts are stubs
# that only record their calls. Run: busybox sh test-install.sh
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/mrinst.XXXXXX)
trap 'rm -rf "$T"' EXIT
export T
t_pass=0 t_fail=0
check() { if [ "$2" = "$3" ]; then t_pass=$((t_pass + 1)); echo "  pass  $1"; else t_fail=$((t_fail + 1)); echo "  FAIL  $1: got '$2', want '$3'"; fi; }
ROOT=$T/root; export ROOT
SRC=$T/src
BB="busybox sh"

fresh() {	# an empty router with an old crontab, sysupgrade.conf, cron and ModemManager init stubs
	rm -rf "$T/root" "$T/src" "$T/calls" "$T/mm_enabled" "$T/mm_running" "$T/mr_status" "$T/mr_state" "$T/testsh_rc" "$T/testsh_out"
	mkdir -p "$T/root/etc/init.d" "$T/root/etc/crontabs" "$T/root/usr/sbin" "$T/root/root/backups" "$T/src"
	echo '0 3 * * * /bin/other' > "$ROOT/etc/crontabs/root"
	echo '/etc/foo' > "$ROOT/etc/sysupgrade.conf"
	: > "$T/calls"
	printf '#!/bin/sh\necho "cron $*" >> "$T/calls"\n' > "$ROOT/etc/init.d/cron"
	cat > "$ROOT/etc/init.d/modemmanager" <<'MEOF'
#!/bin/sh
echo "modemmanager $*" >> "$T/calls"
case $1 in
enabled) [ -f "$T/mm_enabled" ]; exit $? ;;
running) [ -f "$T/mm_running" ]; exit $? ;;
stop) rm -f "$T/mm_running" ;;
disable) rm -f "$T/mm_enabled" ;;
enable) : > "$T/mm_enabled" ;;
start) : > "$T/mm_running" ;;
esac
exit 0
MEOF
	chmod +x "$ROOT/etc/init.d/cron" "$ROOT/etc/init.d/modemmanager"
	cp "$HERE/install.sh" "$HERE/modem-restart" "$HERE/usb-hook" "$SRC/" 2>/dev/null
	printf '#!/bin/sh\necho "  fake suite"\ncat "$T/testsh_out" 2>/dev/null\nexit "$(cat "$T/testsh_rc" 2>/dev/null || echo 0)"\n' > "$SRC/test.sh"
}
inst() { $BB "$SRC/install.sh" "$@"; }
mm_world() { : > "$T/mm_enabled"; : > "$T/mm_running"; }	# ModemManager as found on the router
calls() { grep -E "$1" "$T/calls" | tr '\n' ,; }

[ -f "$HERE/install.sh" ] || { echo "FAIL: install.sh missing"; echo "0 passed, 1 failed"; exit 1; }

echo "== apply"
fresh; mm_world; inst apply >/dev/null 2>&1; check apply_rc "$?" 0
check apply_modes "$(ls -l "$ROOT/usr/sbin/modem-restart" "$ROOT/etc/hotplug.d/usb/45-modem-recovery" | cut -c1-10 | tr '\n' ' ')" "-rwxr-xr-x -rwxr-xr-x "
check apply_files_are_the_sources "$(cmp "$HERE/modem-restart" "$ROOT/usr/sbin/modem-restart" && cmp "$HERE/usb-hook" "$ROOT/etc/hotplug.d/usb/45-modem-recovery" && echo same)" same
check apply_srv_log "$(test -d "$ROOT/srv/log" && echo dir)" dir
check apply_config "$(cat "$ROOT/etc/config/modemrecovery")" "config modemrecovery 'main'
	option auto '1'
	option daily_cap '3'
	option min_gap '30'
	option lte_dead_checks '12'
	option smsd_alarm_min '10'"
check apply_cron "$(grep -cxF '* * * * * /usr/sbin/modem-restart check' "$ROOT/etc/crontabs/root")|$(grep -cxF '0 3 * * * /bin/other' "$ROOT/etc/crontabs/root")" "1|1"
check apply_cron_restarted "$(calls '^cron')" "cron restart,"
check apply_sysupgrade "$(cat "$ROOT/etc/sysupgrade.conf" | tr '\n' ' ')" "/etc/foo /usr/sbin/modem-restart /etc/hotplug.d/usb/45-modem-recovery /etc/config/modemrecovery "
_b=$(ls -d "$ROOT"/root/backups/modem-recovery-* | head -n 1)
check apply_backup_dir_name "$(basename "$_b" | grep -cE '^modem-recovery-[0-9]{8}-[0-9]{6}$')" 1
check apply_backup_cron_and_sysupgrade "$(cat "$_b/root" 2>/dev/null)|$(cat "$_b/sysupgrade.conf" 2>/dev/null)" "0 3 * * * /bin/other|/etc/foo"
check apply_backup_mm_enabled "$(test -f "$_b/modemmanager.enabled" && echo yes)" yes
check apply_mm_off "$(calls '^modemmanager (stop|disable)')" "modemmanager stop,modemmanager disable,"
check apply_nothing_in_tmp_but_ours "$(ls /tmp | grep -c '^modemrecovery')" 0

echo "== idempotent, config kept, backups of installed files"
fresh; mm_world; inst apply >/dev/null 2>&1
sed -i "s/daily_cap '3'/daily_cap '9'/" "$ROOT/etc/config/modemrecovery"; echo '# local' >> "$ROOT/usr/sbin/modem-restart"
inst apply >/dev/null 2>&1; check apply_twice_rc "$?" 0
check apply_idempotent_cron "$(grep -c 'modem-restart check' "$ROOT/etc/crontabs/root")" 1
check apply_idempotent_sysupgrade "$(grep -c modem-restart "$ROOT/etc/sysupgrade.conf")|$(grep -c 45-modem-recovery "$ROOT/etc/sysupgrade.conf")|$(grep -c 'config/modemrecovery' "$ROOT/etc/sysupgrade.conf")" "1|1|1"
check apply_idempotent_cron_restart_once "$(calls '^cron')" "cron restart,"
check apply_config_not_overwritten "$(grep -c "daily_cap '9'" "$ROOT/etc/config/modemrecovery")" 1
_b=$(ls -d "$ROOT"/root/backups/modem-recovery-* | tail -n 1)
check apply_backup_has_old_installed_files "$(tail -n 1 "$_b/modem-restart")|$(test -f "$_b/modemrecovery" && echo cfg)" "# local|cfg"
check apply_restores_source "$(cmp "$HERE/modem-restart" "$ROOT/usr/sbin/modem-restart" && echo same)" same

echo "== ModemManager"
fresh; inst apply >/dev/null 2>&1
check apply_mm_disabled_before_no_marker "$(ls "$ROOT"/root/backups/modem-recovery-*/modemmanager.enabled 2>/dev/null | wc -l | tr -d ' ')" 0
fresh; mkdir -p "$ROOT/root/backups/modem-recovery-20200101-000000"; : > "$ROOT/root/backups/modem-recovery-20200101-000000/modemmanager.enabled"
inst apply >/dev/null 2>&1; inst rollback >/dev/null 2>&1
check apply_again_keeps_enabled_marker "$(calls '^modemmanager (enable|start)$')" "modemmanager enable,modemmanager start,"
fresh; rm "$ROOT/etc/init.d/modemmanager"; inst apply >/dev/null 2>&1; check apply_mm_absent_rc "$?" 0
check apply_mm_absent_status "$(inst status 2>&1 | grep -c 'ModemManager: not installed')" 1
check apply_mm_absent_no_calls "$(calls modemmanager)" ""
fresh; mm_world; inst apply >/dev/null 2>&1
check status_mm_off "$(inst status 2>&1 | grep '^  ok  ModemManager')" "  ok  ModemManager: disabled, not running"
: > "$T/mm_running"; : > "$T/mm_enabled"
check status_mm_running_warns "$(inst status 2>&1 | grep -c '^  !   ModemManager: enabled, running')" 1

echo "== rollback"
fresh; mm_world; inst apply >/dev/null 2>&1; echo 'kept' > "$ROOT/srv/log/modem-restarts.log"; : > "$T/calls"
inst rollback >/dev/null 2>&1; check rollback_rc "$?" 0
check rollback_restores "$(test -e "$ROOT/usr/sbin/modem-restart" && echo bin)|$(test -e "$ROOT/etc/hotplug.d/usb/45-modem-recovery" && echo hook)|$(grep -c modem-restart "$ROOT/etc/crontabs/root")|$(grep -c 'bin/other' "$ROOT/etc/crontabs/root")" "||0|1"
check rollback_cron_restarted "$(calls '^cron')" "cron restart,"
check rollback_sysupgrade "$(cat "$ROOT/etc/sysupgrade.conf")" "/etc/foo"
check rollback_mm_back "$(calls '^modemmanager (enable|start)$')" "modemmanager enable,modemmanager start,"
check rollback_keeps_config_and_log "$(test -f "$ROOT/etc/config/modemrecovery" && echo cfg)|$(cat "$ROOT/srv/log/modem-restarts.log")" "cfg|kept"
fresh; inst apply >/dev/null 2>&1; : > "$T/calls"; inst rollback >/dev/null 2>&1
check rollback_mm_not_touched_when_off_before "$(calls modemmanager)" ""
fresh; inst rollback >/dev/null 2>&1; check rollback_never_applied_rc "$?" 0

echo "== installed files are replaced, not overwritten (I5)"
fresh; mm_world; inst apply >/dev/null 2>&1
_i1=$(ls -i "$ROOT/usr/sbin/modem-restart" "$ROOT/etc/hotplug.d/usb/45-modem-recovery" | awk '{print $1}' | tr '\n' ' ')
inst apply >/dev/null 2>&1; check apply_again_rc "$?" 0
_i2=$(ls -i "$ROOT/usr/sbin/modem-restart" "$ROOT/etc/hotplug.d/usb/45-modem-recovery" | awk '{print $1}' | tr '\n' ' ')
check apply_replaces_inodes "$([ "$_i1" != "$_i2" ] && echo changed)" changed
check apply_leaves_no_new_files "$(ls "$ROOT/usr/sbin" "$ROOT/etc/hotplug.d/usb" | grep -c '\.new$')" 0
check apply_modes_after_replace "$(ls -l "$ROOT/usr/sbin/modem-restart" "$ROOT/etc/hotplug.d/usb/45-modem-recovery" | cut -c1-10 | tr '\n' ' ')" "-rwxr-xr-x -rwxr-xr-x "

echo "== status and selftest"
fresh; mm_world; inst apply >/dev/null 2>&1
printf 'Modem: present\nPorts: ttyUSB0=08 (map ok)\nSMS: ok\n' > "$T/mr_status"
cat > "$ROOT/usr/sbin/modem-restart" <<'FEOF'
#!/bin/sh
case $1 in status) cat "$T/mr_status" ;; smsd-state) cat "$T/mr_state" ;; esac
FEOF
echo ok > "$T/mr_state"
cp "$ROOT/usr/sbin/modem-restart" "$SRC/modem-restart"	# selftest compares the installed tool with the source
st=$(inst status 2>&1)
check status_says_house_notify_missing "$(echo "$st" | grep -c 'the house-notify installer (not published)')" 1
check status_says_lte_standby_missing "$(echo "$st" | grep -c 'scripts/router_lte_failover.sh')" 1
check status_shows_modem_restart_status "$(echo "$st" | grep -c '^  *Modem: present')" 1
check status_rc "$?" 0
inst selftest >/dev/null 2>&1; check selftest_fails_without_other_installers "$?" 1
printf '#!/bin/sh\n( "$LS_MR" auto lte-standby "x" )\n' > "$ROOT/usr/sbin/lte-standby"
: > "$T/mm_running"; rm -f "$T/mm_enabled"
# house-notify only sends the mails: without it everything else must still pass
rm -f "$T/mm_running"
_o=$(inst selftest 2>&1); check selftest_without_mailer_ok "$?|$(echo "$_o" | grep -c '^  skip  house-notify')" "0|1"
_o=$(inst status 2>&1); check status_without_mailer_is_a_note "$(echo "$_o" | grep -c '^  !   ')|$(echo "$_o" | grep -c "house-notify isn't installed, so no mails are sent")|$(echo "$_o" | tail -n 1)" "0|1|OK"
printf '#!/bin/sh\n: an older one\n' > "$ROOT/usr/sbin/house-notify"
inst selftest >/dev/null 2>&1; check selftest_fails_with_an_old_mailer "$?" 1
check status_warns_about_an_old_mailer "$(inst status 2>&1 | grep -c '^  !   house-notify lacks the SMS watch')" 1
printf '#!/bin/sh\nobserve sms "$sm"\n' > "$ROOT/usr/sbin/house-notify"
: > "$T/mm_running"
inst selftest >/dev/null 2>&1; check selftest_fails_when_mm_running "$?" 1
rm -f "$T/mm_running"
inst selftest >/dev/null 2>&1; check selftest_all_good_rc "$?" 0
echo '# changed' >> "$SRC/modem-restart"
_o=$(inst selftest 2>&1); check selftest_fails_when_installed_differs "$?|$(echo "$_o" | grep -c 'FAIL  installed modem-restart is the one next to install.sh')" "1|1"
cp "$ROOT/usr/sbin/modem-restart" "$SRC/modem-restart"
echo "ABORT: boom" > "$T/testsh_out"; echo 1 > "$T/testsh_rc"
_o=$(inst selftest 2>&1); check selftest_shows_abort_lines "$(echo "$_o" | grep -c '^  ABORT: boom$')" 1
rm -f "$T/testsh_out" "$T/testsh_rc"
check status_other_installers_ok "$(inst status 2>&1 | grep -c '^  !   ')" 0
echo 1 > "$T/testsh_rc"; inst selftest >/dev/null 2>&1; check selftest_fails_when_suite_fails "$?" 1; rm -f "$T/testsh_rc"
printf 'Modem: absent\nPorts: x (map WRONG)\nSMS: absent\n' > "$T/mr_status"; echo absent > "$T/mr_state"
inst selftest >/dev/null 2>&1; check selftest_fails_when_modem_absent "$?" 1
printf 'Modem: present\nPorts: x (map WRONG)\nSMS: renumbered\n' > "$T/mr_status"; echo renumbered > "$T/mr_state"
check selftest_names_bad_map "$(inst selftest 2>&1 | grep -c 'FAIL  port map')" 1
printf 'Modem: present\nPorts: x (map ok)\nSMS: ok\n' > "$T/mr_status"; echo ok > "$T/mr_state"
rm "$ROOT/etc/hotplug.d/usb/45-modem-recovery"; inst selftest >/dev/null 2>&1; check selftest_fails_without_hook "$?" 1
fresh; inst selftest >/dev/null 2>&1; check selftest_not_installed "$?" 1

echo "== fail closed"
fresh; mm_world; printf '0 3 * * * /bin/other' > "$ROOT/etc/crontabs/root"; printf '/etc/foo' > "$ROOT/etc/sysupgrade.conf"
inst apply >/dev/null 2>&1; check nonl_apply_rc "$?" 0
check nonl_apply_cron "$(cat "$ROOT/etc/crontabs/root" | tr '\n' '|')" "0 3 * * * /bin/other|* * * * * /usr/sbin/modem-restart check|"
check nonl_apply_sysupgrade "$(cat "$ROOT/etc/sysupgrade.conf" | tr '\n' '|')" "/etc/foo|/usr/sbin/modem-restart|/etc/hotplug.d/usb/45-modem-recovery|/etc/config/modemrecovery|"
inst rollback >/dev/null 2>&1
check nonl_rollback_gives_back_originals "$(cat "$ROOT/etc/crontabs/root" | tr '\n' '|')$(cat "$ROOT/etc/sysupgrade.conf" | tr '\n' '|')" "0 3 * * * /bin/other|/etc/foo|"
fresh; : > "$ROOT/etc/crontabs/root"; : > "$ROOT/etc/sysupgrade.conf"; inst apply >/dev/null 2>&1
check empty_files_no_blank_line "$(head -n 1 "$ROOT/etc/crontabs/root")|$(head -n 1 "$ROOT/etc/sysupgrade.conf")" "* * * * * /usr/sbin/modem-restart check|/usr/sbin/modem-restart"

fresh; mm_world; rm -rf "$ROOT/root/backups"; : > "$ROOT/root/backups"
inst apply >/dev/null 2>&1; check backup_fails_apply_rc_nonzero "$([ $? -ne 0 ] && echo nonzero)" nonzero
check backup_fails_nothing_touched "$(cat "$ROOT/etc/crontabs/root")|$(calls .)|$(test -e "$ROOT/usr/sbin/modem-restart" && echo bin)" "0 3 * * * /bin/other||"
fresh; mm_world; rm "$SRC/usb-hook"; inst apply >/dev/null 2>&1; check apply_missing_source_rc_nonzero "$([ $? -ne 0 ] && echo nonzero)" nonzero
fresh; mm_world; inst apply >/dev/null 2>&1; cp "$ROOT/etc/crontabs/root" "$T/cron.before"; : > "$T/calls"
mkdir "$ROOT/etc/crontabs/root.new"
inst rollback >/dev/null 2>&1; _rc=$?
check rollback_temp_unwritable_rc "$([ $_rc -ne 0 ] && echo nonzero)" nonzero
check rollback_temp_unwritable_crontab_intact "$(cmp "$T/cron.before" "$ROOT/etc/crontabs/root" && echo same)|$(calls modemmanager)" "same|"
check rollback_nothing_removed_after_failure "$(test -e "$ROOT/usr/sbin/modem-restart" && echo bin)" bin
fresh; mm_world; inst apply >/dev/null 2>&1; check apply_rc_ignores_other_installer_warnings "$?" 0

echo "== test.sh refuses to run when mktemp fails (R28)"
# /bin/sh, not busybox: on the PC busybox prefers its own mktemp applet over PATH (the router follows PATH)
mkdir -p "$T/fakebin"; printf '#!/bin/sh\nexit 1\n' > "$T/fakebin/mktemp"; chmod +x "$T/fakebin/mktemp"
_o=$(PATH="$T/fakebin:$PATH" /bin/sh "$HERE/test.sh" 2>&1); _rc=$?
check mktemp_fails_suite_aborts "$_rc|$(echo "$_o" | grep -c 'ABORT: mktemp failed')|$(echo "$_o" | grep -c 'pass  ')" "1|1|0"
check mktemp_fails_nothing_written "$(test -e /w -o -e /calls -o -e /init -o -e /stubfuncs.sh && echo wrote)" ""

echo
echo "$t_pass passed, $t_fail failed"
[ "$t_fail" = 0 ]
