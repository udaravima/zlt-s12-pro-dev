#!/bin/sh
# Runs ON THE ROUTER (OpenWrt 25.x, BusyBox ash).
#
# Three home networks: yours (unchanged), IoT and guest (spec:
# docs/superpowers/specs/2026-12-07-three-networks-design.md).
#
#   status        check that both new networks are in place and correctly
#                 fenced: interfaces, Wi-Fi, DHCP/DNS, firewall, speed caps,
#                 monitoring. Read-only; prints one WARN per problem and never
#                 prints a Wi-Fi key (the default)
#
#   apply         back up the config (/root/backups/networks-<ts>-<pid>, mode
#                 700: it holds Wi-Fi keys), then create the networks, Wi-Fi and
#                 DHCP pools, firewall zones and rules, the DNS leak fix (drops
#                 8.8.8.8 once DNS-over-HTTPS answers), speed caps (SQM) and
#                 monitoring (nlbwmon). Needs sqm-scripts, kmod-sched-cake and
#                 kmod-ifb installed (router-packages.txt). Idempotent; refuses
#                 to run with pending `uci changes`. It reloads only what
#                 changed (network, dnsmasq, fw4, sqm, nlbwmon, Wi-Fi); a re-run
#                 with nothing to change reloads nothing.
#                 A Wi-Fi reload drops every SSID for a few seconds, so from a
#                 Wi-Fi connection run it detached:
#                   setsid sh /tmp/router_networks.sh apply > /tmp/networks-apply.log 2>&1 < /dev/null &
#
#   /usr/bin/ssh root@<router> sh -s < scripts/router_networks.sh
#
# apply makes every check below pass. There is no separate test command: status
# is the test (last line: "OK: three networks in place" or "N problem(s)").
#
# How it works: each check reads uci (the configuration, what will be built at
# the next reload) or the live system (ifstatus, iw, tc), compares with the
# design's value and warns on a difference. Checks are by uci section name or,
# for firewall rules, by their `name` option.
#
# What is yours (LuCI) and what the script enforces:
# - Yours after creation: each SSID's name, the on/off state of the Wi-Fi
#   sections (`disabled`), and the IoT kill switch (`enabled` on
#   Block-IoT-internet). apply writes them only when it creates the section;
#   status reports them (SSID name, "guest Wi-Fi is switched off", kill switch
#   ON/OFF) without a WARN for a changed value.
# - Enforced on every apply and checked by status: the security-relevant Wi-Fi
#   options (network, device, mode, encryption, isolate, a password exists),
#   addresses, zones, forwardings, rules, caps. Deleting or editing those in
#   LuCI is undone by the next apply and WARNed by status.
# - status also checks the live system, not only uci: fw4 has the iot/guest
#   chains, dnsmasq answers on both new addresses, the DoH listeners are up,
#   nlbwmon runs, and no reload is still owed (/tmp/router_networks.pending.*).
#
# Two checks guard against quiet mistakes made later in LuCI:
# - every firewall forwarding is inspected, not only the named ones, so a stray
#   guest->lan (the one that would expose the owner's devices) is caught.
# - the guest LTE block names the LTE device (usb0 today). If the modem
#   re-enumerates as usb1, the rule would silently stop matching; status warns.
#
# apply writes named uci sections (br_iot, iot, wifi_iot, ...), so a re-run
# overwrites the same options instead of adding duplicates. A Wi-Fi password is
# generated from /dev/urandom only when the section has none, never printed, and
# never regenerated. The Wi-Fi reload comes last: it is the step that cuts
# Wi-Fi clients.
#
# Units: sqm rates are kbit/s. On a LAN-side bridge, sqm "upload" (egress of
# the bridge) is the clients' DOWNLOAD, "download" is their upload.

SSID_GUEST=Home_Guest SSID_IOT=Home_Things
# SQM caps, kbit/s. *_DOWN = what clients download (sqm "upload"), *_UP = what they upload.
# Guest upload: min(10000, 40 % of the fibre's measured upload); measured 2026-12-08: ~47 Mbit/s -> 10000.
GUEST_DOWN=30000 GUEST_UP=10000 IOT_DOWN=5000 IOT_UP=2000
IOT=iot GUEST=guest BR_IOT=br-iot BR_GUEST=br-guest
NET_IOT=192.168.20.254 NET_GUEST=192.168.30.254
LTE_IFACE=${LTE_IFACE:-wwan_4}
problems=0 passed=0
PW_ALPHABET='ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789'

say() { printf '%s\n' "$*"; }
warn() { say "WARN: $*"; problems=$((problems + 1)); }
die() { say "ERROR: $*" >&2; exit 1; }
up() { ifstatus "$1" 2>/dev/null | grep -q '"up": true'; }
lte_dev() { ifstatus "$LTE_IFACE" 2>/dev/null | sed -n 's/.*"l3_device": "\([^"]*\)".*/\1/p'; }

