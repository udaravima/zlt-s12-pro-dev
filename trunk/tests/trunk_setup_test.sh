#!/bin/sh
# trunk-setup against a temp $ROOT with fake uci/asterisk/adb/chgrp/chown/logread.
# Every path comes from this file's location, never the cwd.
HERE=$(cd "$(dirname "$0")" && pwd)
TRUNK=$(cd "$HERE/.." && pwd)
REPO=$(cd "$TRUNK/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM
PATH=$HERE/fakes:$PATH
export PATH
FAKE_LOG=$TMP/fake.log
export FAKE_LOG
ROOT=$TMP/root
export ROOT
fails=0
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }
ok() { echo "ok: $*"; }
check() { # description, command...
	d=$1; shift
	if "$@"; then ok "$d"; else fail "$d"; fi
}

A=$ROOT/etc/asterisk
mkdir -p "$A" "$ROOT/etc/init.d" "$ROOT/usr/sbin" "$ROOT/usr/share/mobiletrunk" "$TMP/seed"
cp "$TRUNK/asterisk/extensions_mobiletrunk.conf.in" "$ROOT/usr/share/mobiletrunk/"
cp "$HERE/fixtures/asterisk/ari.conf" "$HERE/fixtures/asterisk/websocket_client.conf" "$TMP/seed/"
# the live extensions.conf of the day before this task: no trunk include yet
grep -v -e '^#tryinclude extensions_mobiletrunk.conf$' -e 'mobile-line trunk' \
	"$REPO/fxs/asterisk/extensions.conf" > "$TMP/seed/extensions.conf"
cp "$TMP/seed/"*.conf "$A/"
: > "$ROOT/usr/sbin/mobiled"; : > "$ROOT/usr/sbin/trunkd"; : > "$ROOT/usr/sbin/housecall"
MODS=$ROOT/usr/lib/asterisk/modules
mkdir -p "$MODS"
for m in func_shell func_strings func_channel func_callerid func_timeout app_audiosocket res_audiosocket; do
	: > "$MODS/$m.so"
done
printf 'fake modemaudio\n' > "$ROOT/usr/share/mobiletrunk/modemaudio"
for s in mobiled trunkd housecall; do
	cat > "$ROOT/etc/init.d/$s" <<STUB
#!/bin/sh
m=nomarker; [ -e "\$ROOT/etc/mobiletrunk.applied" ] && m=marker
printf 'init $s %s %s\n' "\$*" "\$m" >> "\$FAKE_LOG"
[ "\$1" = running ] && exit 0
exit 0
STUB
	chmod +x "$ROOT/etc/init.d/$s"
done
: > "$FAKE_LOG"

snap() { (cd "$ROOT" && find . -type f | sort | while read -r f; do cksum "$f"; done); }
count() { grep -c -x -F -e "$1" "$2"; }
pw_of() { awk -v s="$2" '$0=="["s"]"{i=1;next} /^\[/{i=0} i&&/^password=/{sub(/^password=/,"");print;exit}' "$1"; }
mode() { stat -c %a "$1"; }
TS="sh $TRUNK/trunk-setup"

# --- 0: a failed modemaudio push refuses before anything changes (M4/P46)
S0=$(snap)
FAKE_ADB_FAIL_PUSH=1 $TS apply >"$TMP/o0" 2>&1; rc=$?
check "0 push fails: non-zero exit" test $rc -ne 0
check "0 push fails: nothing changed" test "$S0" = "$(snap)"
check "0 push fails: no backup dir" test ! -e "$ROOT/root/mobiletrunk-backup"
check "0 push fails: no service or asterisk calls" sh -c "! grep -q -e '^init' -e '^asterisk' '$FAKE_LOG'"
check "0 push fails: says modemaudio and nothing changed" sh -c "grep -q modemaudio '$TMP/o0' && grep -q 'nothing changed' '$TMP/o0'"
: > "$FAKE_LOG"

# --- 0b: 880 is the house menu's: apply refuses if the owner uses it already
refuses() { # what, a pattern for the one line it says
	S0=$(snap)
	: > "$FAKE_LOG"
	$TS apply >"$TMP/o0" 2>&1; rc=$?
	check "$1: refused" test $rc -ne 0
	check "$1: nothing changed" test "$S0" = "$(snap)"
	check "$1: no modem, service or asterisk calls" test ! -s "$FAKE_LOG"
	check "$1: says so in one line" sh -c "test \$(wc -l < '$TMP/o0') = 1 && grep -q '$2.*; nothing changed' '$TMP/o0'"
}
while IFS= read -r l; do
	printf '[house-local]\nexten => 810,1,Hangup()\n%s\n' "$l" > "$A/extensions_local.conf"
	refuses "0b '$l'" 'extensions_local.conf.* 880'
