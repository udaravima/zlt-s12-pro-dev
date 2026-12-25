#!/bin/sh
# Runs ON THE ROUTER (OpenWrt 25.x with LuCI, BusyBox ash). Five looks for LuCI:
# polarbear, and the same frame in four other places: Polaris under a night sky, Black Forest among trees,
# Village beside a bear asleep under a tree, Starlit in a wide valley under the Milky Way.
#
#   status     is it installed, in use, complete, and does the sign-in page render (default; read-only)
#   apply      install all and switch LuCI to one of them. Checks the page before and after; if the
#              page doesn't render with the theme, it switches back by itself
#              --look polarbear|polaris|blackforest|village|starlit   which one to use; left out: the one in use, else polarbear
#              --network NAME       a name shown under the host name
#              --link IFACE=LABEL   an internet link to show in the menu, best first (repeatable)
#              Both are remembered in /etc/config/luci (section "polarbear"); leave them out to keep them
#   rollback   switch LuCI back to the theme used before and remove the files
#
#   /usr/bin/scp -O -r theme root@<router>:/root/
#   /usr/bin/ssh root@<router> 'sh /root/theme/install.sh apply --link wan=Fibre --link wwan_4=4G'
#
# LuCI's own Bootstrap theme is never touched. This theme loads Bootstrap's stylesheet underneath
# its own, so Bootstrap must stay installed. You can also switch in LuCI itself:
# System -> System -> Language and Style. By hand, if the web page is ever unusable:
#   uci set luci.main.mediaurlbase=/luci-static/bootstrap; uci commit luci
set -u
SRC=$(cd "$(dirname "$0")" && pwd)
LOOKS="polarbear:Polarbear polaris:Polaris blackforest:BlackForest village:Village starlit:Starlit"	# folder:name in LuCI's list
WWW=/www/luci-static TPL=/usr/share/ucode/luci/template/themes MENU=/www/luci-static/resources/menu-polarbear.js
BASE=$WWW/bootstrap/cascade.css KEEP=''
for l in $LOOKS; do KEEP="$KEEP$WWW/${l%:*}/ $TPL/${l%:*}/ "; done; KEEP="$KEEP$MENU"
problems=0
say() { echo "  $*"; }
warn() { echo "! $*"; problems=$((problems + 1)); }
die() { echo "ERROR: $*" >&2; exit 1; }

# every file as "<source> <target>"
files() {
	for l in $LOOKS; do
		l=${l%:*} from=$SRC/${l%:*}; [ "$l" != polarbear ] || from=$SRC/static
		for f in "$from"/* "$SRC"/templates/*.ut; do
			case "$f" in *.py) ;; *.ut) echo "$f $TPL/$l/${f##*/}" ;; *) echo "$f $WWW/$l/${f##*/}" ;; esac	# *.py: tools for the PC
		done
	done
	echo "$SRC/menu-polarbear.js $MENU"
}
# the sign-in page as LuCI builds it now, straight from its CGI: no web server or password needed
page() { REQUEST_METHOD=GET SCRIPT_NAME=/cgi-bin/luci PATH_INFO=/ SERVER_PROTOCOL=HTTP/1.1 REMOTE_ADDR=127.0.0.1 /www/cgi-bin/luci 2>/dev/null; }
renders() { p=$(page); case "$p" in *'class="signin"'*'luci_password'*'</html>'*) return 0 ;; esac; return 1; }
look() { case " $LOOKS" in *" $1:"*) [ -n "$1" ] ;; *) return 1 ;; esac; }	# is that one of ours?
ours() { case "$1" in /luci-static/*) look "${1#/luci-static/}" ;; *) return 1 ;; esac; }
registered() { for l in $LOOKS; do [ "$(uci -q get "luci.themes.${l#*:}")" = "/luci-static/${l%:*}" ] || return 1; done; }
fresh() { rm -rf /tmp/luci-indexcache* /tmp/luci-modulecache; }

status() {
	[ -f "$BASE" ] && say "Bootstrap's stylesheet (the base layer): present" || warn "$BASE is missing: this theme needs luci-theme-bootstrap"
	n=0 bad=0
	while read -r s t; do
		n=$((n + 1)); cmp -s "$s" "$t" || { bad=$((bad + 1)); warn "$t is missing or differs from $s"; }
	done <<-LIST
	$(files)
	LIST
	[ $bad -eq 0 ] && say "files: all $n in place"
	registered && say "registered: all five listed in LuCI under Language and Style" || warn "not registered with LuCI"
	cur=$(uci -q get luci.main.mediaurlbase)
	if ours "$cur"; then
		say "in use: ${cur##*/}"
		renders && say "sign-in page: renders" || warn "the sign-in page does NOT render with this theme (LuCI falls back to another one)"
	else say "in use: none of ours, LuCI uses $cur"; fi
	say "shown name: $(uci -q get luci.polarbear.network || echo none); links: $(uci -q get luci.polarbear.links || echo none)"
	for d in $KEEP; do grep -qx "$d" /etc/sysupgrade.conf 2>/dev/null || warn "$d isn't in /etc/sysupgrade.conf, so a backup won't keep it"; done
	[ $problems -eq 0 ] && echo "OK" || echo "$problems problem(s)"
	return $problems
}