# --- check helpers: each counts a pass or prints one WARN -------------------
want_uci() {	# KEY VALUE: option equals VALUE
	got=$(uci -q get "$1")
	[ "$got" = "$2" ] && passed=$((passed + 1)) || warn "$1 is '${got:-unset}', want '$2'"
}
want_not() {	# KEY VALUE: option is anything but VALUE (unset counts)
	got=$(uci -q get "$1")
	[ "$got" != "$2" ] && passed=$((passed + 1)) || warn "$1 is '$got'"
}
want_in() {	# KEY ITEM: list option contains ITEM
	got=$(uci -q get "$1")
	case " $got " in *" $2 "*) passed=$((passed + 1)) ;; *) warn "$1 lacks '$2' (has: ${got:-unset})" ;; esac
}
want_out() {	# KEY ITEM: list option does not contain ITEM
	got=$(uci -q get "$1")
	case " $got " in *" $2 "*) warn "$1 still has '$2'" ;; *) passed=$((passed + 1)) ;; esac
}
have() {	# KEY TYPE: the section exists; one WARN (not one per option) if not
	[ "$(uci -q get "$1")" = "$2" ] && return 0
	warn "$1 is missing"; return 1
}
want() {	# DESCRIPTION CMD...: command succeeds
	d=$1; shift
	"$@" >/dev/null 2>&1 && passed=$((passed + 1)) || warn "$d"
}
group() { say "$*"; }

# --- firewall lookups (FW is one cached 'uci show firewall') -----------------
fw_id() {	# NAME: sets $id to the section named NAME (rule or redirect); warns if missing or duplicated
	id=$(printf '%s\n' "$FW" | sed -n "s/^firewall\.\([^.]*\)\.name='$1'\$/\1/p")
	case "$id" in
	"") warn "firewall '$1' is missing"; return 1 ;;
	*"
"*) warn "firewall '$1' exists more than once"; id=$(printf '%s\n' "$id" | head -n 1) ;;
	esac
}
fw_rule() {	# NAME KEY=VALUE...: the named rule/redirect has every KEY=VALUE
	n=$1; shift
	fw_id "$n" || return
	rid=$id
	[ -n "$skip_en" ] || want_not "firewall.$rid.enabled" 0	# a rule disabled in LuCI isn't in place
	for kv in "$@"; do want_uci "firewall.$rid.${kv%%=*}" "${kv#*=}"; done
}

# --- per-area checks -----------------------------------------------------------
check_net() {	# NAME BRIDGE ADDR
	if have "network.br_$1" device; then
		want_uci "network.br_$1.name" "$2"
		want_uci "network.br_$1.type" bridge
		want_uci "network.br_$1.bridge_empty" 1
	fi
	have "network.$1" interface || return
	want_uci "network.$1.proto" static
	want_uci "network.$1.device" "$2"
	ip=$(uci -q get "network.$1.ipaddr")
	mask=$(uci -q get "network.$1.netmask")
	# ipaddr is written either 'A.B.C.D' + netmask or 'A.B.C.D/24'
	case "$ip/$mask" in
	"$3/255.255.255.0" | "$3/24/") passed=$((passed + 1)) ;;
	*) warn "network.$1 address is '${ip:-unset}' netmask '${mask:-unset}', want $3/24" ;;
	esac
	want "bridge $2 doesn't exist" test -d "/sys/class/net/$2"
	want "interface $1 isn't up (empty bridges need bridge_empty)" up "$1"
	want "$2 doesn't carry $3/24" sh -c "ip -4 -o addr show dev $2 | grep -q ' $3/24 '"
}

check_wifi() {	# SECTION RADIO NETWORK ENCRYPTION
	s=wireless.$1
	have "$s" wifi-iface || return
	want_uci "$s.device" "$2"
	want_uci "$s.mode" ap
	want_uci "$s.network" "$3"
	say "  $1: SSID '$(uci -q get "$s.ssid")'"	# the name is the owner's (LuCI): reported, not checked
	want_uci "$s.encryption" "$4"
	want_uci "$s.isolate" 1
	want_not "wireless.$2.disabled" 1
	# only whether a password exists is checked, never its value
	[ -n "$(uci -q get "$s.key")" ] && passed=$((passed + 1)) || warn "$s has no password"
}

check_guest_keys() {	# one SSID, one password; compares, never prints
	[ "$(uci -q get wireless.wifi_guest_2g.key)" = "$(uci -q get wireless.wifi_guest_5g.key)" ] && passed=$((passed + 1)) || warn "guest bands have different passwords"
}

check_ssid_live() {	# SECTION...: each switched-on section's SSID (read from uci) is broadcast by that many radios
	names=
	for sec in "$@"; do
		if [ "$(uci -q get "wireless.$sec.disabled")" = 1 ]; then
			case "$sec" in wifi_guest*) off_guest=1 ;; *) say "  wireless.$sec is switched off (your choice in LuCI)" ;; esac
			continue
		fi
		names="$names$(uci -q get "wireless.$sec.ssid")
"
	done
	live=$(iw dev 2>/dev/null | sed -n 's/^[[:space:]]*ssid //p')
	for nm in $(printf '%s' "$names" | sort -u | tr ' ' '_'); do	# spaces in a name: compared with '_' on both sides
		want_n=$(printf '%s' "$names" | tr ' ' '_' | grep -cxF "$nm")
		have_n=$(printf '%s\n' "$live" | tr ' ' '_' | grep -cxF "$nm")
		[ "$have_n" -eq "$want_n" ] && passed=$((passed + 1)) || warn "SSID '$nm' is on $have_n radio(s) now, want $want_n (iw dev)"
	done
}

