#!/bin/sh
# Runs ON THE ROUTER (OpenWrt 25.x, BusyBox ash), from a copy of this folder.
#
# Modem recovery (doc 23): a safe modem restart, a per-minute repair check, and
# the USB hook that keeps smsd's port name stable. Turns ModemManager off,
# because it would share smsd's tty (ttyUSB4).
#
#   status    what's installed and set up (read-only; default)
#   apply     install or update; backs up what it changes first
#   selftest  run the hermetic test suite here, then read-only live checks
#   rollback  remove the code, hook and cron line; keeps the settings and the log
#
#   /usr/bin/scp -O -r scripts/modemrecovery root@<router>:/root/
#   /usr/bin/ssh root@<router> 'sh /root/modemrecovery/install.sh apply'
#
# The whole fix needs three installers; status and selftest check the other two:
#   the house-notify installer (not published)   house-notify's SMS watch
#   scripts/router_lte_failover.sh      lte-standby's hand-over to modem-restart
#
# Where things go (every path is prefixed with $ROOT, empty on the router):
#   /usr/sbin/modem-restart                  the tool (cron check, hook, manual use)
#   /etc/hotplug.d/usb/45-modem-recovery     the USB hook (sourced by hotplug-call)
#   /etc/config/modemrecovery                settings (created once, never overwritten)
#   cron: * * * * * /usr/sbin/modem-restart check
#   /srv/log/modem-restarts.log              the restart log (kept on rollback)
#   /root/backups/modem-recovery-<time>/     what apply changed

set -u
ROOT=${ROOT:-}
SRC=$(cd "$(dirname "$0")" && pwd)
BIN=/usr/sbin/modem-restart
HOOK=/etc/hotplug.d/usb/45-modem-recovery
CONF=/etc/config/modemrecovery
CRON=/etc/crontabs/root
SYSUP=/etc/sysupgrade.conf
CRONLINE='* * * * * /usr/sbin/modem-restart check'
KEEP="$BIN $HOOK $CONF"
MM=$ROOT/etc/init.d/modemmanager
BACKUPS=$ROOT/root/backups
problems=0

say()  { echo "  $*"; }
# put <mode> <from> <to>: copy beside the target, then rename over it. modem-restart runs
# every minute and ash reads a script in chunks: an in-place cp could feed it mixed bytes.
put()  { cp "$2" "$3.new" && chmod "$1" "$3.new" && mv "$3.new" "$3" || { rm -f "$3.new"; return 1; }; }
# append a line; first end an unterminated last line, or the two would merge
addline() { if [ -s "$2" ] && [ -n "$(tail -c 1 "$2")" ]; then echo >> "$2" || return 1; fi; echo "$1" >> "$2"; }
ok()   { echo "  ok  $*"; }
warn() { echo "  !   $*"; problems=$((problems + 1)); }
die()  { echo "ERROR: $*" >&2; exit 1; }

mm_state() {	# echoes: absent | "enabled|disabled, running|not running"
	[ -x "$MM" ] || { echo absent; return; }
	if "$MM" enabled; then e=enabled; else e=disabled; fi
	if "$MM" running; then r=running; else r="not running"; fi
	echo "$e, $r"
}
mm_running() { [ -x "$MM" ] && "$MM" running; }

# the other two installers' parts: markers from the code on this branch.
# house-notify only sends the mails: without it the rest works, so its absence is no problem.
has_mailer() { [ -f "$ROOT/usr/sbin/house-notify" ]; }
has_sms_watch() { grep -qF 'observe sms ' "$ROOT/usr/sbin/house-notify" 2>/dev/null; }
has_escalation() { grep -qF 'LS_MR" auto lte-standby' "$ROOT/usr/sbin/lte-standby" 2>/dev/null; }
HN_FIX='the house-notify installer (not published)'
LS_FIX='scripts/router_lte_failover.sh'