apply() {
	net='' links='' look=''
	while [ $# -gt 0 ]; do
		case "$1" in
		--network) [ $# -ge 2 ] || die "--network needs a name"; net=$2; shift 2 ;;
		--look) look "${2:-}" || die "--look needs polarbear, polaris, blackforest, village or starlit"; look=/luci-static/$2; shift 2 ;;
		--link) case "${2:-}" in ?*=?*) ;; *) die "--link needs IFACE=LABEL" ;; esac; links="$links$2
"; shift 2 ;;
		*) die "apply: unknown option $1" ;;
		esac
	done
	[ -f "$BASE" ] || die "$BASE is missing: install luci-theme-bootstrap first"
	[ -z "$(uci changes luci)" ] || die "luci has uncommitted changes (uci changes luci); won't commit someone else's edits"
	[ -n "$(page)" ] || die "LuCI doesn't answer even before the change; not touching it"
	prev=$(uci -q get luci.main.mediaurlbase)
	ours "$prev" && : "${look:=$prev}" || : "${look:=/luci-static/polarbear}"
	ours "$prev" || {
		b=/root/backups/theme-$(date +%Y%m%d-%H%M%S); mkdir -p "$b" && cp -p /etc/config/luci /etc/sysupgrade.conf "$b/" || die "backup to $b failed"
		say "backup: $b"
	}
	for l in $LOOKS; do mkdir -p "$WWW/${l%:*}" "$TPL/${l%:*}"; done
	files | while read -r s t; do cp "$s" "$t.new" && chmod 644 "$t.new" && mv "$t.new" "$t" || exit 1; done || die "copying failed"
	for l in $LOOKS; do chmod 755 "$WWW/${l%:*}" "$TPL/${l%:*}"; done
	uci -q get luci.polarbear >/dev/null || uci set luci.polarbear=theme
	ours "$prev" || uci set luci.polarbear.previous="$prev"
	[ -z "$net" ] || uci set luci.polarbear.network="$net"
	[ -z "$links" ] || {
		uci -q delete luci.polarbear.links
		while read -r l; do [ -z "$l" ] || uci add_list luci.polarbear.links="$l"; done <<-LIST
		$links
		LIST
	}
	for l in $LOOKS; do uci set "luci.themes.${l#*:}=/luci-static/${l%:*}"; done
	uci set luci.main.mediaurlbase="$look"
	uci commit luci; fresh
	for d in $KEEP; do grep -qx "$d" /etc/sysupgrade.conf || echo "$d" >> /etc/sysupgrade.conf; done
	if ! renders; then
		ours "$prev" && prev=$(uci -q get luci.polarbear.previous)
		uci set luci.main.mediaurlbase="${prev:-/luci-static/bootstrap}"; uci commit luci; fresh
		die "the sign-in page doesn't render with the theme; LuCI is back on ${prev:-/luci-static/bootstrap}"
	fi
	status
}

rollback() {
	prev=$(uci -q get luci.polarbear.previous); [ -n "$prev" ] && [ -d "/www$prev" ] || prev=/luci-static/bootstrap
	ours "$(uci -q get luci.main.mediaurlbase)" && uci set luci.main.mediaurlbase="$prev"
	for l in $LOOKS; do uci -q delete "luci.themes.${l#*:}"; done; uci -q delete luci.polarbear.previous
	uci commit luci
	for l in $LOOKS; do rm -rf "${WWW:?}/${l%:*}" "${TPL:?}/${l%:*}"; done; rm -f "$MENU"; fresh
	for d in $KEEP; do sed -i "\\#^$d\$#d" /etc/sysupgrade.conf; done
	say "LuCI uses $(uci -q get luci.main.mediaurlbase) again; the theme's files are gone (its name and links stay in /etc/config/luci)"
}

c=${1:-status}; [ $# -eq 0 ] || shift
case "$c" in
status) status ;;
apply) apply "$@" ;;
rollback) rollback ;;
*) die "usage: install.sh status | apply [--look polarbear|polaris|blackforest|village|starlit] [--network NAME] [--link IFACE=LABEL]... | rollback" ;;
esac