check_dhcp() {	# NAME LEASE
	have "dhcp.$1" dhcp || return
	want_uci "dhcp.$1.interface" "$1"
	want_uci "dhcp.$1.start" 100
	want_uci "dhcp.$1.limit" 150
	want_uci "dhcp.$1.leasetime" "$2"
	want_in "dhcp.$1.dhcp_option" '15,lan'
	want_not "dhcp.$1.ignore" 1
}

check_zone() {	# SECTION NAME
	z=firewall.$1
	have "$z" zone || return
	want_uci "$z.name" "$2"
	want_in "$z.network" "$2"
	want_uci "$z.input" REJECT
	want_uci "$z.forward" REJECT
	want_uci "$z.output" ACCEPT
}

check_fw_zone_rules() {	# NAME(iot|guest) LABEL(IoT|Guest)
	fw_rule "Allow-$2-DHCP" src="$1" proto=udp dest_port=67 target=ACCEPT
	fw_rule "Allow-$2-DNS" src="$1" proto='tcp udp' dest_port=53 target=ACCEPT
	fw_rule "Intercept-DNS-to-router-$1" src="$1" src_dport=53 dest_port=53 proto='tcp udp' target=DNAT
	fw_rule "Block-external-DoT-853-$1" src="$1" dest=wan dest_port=853 proto='tcp udp' target=REJECT
}

check_forwardings() {
	for f in "fwd_iot_wan $IOT wan" "fwd_guest_wan $GUEST wan" "fwd_lan_iot lan $IOT"; do
		set -- $f
		have "firewall.$1" forwarding && { want_not "firewall.$1.enabled" 0; want_uci "firewall.$1.src" "$2"; want_uci "firewall.$1.dest" "$3"; }
	done
	# every forwarding, named or not: nothing but these may touch iot or guest
	ids=$(printf '%s\n' "$FW" | sed -n 's/^firewall\.\([^.]*\)=forwarding$/\1/p')
	while read -r f; do
		[ -n "$f" ] || continue
		[ "$(uci -q get "firewall.$f.enabled")" = 0 ] && continue
		pair="$(uci -q get "firewall.$f.src" || echo '*')>$(uci -q get "firewall.$f.dest" || echo '*')"
		case "$pair" in
		lan'>'wan | "$IOT>wan" | "$GUEST>wan" | "lan>$IOT") passed=$((passed + 1)) ;;
		*"$IOT"* | *"$GUEST"*) warn "unexpected forwarding $pair (firewall.$f): not in the design" ;;
		esac
	done <<EOF
$ids
EOF
}

check_lte_block() {
	dev=$(lte_dev)
	fw_rule Block-Guest-on-LTE src="$GUEST" dest=wan direction=out target=REJECT || return
	if [ -z "$dev" ]; then
		say "  (LTE has no device now ($LTE_IFACE down); can't compare the rule's device)"
		return
	fi
	want_uci "firewall.$rid.device" "$dev"
}

check_kill_switch() {
	skip_en=1; fw_rule Block-IoT-internet src="$IOT" dest=wan target=REJECT; r=$?; skip_en=
	[ "$r" -eq 0 ] || return
	# informational: off is the normal state until the gadgets run local firmware
	[ "$(uci -q get "firewall.$rid.enabled")" = 0 ] &&
		say "  IoT internet kill switch: OFF (IoT can reach the internet; to cut it: LuCI -> Network -> Firewall -> Traffic Rules, or: uci set firewall.$rid.enabled=1 && uci commit firewall && fw4 reload; open sessions persist until they close, doc 19 §5)" ||
		say "  IoT internet kill switch: ON (IoT has no internet)"
}

tc_kbit() {	# DEVICE: the cake bandwidth on it in kbit/s (empty if none)
	tc qdisc show dev "$1" 2>/dev/null | awk '/cake/ { for (i = 1; i < NF; i++) if ($i == "bandwidth") {
		v = $(i + 1); n = v + 0; u = tolower(v); sub(/^[0-9.]+/, "", u)
		if (u == "gbit") n *= 1000000; else if (u == "mbit") n *= 1000; else if (u == "bit") n /= 1000
		printf "%d\n", n + 0.5; exit } }'
}

check_sqm() {	# NAME BRIDGE UPLOAD DOWNLOAD
	have "sqm.$1" queue || return
	want_uci "sqm.$1.interface" "$2"
	want_uci "sqm.$1.enabled" 1
	want_uci "sqm.$1.upload" "$3"
	want_uci "sqm.$1.download" "$4"
	if command -v tc >/dev/null; then
		# tc prints 7500Kbit, 7.5Mbit or 30Mbit: tc_kbit converts to kbit/s before comparing
		got=$(tc_kbit "$2")
		if [ -z "$got" ]; then warn "no cake qdisc on $2 (sqm not running?)"
		elif [ "$got" = "$3" ]; then passed=$((passed + 1))
		else warn "cake on $2 is $got kbit/s, want $3 (clients' download cap)"; fi
		# the ingress ifb carries the clients' upload cap ("download" rate)
		got=$(tc_kbit "ifb4$2")
		[ "$got" = "$4" ] && passed=$((passed + 1)) || warn "cake on ifb4$2 is ${got:-missing} kbit/s, want $4 (clients' upload cap)"
	else
		warn "tc isn't installed (sqm-scripts / tc-tiny)"
	fi
}