status() {
	echo "== files"
	for f in $BIN $HOOK $CONF; do [ -f "$ROOT$f" ] && ok "$f" || warn "missing $f"; done
	[ -x "$ROOT$BIN" ] && [ -x "$ROOT$HOOK" ] || warn "$BIN or $HOOK is not executable"
	grep -qxF "$CRONLINE" "$ROOT$CRON" 2>/dev/null && ok "cron: modem-restart check every minute" || warn "cron line missing"
	for f in $KEEP; do grep -qxF "$f" "$ROOT$SYSUP" 2>/dev/null || warn "$f not in $SYSUP"; done
	echo "== ModemManager"
	s=$(mm_state)
	case $s in
	absent) ok "ModemManager: not installed" ;;
	*", running") warn "ModemManager: $s (it shares smsd's ttyUSB4; apply stops it)" ;;
	enabled*) warn "ModemManager: $s (it would start at boot; apply disables it)" ;;
	*) ok "ModemManager: $s" ;;
	esac
	echo "== the other two installers"
	if ! has_mailer; then say "note: house-notify isn't installed, so no mails are sent ($HN_FIX)"
	elif has_sms_watch; then ok "house-notify has the SMS watch"
	else warn "house-notify lacks the SMS watch: run $HN_FIX"; fi
	has_escalation && ok "lte-standby hands over to modem-restart" || warn "lte-standby lacks the modem-restart escalation: run $LS_FIX"
	echo "== modem-restart status"
	[ -x "$ROOT$BIN" ] && "$ROOT$BIN" status | sed 's/^/  /'
	echo
	[ $problems -eq 0 ] && echo "OK" || echo "$problems problem(s)"
}

newest_backup() { ls -d "$BACKUPS"/modem-recovery-* 2>/dev/null | tail -n 1; }

apply() {
	for f in modem-restart usb-hook; do [ -f "$SRC/$f" ] || die "missing $SRC/$f"; done
	prev=$(newest_backup)
	b=$BACKUPS/modem-recovery-$(date +%Y%m%d-%H%M%S)
	mkdir -p "$b" || die "can't create the backup folder $b; nothing changed"
	for f in $CRON $SYSUP $KEEP; do
		[ -e "$ROOT$f" ] || continue
		cp -p "$ROOT$f" "$b/" || die "backup of $f failed; nothing changed"
	done
	# remember that ModemManager was on, so rollback can turn it back on. A repeat
	# apply finds it already off: carry the note forward from the previous backup.
	if [ -x "$MM" ]; then
		if "$MM" enabled || { [ -n "$prev" ] && [ "$prev" != "$b" ] && [ -f "$prev/modemmanager.enabled" ]; }; then
			: > "$b/modemmanager.enabled" || die "can't write the ModemManager note in $b; nothing changed"
		fi
	fi
	say "backups: $b"

	mkdir -p "$ROOT/usr/sbin" "$ROOT/etc/hotplug.d/usb" "$ROOT/etc/config" "$ROOT/srv/log" "$ROOT/etc/crontabs" || die "mkdir failed"
	put 755 "$SRC/modem-restart" "$ROOT$BIN" || die "can't install $BIN"
	put 755 "$SRC/usb-hook" "$ROOT$HOOK" || die "can't install $HOOK"
	say "installed $BIN, $HOOK"
	if [ ! -f "$ROOT$CONF" ]; then
		cat > "$ROOT$CONF" <<'EOC'
config modemrecovery 'main'
	option auto '1'
	option daily_cap '3'
	option min_gap '30'
	option lte_dead_checks '12'
	option smsd_alarm_min '10'
EOC
		[ $? -eq 0 ] || die "can't write $CONF"
		say "created $CONF (auto 1, daily_cap 3, min_gap 30 min, lte_dead_checks 12 x 5 min, smsd_alarm_min 10 min)"
	fi

	if ! grep -qxF "$CRONLINE" "$ROOT$CRON" 2>/dev/null; then
		addline "$CRONLINE" "$ROOT$CRON" || die "can't add the cron line to $CRON"
		"$ROOT/etc/init.d/cron" restart
		say "cron: modem-restart check every minute"
	fi
	for f in $KEEP; do grep -qxF "$f" "$ROOT$SYSUP" 2>/dev/null || addline "$f" "$ROOT$SYSUP" || die "can't update $SYSUP"; done

	if [ -x "$MM" ]; then
		"$MM" stop; "$MM" disable
		say "ModemManager stopped and disabled (its package files stay)"
	fi
	echo; status
	return 0	# apply's own steps all worked (die otherwise); warnings about the other installers don't count
}

