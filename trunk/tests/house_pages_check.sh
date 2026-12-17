#!/bin/sh
# Task 16 verification on the router (run as root over SSH).
# Checks luci.house Calls merge (mobile + house) and Mobile line Settings.
set -eu

CSV=/srv/log/mobiletrunk/calls.csv
BAK=""
HAD_CSV=0
ORIG_SECOND=$(uci -q get mobiletrunk.main.second || true)

cleanup() {
	if [ "$HAD_CSV" = 1 ] && [ -n "$BAK" ] && [ -f "$BAK" ]; then
		mv -f "$BAK" "$CSV"
	elif [ "$HAD_CSV" = 0 ]; then
		rm -f "$CSV"
	fi
	if [ -n "$ORIG_SECOND" ]; then
		uci set mobiletrunk.main.second="$ORIG_SECOND"
	else
		uci -q delete mobiletrunk.main.second || true
	fi
	uci commit mobiletrunk >/dev/null 2>&1 || true
}
trap cleanup EXIT

if [ -f "$CSV" ]; then
	HAD_CSV=1
	BAK="/tmp/calls.csv.bak.$$"
	cp -p "$CSV" "$BAK"
else
	mkdir -p "$(dirname "$CSV")"
fi

cat >> "$CSV" <<'EOF'
2026-12-14 09:00:00,in,0700000001,100,answered,30,16,
2026-12-14 09:05:00,out,0700000002,202,refused-outage,0,-,
EOF

CALLS_JSON=$(ubus call luci.house calls '{"offset":0,"limit":50}')
CALLS_JSON="$CALLS_JSON" ucode -e '
let d = json(getenv("CALLS_JSON"));
if (!d || type(d.items) != "array") { warn("FAIL: no items array\n"); exit(1); }
let idx_in = -1, idx_out = -1;
for (let i = 0; i < length(d.items); i++) {
	let it = d.items[i];
	if (!("line" in it)) { warn("FAIL: item missing line field\n"); exit(1); }
	if (it.to == "s" && (it.from == null || it.from == "")) {
		warn("FAIL: junk CDR row with to==s and empty from\n"); exit(1);
	}
	if (it.start == "2026-12-14 09:00:00" && it.from == "0700000001") {
		idx_in = i;
		if (it.line != "mobile" || it.to != "100" || it.result != "ANSWERED" || it.talk != 30) {
			warn("FAIL: bad incoming mobile row: " + sprintf("%J", it) + "\n"); exit(1);
		}
	}
	if (it.start == "2026-12-14 09:05:00" && it.to == "0700000002") {
		idx_out = i;
		if (it.line != "mobile" || it.from != "202" || it.result != "REFUSED (outage)") {
			warn("FAIL: bad outgoing mobile row: " + sprintf("%J", it) + "\n"); exit(1);
		}
	}
}
if (idx_in < 0 || idx_out < 0) { warn("FAIL: test mobile rows not found\n"); exit(1); }
if (idx_out > idx_in) { warn("FAIL: newer row did not sort before older row\n"); exit(1); }
print("ok: calls merge, sort, mapping, and CDR filter\n");
'

SET_JSON=$(ubus call luci.house settings_get '{}')
SET_JSON="$SET_JSON" ucode -e '
let s = json(getenv("SET_JSON"));
if (!s || !s.mobile || !s.mobile.installed) { warn("FAIL: mobile settings missing\n"); exit(1); }
for (let ext in ["201", "202", "203", "204"]) {
	if (index(s.mobile.choices, ext) < 0) {
		warn("FAIL: missing choice " + ext + " in " + sprintf("%J", s.mobile.choices) + "\n");
		exit(1);
	}
}
print("ok: settings_get mobile.installed and choices\n");
'

RES1=$(ubus call luci.house settings_set '{"settings":{"mobile":{"second":"202"}}}')
case "$RES1" in
	*'"error"'*) echo "FAIL: settings_set valid second returned error: $RES1" >&2; exit 1 ;;
esac
GOT=$(uci -q get mobiletrunk.main.second || true)
[ "$GOT" = "202" ] || { echo "FAIL: expected second=202, got '$GOT'" >&2; exit 1; }
echo "ok: settings_set second=202 saved to UCI"

RES2=$(ubus call luci.house settings_set '{"settings":{"mobile":{"second":"202,20,U(x)"}}}')
case "$RES2" in
	*'"error"'*) ;;
	*) echo "FAIL: settings_set invalid second did not return error: $RES2" >&2; exit 1 ;;
esac
GOT2=$(uci -q get mobiletrunk.main.second || true)
[ "$GOT2" = "202" ] || { echo "FAIL: invalid second overwrote UCI value: '$GOT2'" >&2; exit 1; }
echo "ok: settings_set rejects invalid second and preserves UCI"

echo "house_pages_check: ALL PASSED"