dns_on() {	# ADDRESS: the router's dnsmasq answers a lookup on that address
	nslookup openwrt.org "$1" 2> /dev/null | sed -n '/^Name:/,$p' | grep -q '^Address'
}

check_live() {	# one cheap look at what is really running, not only at uci
	for f in "$PEND".*; do
		[ -e "$f" ] && warn "a reload is owed (${f##*.}): re-run apply"
	done
	for z in "$IOT" "$GUEST"; do
		want "fw4 has no forward_$z chain (fw4 reload not done?)" nft list chain inet fw4 "forward_$z"
	done
	want "dnsmasq doesn't answer on $NET_IOT (IoT)" dns_on "$NET_IOT"
	want "dnsmasq doesn't answer on $NET_GUEST (guest)" dns_on "$NET_GUEST"
	ls=$(netstat -lnu 2> /dev/null)
	for port in 5053 5054; do
		case "$ls" in *"127.0.0.1:$port "*) passed=$((passed + 1)) ;; *) warn "no DNS-over-HTTPS listener on 127.0.0.1:$port (https-dns-proxy)" ;; esac
	done
	want "nlbwmon isn't running" pgrep nlbwmon
}

status() {
	problems=0 passed=0
	FW=$(uci -q show firewall)
	[ -z "$(uci changes)" ] || warn "uncommitted uci changes (uci changes): status reads the saved state, apply refuses to run"

	group "networks:"
	check_net iot "$BR_IOT" "$NET_IOT"
	check_net guest "$BR_GUEST" "$NET_GUEST"

	group "Wi-Fi:"
	check_wifi wifi_iot radio0 "$IOT" psk2+ccmp
	check_wifi wifi_guest_2g radio0 "$GUEST" sae-mixed
	check_wifi wifi_guest_5g radio1 "$GUEST" sae-mixed
	check_guest_keys
	off_guest=
	check_ssid_live wifi_iot wifi_guest_2g wifi_guest_5g
	[ -z "$off_guest" ] || say "  guest Wi-Fi is switched off (disabled in LuCI); switch it on in LuCI -> Network -> Wireless. apply will not re-enable it"

	group "DHCP and DNS:"
	check_dhcp iot 12h
	check_dhcp guest 2h
	want_in 'dhcp.@dnsmasq[0].interface' "$IOT"
	want_in 'dhcp.@dnsmasq[0].interface' "$GUEST"
	if uci -q get 'dhcp.@dnsmasq[0].server' | grep -qw 8.8.8.8 && ! doh_ready; then
		warn "dhcp.@dnsmasq[0].server still has '8.8.8.8' (kept: DNS-over-HTTPS not running; it is the only upstream)"
	else
		want_out 'dhcp.@dnsmasq[0].server' 8.8.8.8	# plain-text leak beside the DoH upstreams
	fi

	group "firewall:"
	check_zone zone_iot "$IOT"
	check_zone zone_guest "$GUEST"
	check_forwardings
	check_fw_zone_rules "$IOT" IoT
	check_fw_zone_rules "$GUEST" Guest
	check_lte_block
	check_kill_switch

	group "speed caps:"
	check_sqm iot "$BR_IOT" "$IOT_DOWN" "$IOT_UP"
	check_sqm guest "$BR_GUEST" "$GUEST_DOWN" "$GUEST_UP"
	want "sqm starts at boot" /etc/init.d/sqm enabled
	want "https-dns-proxy starts at boot" /etc/init.d/https-dns-proxy enabled
	want_in 'sqm.guest.eqdisc_opts' dual-dsthost
	want_in 'sqm.guest.iqdisc_opts' dual-srchost

	group "monitoring (nlbwmon):"
	want_in 'nlbwmon.@nlbwmon[0].local_network' "$IOT"
	want_in 'nlbwmon.@nlbwmon[0].local_network' "$GUEST"
	case "$(uci -q get 'nlbwmon.@nlbwmon[0].database_directory')" in
	/var | /var/* | /tmp | /tmp/* | "") warn "nlbwmon database_directory is in RAM ($(uci -q get 'nlbwmon.@nlbwmon[0].database_directory')): a reboot loses the history" ;;
	*) passed=$((passed + 1)) ;;
	esac

	group "live system:"
	check_live
	say "$passed check(s) passed"
	[ "$problems" -eq 0 ] && say "OK: three networks in place" || say "$problems problem(s)"
	return "$problems"
}

# --- apply -----------------------------------------------------------------------
UCI_PKGS="network dhcp wireless firewall nlbwmon sqm"	# packages apply edits
B=
fail() {	# MESSAGE: drop uncommitted edits so a re-run isn't blocked by the pending-changes guard
	for p in $UCI_PKGS; do uci revert "$p" 2>/dev/null; done
	say "uncommitted changes reverted (anything already committed stays; apply is safe to re-run). Backup: ${B:-none yet}"
	die "$1"
}
u() { uci "$@" || fail "uci $1 failed"; }	# uci with a checked return code
gen_pw() { tr -dc "$PW_ALPHABET" < /dev/urandom | head -c "$1"; }

backup() {	# sets $B
	B=/root/backups/networks-$(date +%Y%m%d-%H%M%S)-$$
	mkdir -p "$B" && chmod 700 "$B" || die "can't create $B"	# 700: the wireless backup holds the Wi-Fi keys
	for f in network wireless dhcp firewall nlbwmon sqm; do
		[ -f "/etc/config/$f" ] && { cp "/etc/config/$f" "$B/" || die "backup of $f failed"; }
	done
	say "backup: $B"
}

set_net() {	# NAME BRIDGE ADDR
	u set "network.br_$1=device"
	u set "network.br_$1.name=$2"
	u set "network.br_$1.type=bridge"
	u set "network.br_$1.bridge_empty=1"
	u set "network.$1=interface"
	u set "network.$1.proto=static"
	u set "network.$1.device=$2"
	u set "network.$1.ipaddr=$3"
	u set "network.$1.netmask=255.255.255.0"
	u set "network.$1.ip6assign=0"
}

set_dhcp() {	# NAME LEASE
	u set "dhcp.$1=dhcp"
	u set "dhcp.$1.interface=$1"
	u set "dhcp.$1.start=100"
	u set "dhcp.$1.limit=150"
	u set "dhcp.$1.leasetime=$2"
	u set "dhcp.$1.ra=disabled"
	u set "dhcp.$1.dhcpv6=disabled"
	uci -q delete "dhcp.$1.dhcp_option"
	u add_list "dhcp.$1.dhcp_option=15,lan"	# not the owner's private domain
	uci -q delete "dhcp.$1.ignore"
	case " $(uci -q get 'dhcp.@dnsmasq[0].interface') " in
	*" $1 "*) ;;
	*) u add_list "dhcp.@dnsmasq[0].interface=$1" ;;
	esac
}

set_wifi() {	# SECTION RADIO NETWORK SSID ENCRYPTION PWLEN [SOURCE-SECTION]
	# the key is generated only when the section has none; SOURCE-SECTION (the
	# guest 5 GHz AP) copies another section's key instead, so one SSID has one password
	# SSID name and on/off state are written only when the section is created; after
	# that they are the owner's (LuCI). Security-relevant options are enforced every run.
	new=; [ -n "$(uci -q get "wireless.$1")" ] || new=1
	u set "wireless.$1=wifi-iface"
	u set "wireless.$1.device=$2"
	u set "wireless.$1.mode=ap"
	u set "wireless.$1.network=$3"
	[ -z "$new" ] && [ -n "$(uci -q get "wireless.$1.ssid")" ] || u set "wireless.$1.ssid=$4"
	u set "wireless.$1.encryption=$5"
	u set "wireless.$1.isolate=1"
	[ -z "$new" ] || uci -q delete "wireless.$1.disabled"
	if [ -n "$7" ]; then
		pw=$(uci -q get "wireless.$7.key")
		[ -n "$pw" ] || fail "wireless.$7 has no key to copy"
		[ "$(uci -q get "wireless.$1.key")" = "$pw" ] || u set "wireless.$1.key=$pw"
	elif [ -z "$(uci -q get "wireless.$1.key")" ]; then
		pw=$(gen_pw "$6")
		[ "${#pw}" -eq "$6" ] || fail "password generation failed"
		u set "wireless.$1.key=$pw"
	fi
	pw=
}

apply_networks() {
	set_net iot "$BR_IOT" "$NET_IOT"
	set_net guest "$BR_GUEST" "$NET_GUEST"
	set_dhcp iot 12h
	set_dhcp guest 2h
	set_wifi wifi_iot radio0 "$IOT" "$SSID_IOT" psk2+ccmp 20
	# one guest password: normally the 2.4 GHz one; if only the 5 GHz row has a key (hand-set), copy it to 2.4 GHz
	src2=; [ -z "$(uci -q get wireless.wifi_guest_2g.key)" ] && [ -n "$(uci -q get wireless.wifi_guest_5g.key)" ] && src2=wifi_guest_5g
	set_wifi wifi_guest_2g radio0 "$GUEST" "$SSID_GUEST" sae-mixed 12 $src2
	set_wifi wifi_guest_5g radio1 "$GUEST" "$SSID_GUEST" sae-mixed 12 wifi_guest_2g
}

set_fw() {	# SECTION TYPE: create/overwrite one named firewall section
	u set "firewall.$1=$2"
}

fw_orig() {	# NAME TYPE: print the id of the firewall section named NAME of that type; fail if absent
	o=$(uci -X show firewall | sed -n "s/^firewall\.\([^.=]*\)\.name='$1'\$/\1/p" | head -n 1)
	[ -n "$o" ] && [ "$(uci -q get "firewall.$o")" = "$2" ] && printf '%s\n' "$o"
}

fw_copy() {	# NEW-SECTION ORIGINAL-NAME TYPE NEW-NAME SRC: copy every option of the
	# firewall section named ORIGINAL-NAME except name/src (read live, not hardcoded)
	orig=$(fw_orig "$2" "$3") || fail "the original $3 '$2' is missing: run doc 15 step 7 (router_fw_provision.sh) first"
	set_fw "$1" "$3"
	u set "firewall.$1.name=$4"
	u set "firewall.$1.src=$5"
	for o in $(uci -X show "firewall.$orig" | sed -n "s/^firewall\.$orig\.\([^=]*\)=.*/\1/p"); do
		case $o in name | src) continue ;; esac
		u set "firewall.$1.$o=$(uci -q get "firewall.$orig.$o")"
	done
}