rollback() {
	for f in $CRON $SYSUP; do
		[ -f "$ROOT$f" ] || continue
		case $f in $CRON) drop=$CRONLINE ;; *) drop=$BIN ;; esac
		cp -p "$ROOT$f" "$ROOT$f.new" || die "can't write $f.new; $f is unchanged"
		grep -vxF -e "$drop" -e "$BIN" -e "$HOOK" -e "$CONF" "$ROOT$f" > "$ROOT$f.new"
		[ $? -le 1 ] || { rm -f "$ROOT$f.new"; die "can't rewrite $f; it is unchanged"; }
		mv "$ROOT$f.new" "$ROOT$f" || { rm -f "$ROOT$f.new"; die "can't replace $f; it is unchanged"; }
	done
	"$ROOT/etc/init.d/cron" restart
	rm -f "$ROOT$BIN" "$ROOT$HOOK" || die "can't remove $BIN or $HOOK"
	say "removed $BIN, $HOOK, the cron line and the $SYSUP lines"
	b=$(newest_backup)
	if [ -x "$MM" ] && [ -n "$b" ] && [ -f "$b/modemmanager.enabled" ]; then
		"$MM" enable; "$MM" start
		say "ModemManager enabled and started again (it was on before apply)"
	fi
	say "kept: $CONF, /srv/log/modem-restarts.log"
}

# ---------- selftest ----------
t_pass=0; t_fail=0
check() { if [ "$2" = "$3" ]; then t_pass=$((t_pass + 1)); echo "  pass  $1"; else t_fail=$((t_fail + 1)); echo "  FAIL  $1: got '$2', want '$3'"; fi; }
yn() { if "$@"; then echo yes; else echo no; fi; }

selftest() {
	[ -x "$ROOT$BIN" ] || die "not installed; run apply first"
	echo "== hermetic suite (test.sh; touches nothing on the router)"
	if [ -f "$SRC/test.sh" ]; then
		out=$(busybox sh "$SRC/test.sh" 2>&1); rc=$?
		echo "$out" | grep -E 'FAIL|UNSTUBBED|ABORT|passed,' | sed 's/^/  /'
		check "test.sh passes" "$rc" 0
	else
		check "test.sh is next to install.sh" missing present
	fi
	echo "== live checks (read-only)"
	st=$("$ROOT$BIN" status)
	check "modem present" "$(echo "$st" | grep '^Modem:')" "Modem: present"
	check "port map ok" "$(echo "$st" | grep -c '(map ok)')" 1
	check "smsd state" "$("$ROOT$BIN" smsd-state)" ok
	check "ModemManager not running" "$(yn mm_running)" no
	check "installed modem-restart is the one next to install.sh" "$(cmp "$SRC/modem-restart" "$ROOT$BIN" >/dev/null 2>&1 && echo same || echo differs)" same
	check "USB hook installed" "$(yn test -x "$ROOT$HOOK")" yes
	check "cron line present" "$(yn grep -qxF "$CRONLINE" "$ROOT$CRON")" yes
	if has_mailer; then check "house-notify has the SMS watch ($HN_FIX)" "$(yn has_sms_watch)" yes
	else echo "  skip  house-notify isn't installed: no mails ($HN_FIX)"; fi
	check "lte-standby hands over to modem-restart ($LS_FIX)" "$(yn has_escalation)" yes
	echo
	echo "$t_pass passed, $t_fail failed"
	[ $t_fail -eq 0 ]
}

case "${1:-status}" in
status) status ;;
apply) apply ;;
selftest) selftest ;;
rollback) rollback ;;
*) die "usage: status | apply | selftest | rollback" ;;
esac