done <<'LINES'
exten => 880,1,Answer()
exten=880,1,Answer()
  EXTEN	=>	880 , 1 , Answer()
exten => 880/0700000001,1,Answer()
exten => _880,1,Answer()
exten => 880,hint,PJSIP/201
LINES
rm "$A/extensions_local.conf"
cp "$A/extensions.conf" "$TMP/ext"
printf '[mine]\nexten => 880,1,Answer()\n' >> "$A/extensions.conf"
refuses "0b in extensions.conf" '/extensions.conf.* 880'
cat "$TMP/ext" > "$A/extensions.conf"
# --- 0c: a rebuilt router can lack one of Asterisk's modules
for m in func_shell func_strings func_channel func_callerid func_timeout app_audiosocket res_audiosocket; do
	mv "$MODS/$m.so" "$TMP/"
	refuses "0c no $m" "$m.so.*slic-asterisk-setup"
	mv "$TMP/$m.so" "$MODS/"
done
# neither of these is 880; the first apply runs with this file in place
printf '[house-local]\n; exten => 880,1,Answer()\nexten => 8801,1,Hangup()\nexten => _8XX,1,Hangup()\n same => n,Goto(880,1)\n' \
	> "$TMP/seed/extensions_local.conf"
cp "$TMP/seed/extensions_local.conf" "$A/"
: > "$FAKE_LOG"

# --- 1: first apply
$TS apply >"$TMP/out" 2>&1; rc=$?
check "1 apply exits 0" test $rc -eq 0
[ $rc -eq 0 ] || cat "$TMP/out"
check "1 generated dialplan equals golden" cmp -s "$A/extensions_mobiletrunk.conf" "$HERE/fixtures/extensions_mobiletrunk.golden"
for f in ari.conf websocket_client.conf; do
	check "1 $f has the BEGIN marker once" test "$(count '; BEGIN mobiletrunk (trunk-setup)' "$A/$f")" = 1
	check "1 $f has the END marker once" test "$(count '; END mobiletrunk' "$A/$f")" = 1
	check "1 $f is mode 640" test "$(mode "$A/$f")" = 640
done
check "1 [mobiletrunk] once in ari.conf" test "$(count '[mobiletrunk]' "$A/ari.conf")" = 1
check "1 [mobiletrunk_ws] once in ari.conf" test "$(count '[mobiletrunk_ws]' "$A/ari.conf")" = 1
check "1 [mobiletrunk] once in websocket_client.conf" test "$(count '[mobiletrunk]' "$A/websocket_client.conf")" = 1
check "1 ari user block keys" sh -c "grep -q '^type=user' '$A/ari.conf' && grep -q '^read_only=no' '$A/ari.conf' && grep -q '^password_format=plain' '$A/ari.conf'"
check "1 ws block keys" sh -c "grep -q '^uri=ws://127.0.0.1:4582/' '$A/websocket_client.conf' && grep -q '^reconnect_attempts=5' '$A/websocket_client.conf' && grep -q '^tls_enabled=no' '$A/websocket_client.conf'"
check "1 outbound block keys" sh -c "grep -q '^type=outbound_websocket' '$A/ari.conf' && grep -q '^local_ari_user=mobiletrunk' '$A/ari.conf' && grep -q '^subscribe_all=no' '$A/ari.conf'"
check "1 extensions.conf last line is the include" test "$(tail -n 1 "$A/extensions.conf")" = '#tryinclude extensions_mobiletrunk.conf'
check "1 include appears once" test "$(count '#tryinclude extensions_mobiletrunk.conf' "$A/extensions.conf")" = 1
check "1 original extensions.conf content kept" sh -c "head -n $(wc -l < "$TMP/seed/extensions.conf") '$A/extensions.conf' | cmp -s - '$TMP/seed/extensions.conf'"
P1=$(pw_of "$A/ari.conf" mobiletrunk); P2=$(pw_of "$A/websocket_client.conf" mobiletrunk)
for p in "$P1" "$P2"; do
	check "1 password >= 24 chars, [A-Za-z0-9] only" sh -c "printf '%s' '$p' | grep -Eq '^[A-Za-z0-9]{24,}\$'"
done
check "1 backups made" sh -c "cmp -s '$ROOT/root/mobiletrunk-backup/ari.conf' '$TMP/seed/ari.conf' && cmp -s '$ROOT/root/mobiletrunk-backup/extensions.conf' '$TMP/seed/extensions.conf'"
check "1 modemaudio pushed and made executable" sh -c "grep -q '^adb	push' '$FAKE_LOG' && grep -q '^adb	shell	chmod	755' '$FAKE_LOG'"
for s in mobiled trunkd housecall; do
	check "1 $s enabled and restarted, the marker there before" sh -c "grep -q '^init $s enable marker\$' '$FAKE_LOG' && grep -q '^init $s restart marker\$' '$FAKE_LOG'"
	check "1 status shows $s" grep -q "^$s: running" "$TMP/out"