fw_zone() {	# SECTION NAME LABEL
	set_fw "$1" zone
	u set "firewall.$1.name=$2"
	uci -q delete "firewall.$1.network"
	u add_list "firewall.$1.network=$2"
	u set "firewall.$1.input=REJECT"
	u set "firewall.$1.output=ACCEPT"
	u set "firewall.$1.forward=REJECT"
	set_fw "rule_dhcp_$2" rule
	u set "firewall.rule_dhcp_$2.name=Allow-$3-DHCP"
	u set "firewall.rule_dhcp_$2.src=$2"
	u set "firewall.rule_dhcp_$2.proto=udp"
	u set "firewall.rule_dhcp_$2.dest_port=67"
	u set "firewall.rule_dhcp_$2.family=ipv4"
	u set "firewall.rule_dhcp_$2.target=ACCEPT"
	set_fw "rule_dns_$2" rule
	u set "firewall.rule_dns_$2.name=Allow-$3-DNS"
	u set "firewall.rule_dns_$2.src=$2"
	u set "firewall.rule_dns_$2.proto=tcp udp"
	u set "firewall.rule_dns_$2.dest_port=53"
	u set "firewall.rule_dns_$2.target=ACCEPT"
	fw_copy "redir_dns_$2" Intercept-DNS-to-router redirect "Intercept-DNS-to-router-$2" "$2"
	fw_copy "rule_dot_$2" Block-external-DoT-853 rule "Block-external-DoT-853-$2" "$2"
}

