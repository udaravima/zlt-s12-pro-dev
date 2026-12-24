#!/bin/sh
# Runs ON THE ROUTER (OpenWrt 25.x with LuCI, BusyBox ash). Three looks for LuCI:
# polarbear, and the same frame in two other places: Polaris under a night sky, Black Forest among trees.
#
#   status     is it installed, in use, complete, and does the sign-in page render (default; read-only)
#   apply      install all and switch LuCI to one of them. Checks the page before and after; if the
#              page doesn't render with the theme, it switches back by itself
#              --look polarbear|polaris|blackforest   which one to use; left out: the one in use, else polarbear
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
STATIC=/www/luci-static/polarbear TPL=/usr/share/ucode/luci/template/themes/polarbear
STATIC2=/www/luci-static/polaris TPL2=/usr/share/ucode/luci/template/themes/polaris
STATIC3=/www/luci-static/blackforest TPL3=/usr/share/ucode/luci/template/themes/blackforest MENU=/www/luci-static/resources/menu-polarbear.js
BASE=/www/luci-static/bootstrap/cascade.css URL=/luci-static/polarbear URL2=/luci-static/polaris URL3=/luci-static/blackforest
KEEP="$STATIC/ $TPL/ $STATIC2/ $TPL2/ $STATIC3/ $TPL3/ $MENU"
problems=0
say() { echo "  $*"; }
warn() { echo "! $*"; problems=$((problems + 1)); }
die() { echo "ERROR: $*" >&2; exit 1; }

# every file as "<source> <target>"
files() {
	for f in "$SRC"/static/*; do echo "$f $STATIC/${f##*/}"; done
	for f in cascade.css sky.js sky-data.js STARS-LICENSE.txt; do echo "$SRC/polaris/$f $STATIC2/$f"; done
	for f in cascade.css forest.js; do echo "$SRC/blackforest/$f $STATIC3/$f"; done
	for f in "$SRC"/templates/*.ut; do echo "$f $TPL/${f##*/}"; echo "$f $TPL2/${f##*/}"; echo "$f $TPL3/${f##*/}"; done
	echo "$SRC/menu-polarbear.js $MENU"
}
# the sign-in page as LuCI builds it now, straight from its CGI: no web server or password needed
page() { REQUEST_METHOD=GET SCRIPT_NAME=/cgi-bin/luci PATH_INFO=/ SERVER_PROTOCOL=HTTP/1.1 REMOTE_ADDR=127.0.0.1 /www/cgi-bin/luci 2>/dev/null; }
renders() { p=$(page); case "$p" in *'class="signin"'*'luci_password'*'</html>'*) return 0 ;; esac; return 1; }
ours() { case "$1" in "$URL"|"$URL2"|"$URL3") return 0 ;; esac; return 1; }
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
	[ "$(uci -q get luci.themes.Polarbear)$(uci -q get luci.themes.Polaris)$(uci -q get luci.themes.BlackForest)" = "$URL$URL2$URL3" ] && say "registered: all three listed in LuCI under Language and Style" || warn "not registered with LuCI"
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
		--look) case "${2:-}" in polarbear|polaris|blackforest) look=/luci-static/$2 ;; *) die "--look needs polarbear, polaris or blackforest" ;; esac; shift 2 ;;
		--link) case "${2:-}" in ?*=?*) ;; *) die "--link needs IFACE=LABEL" ;; esac; links="$links$2
"; shift 2 ;;
		*) die "apply: unknown option $1" ;;
		esac
	done
	[ -f "$BASE" ] || die "$BASE is missing: install luci-theme-bootstrap first"
	[ -z "$(uci changes luci)" ] || die "luci has uncommitted changes (uci changes luci); won't commit someone else's edits"
	[ -n "$(page)" ] || die "LuCI doesn't answer even before the change; not touching it"
	prev=$(uci -q get luci.main.mediaurlbase)
	ours "$prev" && : "${look:=$prev}" || : "${look:=$URL}"
	ours "$prev" || {
		b=/root/backups/theme-$(date +%Y%m%d-%H%M%S); mkdir -p "$b" && cp -p /etc/config/luci /etc/sysupgrade.conf "$b/" || die "backup to $b failed"
		say "backup: $b"
	}
	mkdir -p $STATIC $TPL $STATIC2 $TPL2 $STATIC3 $TPL3
	files | while read -r s t; do cp "$s" "$t.new" && chmod 644 "$t.new" && mv "$t.new" "$t" || exit 1; done || die "copying failed"
	chmod 755 $STATIC $TPL $STATIC2 $TPL2 $STATIC3 $TPL3
	uci -q get luci.polarbear >/dev/null || uci set luci.polarbear=theme
	ours "$prev" || uci set luci.polarbear.previous="$prev"
	[ -z "$net" ] || uci set luci.polarbear.network="$net"
	[ -z "$links" ] || {
		uci -q delete luci.polarbear.links
		while read -r l; do [ -z "$l" ] || uci add_list luci.polarbear.links="$l"; done <<-LIST
		$links
		LIST
	}
	uci set luci.themes.Polarbear="$URL"; uci set luci.themes.Polaris="$URL2"; uci set luci.themes.BlackForest="$URL3"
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
	uci -q delete luci.themes.Polarbear; uci -q delete luci.themes.Polaris; uci -q delete luci.themes.BlackForest; uci -q delete luci.polarbear.previous
	uci commit luci
	rm -rf "$STATIC" "$TPL" "$STATIC2" "$TPL2" "$STATIC3" "$TPL3"; rm -f "$MENU"; fresh
	for d in $KEEP; do sed -i "\\#^$d\$#d" /etc/sysupgrade.conf; done
	say "LuCI uses $(uci -q get luci.main.mediaurlbase) again; the theme's files are gone (its name and links stay in /etc/config/luci)"
}

c=${1:-status}; [ $# -eq 0 ] || shift
case "$c" in
status) status ;;
apply) apply "$@" ;;
rollback) rollback ;;
*) die "usage: install.sh status | apply [--look polarbear|polaris|blackforest] [--network NAME] [--link IFACE=LABEL]... | rollback" ;;
esac
