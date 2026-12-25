#!/bin/sh
# PC-only. Tests install.sh on a throwaway OpenWrt with the real LuCI, in a container that is
# removed afterwards. Needs podman (or DOCKER=docker). Run: sh theme/test-install.sh
HERE=$(cd "$(dirname "$0")" && pwd)
D=${DOCKER:-podman} IMG=${IMG:-docker.io/openwrt/rootfs:x86-64-25.12.6} C=polarbear-theme-install-test
PASS=0 FAIL=0
check() { if [ "$2" = "$3" ]; then PASS=$((PASS+1)); else FAIL=$((FAIL+1)); echo "FAIL $1: got [$2] want [$3]"; fi; }
x() { $D exec $C sh -c "$1"; }
inst() { out=$(x "sh /root/theme/install.sh $1" 2>&1); rc=$?; }
$D rm -f $C >/dev/null 2>&1
$D run -d --name $C --network none $IMG /sbin/init >/dev/null || exit 1
trap '$D rm -f $C >/dev/null 2>&1' EXIT
i=0; until x 'ubus list system >/dev/null 2>&1 && uci -q get luci.main.mediaurlbase >/dev/null'; do i=$((i+1)); [ $i -gt 30 ] && { echo "the container didn't start"; exit 1; }; sleep 1; done
$D cp "$HERE" $C:/root/theme
base() { x 'uci -q get luci.main.mediaurlbase'; }
page() { x 'REQUEST_METHOD=GET SCRIPT_NAME=/cgi-bin/luci PATH_INFO=/ SERVER_PROTOCOL=HTTP/1.1 /www/cgi-bin/luci 2>/dev/null'; }

before=$(base); sum=$(x 'cat /etc/config/luci /etc/sysupgrade.conf | md5sum')
inst status; check status_before_install_reports "$([ $rc -gt 0 ] && echo yes)" yes
check status_changes_nothing "$(x 'cat /etc/config/luci /etc/sysupgrade.conf | md5sum')" "$sum"
inst "apply --network Snowfield --link wan=Fibre --link wwan_4=4G"; check apply_ok "$rc|$(echo "$out" | tail -n 1)" "0|OK"
check apply_switches "$(base)" /luci-static/polarbear
check page_has_name "$(page | grep -c '<p>Snowfield</p>')" 1
check links_saved "$(x 'uci get luci.polarbear.links')" "wan=Fibre wwan_4=4G"
inst apply; check apply_again_keeps_settings "$rc|$(x 'uci get luci.polarbear.links')|$(x 'uci get luci.polarbear.network')|$(x 'uci get luci.polarbear.previous')" "0|wan=Fibre wwan_4=4G|Snowfield|$before"
check kept_by_backups_once "$(x 'grep -cE "polarbear|polaris|blackforest|village|starlit" /etc/sysupgrade.conf')" 11
# the second look: chosen by name, kept by a later apply, and LuCI's own list knows both
inst "apply --look polaris"; check polaris_in_use "$rc|$(base)|$(page | grep -c 'polaris/sky.js')" "0|/luci-static/polaris|1"
inst apply; check look_is_kept "$rc|$(base)|$(x 'uci get luci.polarbear.previous')" "0|/luci-static/polaris|$before"
check all_listed "$(x 'uci get luci.themes.Polarbear; uci get luci.themes.Polaris; uci get luci.themes.BlackForest; uci get luci.themes.Village; uci get luci.themes.Starlit' | tr '\n' ' ')" "/luci-static/polarbear /luci-static/polaris /luci-static/blackforest /luci-static/village /luci-static/starlit "
inst "apply --look blackforest"; check forest_in_use "$rc|$(base)|$(page | grep -c 'blackforest/forest.js')|$(page | grep -c 'sky.js')" "0|/luci-static/blackforest|1|0"
inst "apply --look polaris"; check polaris_has_no_forest "$rc|$(page | grep -c 'forest.js')" "0|0"
inst "apply --look village"; check village_in_use "$rc|$(base)|$(page | grep -cE 'village/(paint|village).js')|$(page | grep -c 'polaris/sky-data.js')|$(page | grep -c 'forest.js')" "0|/luci-static/village|2|1|0"
SCRIPTS='for f in $(REQUEST_METHOD=GET SCRIPT_NAME=/cgi-bin/luci PATH_INFO=/ SERVER_PROTOCOL=HTTP/1.1 /www/cgi-bin/luci 2>/dev/null | grep -o "/luci-static/[^\"?]*\.js"); do [ -s "/www$f" ] || echo "missing $f"; done'
check village_scripts_are_there "$(x "$SCRIPTS")" ""
# the fifth look: its own sky first, then the forest it shares with Black Forest
inst "apply --look starlit"; check starlit_in_use "$rc|$(base)|$(page | grep -oE '(starlit/starlit|blackforest/forest|sky-data|village/village).js' | tr '\n' ' ')" "0|/luci-static/starlit|starlit/starlit.js blackforest/forest.js "
check starlit_scripts_are_there "$(x "$SCRIPTS")" ""
check pc_tools_stay_home "$(x 'ls /www/luci-static/polaris | grep -c py')" 0
inst "apply --look polaris"
inst "apply --look nonsense"; check bad_look_refused "$rc|$(base)" "1|/luci-static/polaris"
inst "apply --look polarbear"; check back_to_polarbear "$rc|$(base)|$(page | grep -c 'sky.js')" "0|/luci-static/polarbear|0"
# names are shown as text, never as markup
x 'uci set luci.polarbear.network="<b>x</b>"; uci commit luci'; check name_is_escaped "$(page | grep -c '<b>x</b>')" 0
# a broken template must never leave the owner without a page
x 'echo "{% this is not ucode %}" >> /root/theme/templates/sysauth.ut'; inst apply
check broken_theme_refused "$([ $rc -ne 0 ] && echo "$out" | grep -c "doesn't render")" 1
check broken_theme_switches_back "$(base)" "$before"
check stock_page_works "$(page | grep -c 'name="luci_password"')" 1
$D cp "$HERE/templates/sysauth.ut" $C:/root/theme/templates/sysauth.ut
inst apply; check repaired_theme_installs "$rc|$(base)" "0|/luci-static/polarbear"
inst rollback; check rollback_ok "$rc|$(base)" "0|$before"
check rollback_removes_files "$(x 'ls -d /www/luci-static/pola* /www/luci-static/blackforest /www/luci-static/village /www/luci-static/starlit /usr/share/ucode/luci/template/themes/pola* /usr/share/ucode/luci/template/themes/blackforest /usr/share/ucode/luci/template/themes/village /usr/share/ucode/luci/template/themes/starlit /www/luci-static/resources/menu-polarbear.js 2>/dev/null | wc -l; grep -cE "pola|blackforest|village" /etc/sysupgrade.conf; uci show luci | grep -ciE "themes.(polar|black|village)"' | tr '\n' ' ')" "0 0 0 "
check rollback_page_works "$(page | grep -c 'name="luci_password"')" 1
x 'uci set luci.main.lang=en'; inst apply; check pending_edits_refused "$([ $rc -ne 0 ] && echo "$out" | grep -c 'uncommitted changes')" 1; x 'uci revert luci'
inst "apply --link nonsense"; check bad_link_refused "$rc" 1
x 'mv /www/luci-static/bootstrap /tmp/b'; inst apply; check needs_bootstrap "$rc|$(base)" "1|$before"
echo "theme install tests: $PASS passed, $FAIL failed"
[ "$FAIL" = 0 ]