fw_fwd() {	# SECTION SRC DEST
	set_fw "$1" forwarding
	u set "firewall.$1.src=$2"
	u set "firewall.$1.dest=$3"
}

apply_firewall() {
	fw_zone zone_iot "$IOT" IoT
	fw_zone zone_guest "$GUEST" Guest
	fw_fwd fwd_iot_wan "$IOT" wan
	fw_fwd fwd_guest_wan "$GUEST" wan
	fw_fwd fwd_lan_iot lan "$IOT"
	# guests get no internet over LTE: match egress on the LTE data device.
	# Without a device the rule would block ALL guest internet, so with no known
	# device it is not created (status WARNs that it is missing)
	if [ -n "$LTE_DEV" ]; then
		set_fw rule_guest_lte rule
		u set "firewall.rule_guest_lte.name=Block-Guest-on-LTE"
		u set "firewall.rule_guest_lte.src=$GUEST"
		u set "firewall.rule_guest_lte.dest=wan"
		u set "firewall.rule_guest_lte.device=$LTE_DEV"
		u set "firewall.rule_guest_lte.proto=all"	# also ICMP, not just tcp/udp
		u set "firewall.rule_guest_lte.direction=out"
		u set "firewall.rule_guest_lte.target=REJECT"
	fi
	# IoT internet kill switch: created off; `enabled` is written only then, so the owner's
	# choice survives re-runs (LuCI deletes the option when the box is ticked)
	kill_new=; [ -n "$(uci -q get firewall.rule_iot_kill)" ] || kill_new=1
	set_fw rule_iot_kill rule
	u set "firewall.rule_iot_kill.name=Block-IoT-internet"
	u set "firewall.rule_iot_kill.src=$IOT"
	u set "firewall.rule_iot_kill.dest=wan"
	u set "firewall.rule_iot_kill.target=REJECT"
	[ -z "$kill_new" ] || u set "firewall.rule_iot_kill.enabled=0"
}

NLBW_SRC=${NLBW_SRC:-/var/lib/nlbwmon}	# overridable for tests
NLBW_DIR=${NLBW_DIR:-/srv/nlbwmon}

nlbw_move() {	# stop nlbwmon, copy its database to $NLBW_DIR (atomically, verified); caller starts it
	# (BusyBox `pgrep -x` never matches nlbwmon, whose comm differs from its path: plain pgrep, matching the process name)
	/etc/init.d/nlbwmon stop	# nlbwmon saves its database on exit, and stop returns before it has exited
	i=0
	while pgrep nlbwmon > /dev/null 2>&1 && [ "$i" -lt 10 ]; do i=$((i + 1)); sleep 1; done
	if pgrep nlbwmon > /dev/null 2>&1; then
		/etc/init.d/nlbwmon start
		fail "nlbwmon did not exit within 10 s; database not moved"
	fi
	mkdir -p "$NLBW_DIR" || { /etc/init.d/nlbwmon start; fail "cannot create $NLBW_DIR"; }
	for f in "$NLBW_SRC"/*; do
		[ -e "$f" ] || continue
		t="$NLBW_DIR/${f##*/}"
		# keep a good copy already there; a truncated one (interrupted earlier run) is replaced
		if [ -e "$t" ] && gzip -t "$t" 2> /dev/null; then continue; fi
		rm -f "$t.tmp"
		if ! { cp "$f" "$t.tmp" && gzip -t "$t.tmp" && mv "$t.tmp" "$t"; }; then
			rm -f "$t.tmp"; /etc/init.d/nlbwmon start
			fail "copying $f to $NLBW_DIR failed"
		fi
	done
}

