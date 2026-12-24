# Runs inside OpenWrt's SDK container (started by make-packages.sh): sources in
# on stdin, the finished packages out on stdout, everything else on stderr.
set -eu
exec 3>&1 1>&2
export SDK=/builder
mkdir -p /tmp/zlt /tmp/out; tar -x -C /tmp/zlt; cd /tmp/zlt
sh fxs/slicctl/fetch-vpapi.sh
sh fxs/build.sh
sh trunk/build.sh package
cp fxs/build/*.apk trunk/build/*.apk /tmp/out/
cd /tmp/out
{
	echo "OpenWrt $RELEASE, ramips/mt7621, kernel $(ls -d /builder/build_dir/target-*/linux-ramips_mt7621/linux-[0-9]* | sed 's|.*/linux-||' | head -n 1)"
	echo "Built $(date -u '+%Y-%m-%d %H:%M') UTC"
	echo "slic-fxs contains Microsemi's VP-API-II, which has no licence to pass on: keep that package for yourself."
} > BUILD-INFO.txt
sha256sum *.apk BUILD-INFO.txt > SHA256SUMS
tar -c . >&3