done
check "1 asterisk reloads, in order" sh -c "grep '^asterisk' '$FAKE_LOG' | tr '\t' ' ' | tr '\n' '|' | grep -q 'dialplan reload|asterisk -rx module reload res_websocket_client.so|asterisk -rx module reload res_ari.so'"
check "1 chgrp asterisk called" grep -q '^chgrp	asterisk' "$FAKE_LOG"
check "1 apply prints status" grep -qi mobiled "$TMP/out"
check "1 modemaudio pushed before any config is written" sh -c "grep -n -e '^adb	push' -e '^chgrp' '$FAKE_LOG' | head -n 1 | grep -q 'adb	push'"
check "1 applied marker written" test -f "$ROOT/etc/mobiletrunk.applied"
check "1 status shows the dialplan include" grep -q '^dialplan include: present' "$TMP/out"
check "1 status reads the whole log (ubox logread keeps only the last -e)" sh -c "grep -q '^logread\$' '$FAKE_LOG' && ! grep -q '^logread	' '$FAKE_LOG'"

# --- 2: second apply is a no-op
S1=$(snap)
: > "$FAKE_LOG"
$TS apply >/dev/null 2>&1; rc=$?
check "2 second apply exits 0" test $rc -eq 0
check "2 files byte-identical" test "$S1" = "$(snap)"
check "2 passwords unchanged" test "$P1$P2" = "$(pw_of "$A/ari.conf" mobiletrunk)$(pw_of "$A/websocket_client.conf" mobiletrunk)"

# --- 2b: an empty UCI list means the defaults
FAKE_UCI_EMERGENCY= $TS apply >/dev/null 2>&1; rc=$?
check "2b empty list: exit 0" test $rc -eq 0
check "2b empty list: golden dialplan (defaults)" cmp -s "$A/extensions_mobiletrunk.conf" "$HERE/fixtures/extensions_mobiletrunk.golden"

# --- 3: invalid emergency entry refuses and changes nothing
S1=$(snap)
: > "$FAKE_LOG"
FAKE_UCI_EMERGENCY='11;9' $TS apply >"$TMP/o3" 2>&1; rc=$?
check "3 invalid list: non-zero exit" test $rc -ne 0
check "3 invalid list: nothing changed" test "$S1" = "$(snap)"
check "3 invalid list: no asterisk or service calls" test ! -s "$FAKE_LOG"
FAKE_UCI_EMERGENCY='119 1' $TS apply >/dev/null 2>&1; rc=$?
check "3 one-digit entry also refused" test $rc -ne 0
# M17: mobiled keeps 8 distinct entries (common/rules.h MT_MAX_EMERGENCY)
check "3 the limit matches rules.h" grep -q '^#define MT_MAX_EMERGENCY 8$' "$TRUNK/common/rules.h"
for l in '11 22 33 44 55 66 77 88 99' '11 22 11'; do
	S1=$(snap)
	: > "$FAKE_LOG"
	FAKE_UCI_EMERGENCY=$l $TS apply >"$TMP/o3" 2>&1; rc=$?
	check "3 '$l': refused" test $rc -ne 0
	check "3 '$l': nothing changed" test "$S1" = "$(snap)"
	check "3 '$l': no asterisk or service calls" test ! -s "$FAKE_LOG"
	check "3 '$l': says nothing changed" grep -q 'in mobiletrunk.main.emergency.*; nothing changed' "$TMP/o3"
done
FAKE_UCI_EMERGENCY='11 22 33 44 55 66 77 88' $TS apply >/dev/null 2>&1; rc=$?
check "3 eight entries: accepted" test $rc -eq 0
check "3 eight entries: eight emergency lines" test "$(grep -c '^exten => [0-9][0-9]*,1,Stasis(mobiletrunk,dial,' "$A/extensions_mobiletrunk.conf")" = 8

# --- 4: off
: > "$FAKE_LOG"
$TS off >"$TMP/out" 2>&1; rc=$?
check "4 off exits 0" test $rc -eq 0
check "4 off output has the restart hint" grep -q 'core restart gracefully' "$TMP/out"
check "4 asterisk never asked to restart" test "$(grep '^asterisk' "$FAKE_LOG" | grep -c restart)" = 0
check "4 dialplan reloaded" sh -c "grep '^asterisk' '$FAKE_LOG' | grep -q 'dialplan reload'"
check "4 generated file gone" test ! -e "$A/extensions_mobiletrunk.conf"
for f in ari.conf websocket_client.conf extensions.conf extensions_local.conf; do
	check "4 $f back to its original" cmp -s "$A/$f" "$TMP/seed/$f"