dns_answers() { nslookup openwrt.org 127.0.0.1 2> /dev/null | sed -n '/^Name:/,$p' | grep -q '^Address'; }

dns_verify() {	# after 8.8.8.8 was removed: DNS must answer, else put 8.8.8.8 back
	i=0
	while [ "$i" -lt 10 ]; do
		if dns_answers; then rm -f "$PEND.dnsleak"; say "DNS: answers without 8.8.8.8"; return 0; fi
		i=$((i + 1)); sleep 2
	done
	say "ERROR: DNS does not answer without 8.8.8.8; restoring it"
	uci -q get 'dhcp.@dnsmasq[0].server' | grep -qw 8.8.8.8 || uci add_list "dhcp.@dnsmasq[0].server=8.8.8.8"
	uci commit dhcp
	/etc/init.d/dnsmasq restart
	i=0
	while [ "$i" -lt 5 ] && ! dns_answers; do i=$((i + 1)); sleep 2; done
	dns_answers && say "DNS: restored with 8.8.8.8" || say "ERROR: DNS still not answering after restoring 8.8.8.8"
	rm -f "$PEND.dnsleak"
	reload_failed="$reload_failed dnsleak"
}

pkg_md5() { md5sum "/etc/config/$1" 2>/dev/null | cut -d' ' -f1; }

# A reload is owed when a package's file changed. The owed reload is recorded in
# /tmp/router_networks.pending.<package> BEFORE the commit and removed only after
# the reload succeeded, so a run that dies half-way (SSH drop, failed reload)
# is finished by the next run even though that run changes nothing. /tmp is
# cleared at boot, which loads the config anyway.
PEND=/tmp/router_networks.pending
reload_failed=

commit_reload() {	# commit every package; reload what changed now or in an earlier, unfinished run
	for p in $UCI_PKGS; do
		old=$(pkg_md5 "$p")
		had=; [ -e "$PEND.$p" ] && had=1
		: > "$PEND.$p"
		uci commit "$p" || fail "uci commit $p failed"
		[ "$old" = "$(pkg_md5 "$p")" ] && [ -z "$had" ] && rm -f "$PEND.$p"
	done
	if [ -e "$PEND.network" ]; then
		say "network changed: reloading"
		: > "$PEND.sqm"	# the reload recreates the bridges and drops their cake/ifb; the sqm step below restarts it
		/etc/init.d/network reload || reload_failed="$reload_failed network"
	fi
	if [ -e "$PEND.network" ] || [ -e "$PEND.dhcp" ] || [ -e "$PEND.dnsleak" ]; then
		/etc/init.d/dnsmasq restart || reload_failed="$reload_failed dnsmasq"
	fi
	[ ! -e "$PEND.dnsleak" ] || dns_verify
	if [ -e "$PEND.network" ]; then
		say "waiting for the new bridges"
		i=0
		while [ "$i" -lt 15 ]; do
			up "$IOT" && up "$GUEST" && break
			i=$((i + 1)); sleep 2
		done
	fi
	case "$reload_failed" in
	*network* | *dnsmasq*) ;;
	*) rm -f "$PEND.network" "$PEND.dhcp" ;;
	esac
	if [ -e "$PEND.firewall" ]; then
		say "firewall changed: fw4 reload"
		fw4 reload && rm -f "$PEND.firewall" || reload_failed="$reload_failed firewall"
	fi
	if [ -e "$PEND.nlbwmon" ]; then
		say "nlbwmon changed: moving the database to $NLBW_DIR, restart"
		nlbw_move
		/etc/init.d/nlbwmon start && rm -f "$PEND.nlbwmon" || reload_failed="$reload_failed nlbwmon"
	fi
	if [ -e "$PEND.sqm" ]; then	# sqm config changed, or a network reload recreated the bridges (marked above)
		say "sqm: restart"
		/etc/init.d/sqm enabled || /etc/init.d/sqm enable
		/etc/init.d/sqm restart && rm -f "$PEND.sqm" || reload_failed="$reload_failed sqm"
	fi
	if [ -e "$PEND.wireless" ]; then
		# last, and once: every SSID restarts, Wi-Fi clients drop for a few seconds
		say "wireless changed: wifi reload"
		if wifi reload; then rm -f "$PEND.wireless"; else reload_failed="$reload_failed wifi"; fi
		sleep 10
	fi
	[ -z "$reload_failed" ] || die "reload failed for:$reload_failed (config is committed; re-run apply to retry only those reloads)"
}

