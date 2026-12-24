# Runs inside a Debian container (started by make-packages.sh): sources in on
# stdin, trunk/build/modemaudio out on stdout, everything else on stderr.
set -eu
exec 3>&1 1>&2
export DEBIAN_FRONTEND=noninteractive
mkdir -p /tmp/zlt; tar -x -C /tmp/zlt; cd /tmp/zlt
more=; [ "$TESTS" = 0 ] || more="gcc libc6-dev make python3 python3-websockets python3-numpy busybox"
apt-get -qq update
apt-get -qq install -y --no-install-recommends git ca-certificates file gcc-arm-linux-gnueabihf libc6-dev-armhf-cross $more >/dev/null
sh trunk/modemaudio/fetch-tinyalsa.sh
if [ "$TESTS" = 1 ]; then	# not as root: some tests take write permission away, and root ignores that
	useradd -m tester; chown -R tester /tmp/zlt
	su tester -c "make -C /tmp/zlt/trunk test"
	chown -R root /tmp/zlt
fi
sh trunk/build.sh modemaudio
cp trunk/modemaudio/tinyalsa/NOTICE trunk/build/NOTICE-tinyalsa
tar -c trunk/build/modemaudio trunk/build/NOTICE-tinyalsa >&3