done
check "4 applied marker removed" test ! -e "$ROOT/etc/mobiletrunk.applied"
for s in mobiled trunkd housecall; do
	check "4 $s stopped and disabled, the marker gone before" sh -c "grep -q '^init $s stop nomarker\$' '$FAKE_LOG' && grep -q '^init $s disable' '$FAKE_LOG'"
done

# --- 4b: missing binaries refuse
for s in trunkd housecall; do
	rm "$ROOT/usr/sbin/$s"
	S1=$(snap)
	$TS apply >/dev/null 2>&1; rc=$?
	check "4b missing $s: refuses" test $rc -ne 0
	check "4b missing $s: nothing changed" test "$S1" = "$(snap)"
	: > "$ROOT/usr/sbin/$s"
done

# --- 4c: status runs and masks long digit runs
mkdir -p "$ROOT/srv/log/mobiletrunk"
printf 'a,0700000001,out\nb,0700000002,in\n' > "$ROOT/srv/log/mobiletrunk/calls.csv"
$TS status >"$TMP/out" 2>&1; rc=$?
check "4c status exits 0" test $rc -eq 0
check "4c status masks numbers" sh -c "grep -q '\*\*\*\*\*\*\*001' '$TMP/out' && ! grep -q 0700000001 '$TMP/out'"
check "4c after off, status says the include is missing" grep -q '^dialplan include: MISSING' "$TMP/out"

# --- 4d: websocket status follows the newest log line
export FAKE_LOGREAD=$TMP/logread
printf 'daemon.notice trunkd: ARI app registered: connection active\ndaemon.warn trunkd: ARI registered connection closed: peer closed\n' > "$FAKE_LOGREAD"
$TS status > "$TMP/out" 2>&1
check "4d registered then closed: websocket NOT connected" grep -q 'websocket (ARI).*NOT connected' "$TMP/out"
printf 'daemon.warn trunkd: ARI registered connection closed: x\ndaemon.notice trunkd: ARI app registered: connection active\n' > "$FAKE_LOGREAD"
$TS status > "$TMP/out" 2>&1
check "4d closed then registered: websocket connected" grep -q 'websocket (ARI) *: connected' "$TMP/out"
printf 'daemon.notice trunkd: ARI app registered: connection active\ndaemon.notice trunkd: ARI new connection closed: x\n' > "$FAKE_LOGREAD"
$TS status > "$TMP/out" 2>&1
check "4d unregistered connection closing keeps websocket connected" grep -q 'websocket (ARI) *: connected' "$TMP/out"
printf 'daemon.notice mobiled: trunkd connected\ndaemon.notice mobiled: trunkd gone\n' > "$FAKE_LOGREAD"
$TS status > "$TMP/out" 2>&1
check "4d trunkd gone: edge NOT connected" grep -q 'edge (mobiled side).*NOT connected' "$TMP/out"
unset FAKE_LOGREAD

# --- 4e: the init scripts start nothing until apply has run (M4/P46)
for s in mobiled trunkd; do
	for st in absent present; do
		rm -f "$TMP/applied"; [ $st = present ] && : > "$TMP/applied"
		out=$(
			procd_open_instance() { echo open; }
			procd_set_param() { echo "param $*"; }
			procd_close_instance() { echo close; }
			logger() { echo "logger $*"; }
			. "$TRUNK/files/$s.init"
			APPLIED=$TMP/applied
			start_service; echo "rc=$?"
		)
		if [ $st = absent ]; then
			check "4e $s, no marker: no instance, a log line, rc 0" sh -c "! printf '%s\n' '$out' | grep -q '^open' && printf '%s\n' '$out' | grep -q '^logger.*trunk-setup apply' && printf '%s\n' '$out' | grep -q '^rc=0'"
		else
			check "4e $s, marker: started" sh -c "printf '%s\n' '$out' | grep -q '^open' && printf '%s\n' '$out' | grep -q '^param command /usr/sbin/$s'"
		fi
	done
done

# --- 5: syntax
for f in "$TRUNK/trunk-setup" "$TRUNK/build.sh" "$TRUNK"/files/*; do
	check "5 sh -n $(basename "$f")" sh -n "$f"
	if command -v dash >/dev/null 2>&1; then check "5 dash -n $(basename "$f")" dash -n "$f"; fi
	if command -v checkbashisms >/dev/null 2>&1; then check "5 checkbashisms $(basename "$f")" checkbashisms "$f"; fi
done

[ $fails -eq 0 ] && echo "trunk_setup_test: all passed" && exit 0
echo "trunk_setup_test: $fails failed"
exit 1