doh_ready() {	# a DoH proxy that really serves: process, listener, and dnsmasq pointed at it (uci and running config)
	pgrep https-dns-proxy > /dev/null 2>&1 &&
		netstat -lnu 2> /dev/null | grep -Eq '127\.0\.0\.1:505[0-9]' &&
		uci -q get 'dhcp.@dnsmasq[0].server' | grep -Eq '127\.0\.0\.1#505[0-9]' &&
		grep -qs '^server=127\.0\.0\.1#505[0-9]' /var/etc/dnsmasq.conf.*
}

apply_dns() {	# plain-text upstream beside the DoH ones: some lookups would leave unencrypted
	# marker left by a run killed before it committed: nothing was removed, forget it
	if [ -e "$PEND.dnsleak" ] && uci -q get 'dhcp.@dnsmasq[0].server' | grep -qw 8.8.8.8; then rm -f "$PEND.dnsleak"; fi
	uci -q get 'dhcp.@dnsmasq[0].server' | grep -qw 8.8.8.8 || return 0
	# dnsmasq has noresolv=1: 8.8.8.8 is the ONLY working upstream unless a DoH proxy really
	# serves. The doh_server entries in uci are only a record; removing 8.8.8.8 without a
	# working proxy kills all DNS. commit_reload verifies afterwards and rolls back.
	if ! doh_ready; then
		say "DNS: kept 8.8.8.8: DNS-over-HTTPS not running (need https-dns-proxy process, listener on 127.0.0.1:505x, dnsmasq server 127.0.0.1#505x); re-run apply once it runs"
		return 0
	fi
	: > "$PEND.dnsleak"	# until dns_verify has seen DNS answer
	u del_list "dhcp.@dnsmasq[0].server=8.8.8.8"
}


sqm_require() {	# the packages must be installed first (doc 19); never half-apply without them
	for pk in sqm-scripts kmod-sched-cake kmod-ifb; do
		apk info -e "$pk" > /dev/null 2>&1 || die "package $pk is not installed (apk add sqm-scripts luci-app-sqm kmod-sched-cake kmod-ifb)"
	done
	[ -x /etc/init.d/sqm ] || die "/etc/init.d/sqm is missing (sqm-scripts)"
}

set_sqm() {	# NAME BRIDGE DOWN UP: one cake instance per bridge; sqm "upload" = clients' download
	u set "sqm.$1=queue"
	u set "sqm.$1.enabled=1"
	u set "sqm.$1.interface=$2"
	u set "sqm.$1.upload=$3"
	u set "sqm.$1.download=$4"
	u set "sqm.$1.qdisc=cake"
	u set "sqm.$1.script=piece_of_cake.qos"
	u set "sqm.$1.linklayer=none"
	u set "sqm.$1.verbosity=5"
}

apply_sqm() {
	set_sqm "$IOT" "$BR_IOT" "$IOT_DOWN" "$IOT_UP"
	set_sqm "$GUEST" "$BR_GUEST" "$GUEST_DOWN" "$GUEST_UP"
	# fair share per guest: egress (to guests) by destination host, ingress (from guests) by source host
	u set "sqm.$GUEST.qdisc_advanced=1"
	u set "sqm.$GUEST.eqdisc_opts=dual-dsthost"
	u set "sqm.$GUEST.iqdisc_opts=dual-srchost"
}

apply_nlbwmon() {	# per-host rows for the new networks; database on extroot so a reboot keeps history
	for n in "$IOT" "$GUEST"; do
		uci -q get 'nlbwmon.@nlbwmon[0].local_network' | grep -qw "$n" || u add_list "nlbwmon.@nlbwmon[0].local_network=$n"
	done
	[ "$(uci -q get 'nlbwmon.@nlbwmon[0].database_directory')" = "$NLBW_DIR" ] || u set "nlbwmon.@nlbwmon[0].database_directory=$NLBW_DIR"
}

apply() {
	[ -z "$(uci changes)" ] || die "uncommitted uci changes (see: uci changes). Do not blanket-revert: right after a reset the staged line 'add wwan to zone wan' is what puts LTE in the WAN zone (doc 14 §3); see doc 19 §3"
	fw_orig Intercept-DNS-to-router redirect > /dev/null || die "the original redirect 'Intercept-DNS-to-router' is missing: run doc 15 step 7 (router_fw_provision.sh) first"
	fw_orig Block-external-DoT-853 rule > /dev/null || die "the original rule 'Block-external-DoT-853' is missing: run doc 15 step 7 (router_fw_provision.sh) first"
	LTE_DEV=$(lte_dev)
	if [ -z "$LTE_DEV" ]; then	# never abort for this: LTE may be down in an outage or a rebuild
		LTE_DEV=$(uci -q get firewall.rule_guest_lte.device)
		if [ -n "$LTE_DEV" ]; then say "LTE is down: guest LTE block keeps device $LTE_DEV; re-run apply when LTE is up"
		else say "LTE is down: guest LTE block not set (no device known); re-run apply when LTE is up"; fi
	fi
	sqm_require
	backup
	apply_networks
	apply_firewall
	apply_dns
	apply_nlbwmon
	apply_sqm
	commit_reload
	say "apply done"
	status
}

case "${1:-status}" in
status) status ;;
apply) apply ;;
*) say "usage: $0 [status|apply]" >&2; exit 2 ;;
esac
