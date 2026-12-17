#!/bin/sh
# lte-standby must skip its run while the mobile-call flag is fresh (<120 min).
# Extracts the watchdog body from scripts/router_lte_failover.sh and runs it
# against fake uci/ifstatus (prepended to PATH), so nothing real is touched.
HERE=$(cd "$(dirname "$0")" && pwd)
GEN=$HERE/../../scripts/router_lte_failover.sh
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
F=$T/fakes; mkdir "$F"

# body = heredoc written to $WATCH.new, without the markers
sed -n '/^[[:space:]]*cat > "\$WATCH.new" <<'"'"'EOF'"'"'$/,/^EOF$/p' "$GEN" | sed '1d;$d' > "$T/body.sh"
[ -s "$T/body.sh" ] || { echo "FAIL: could not extract watchdog body"; exit 1; }

# uci: nothing for .disabled/.auto, an existing path for .device
cat > "$F/uci" <<'X'
#!/bin/sh
case "$*" in *.device*) echo /dev/null ;; esac
exit 0
X
# ifstatus: log the call, answer "pending" so the body exits right after
cat > "$F/ifstatus" <<X
#!/bin/sh
echo "\$*" >> "$T/ifstatus.log"
echo '{ "pending": true }'
exit 0
X
# guard: anything that could touch the host after ifstatus
for c in logger ifup ping; do printf '#!/bin/sh\necho "%s $*" >> "%s/unexpected.log"\nexit 0\n' "$c" "$T" > "$F/$c"; done
chmod +x "$F"/*

fail=0
run() {	# name, expect-ifstatus-called (yes/no)
	: > "$T/ifstatus.log"; rm -f "$T/unexpected.log"
	PATH=$F:$PATH MOBILE_CALL_FLAG=$T/flag sh "$T/body.sh"; rc=$?
	n=$(wc -l < "$T/ifstatus.log")
	if [ $rc -ne 0 ]; then echo "FAIL $1: exit $rc"; fail=1
	elif [ "$2" = no ] && [ "$n" -ne 0 ]; then echo "FAIL $1: ifstatus was called"; fail=1
	elif [ "$2" = yes ] && [ "$n" -eq 0 ]; then echo "FAIL $1: ifstatus not called"; fail=1
	elif [ -e "$T/unexpected.log" ]; then echo "FAIL $1: unexpected host call"; fail=1
	else echo "ok $1"; fi
}
rm -f "$T/flag"; touch "$T/flag"; run fresh_flag no
touch -d '3 hours ago' "$T/flag"; run stale_flag yes
rm -f "$T/flag"; run no_flag yes
exit $fail
