#!/bin/sh
# The house menu's voice clips against clips.txt: every name has a clip, no clip
# is without a name, and each has a sane size. BusyBox sh will do.
# VOICE_DIR and CLIPS override where the clips and the list are.
HERE=$(cd "$(dirname "$0")" && pwd)
VOICE_DIR=${VOICE_DIR:-$HERE/../housecall/voice}
CLIPS=${CLIPS:-$VOICE_DIR/clips.txt}

# 16000 bytes are one second
MIN=2400	# 0.15 s
MAX=320000	# 20 s
SUM_MAX=2500000	# 2.5 MB

fails=0
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }

[ -r "$CLIPS" ] || { echo "FAIL: can't read $CLIPS"; exit 1; }

sum=0
n=0
while IFS='|' read -r name text || [ -n "$name" ]; do
	[ -n "$name" ] || continue
	n=$((n + 1))
	f=$VOICE_DIR/$name.sln
	if [ ! -f "$f" ]; then
		fail "no clip for $name"
		continue
	fi
	size=$(($(wc -c < "$f")))
	[ $((size % 2)) -eq 0 ] || fail "$name.sln: odd number of bytes ($size)"
	[ "$size" -ge $MIN ] || fail "$name.sln: shorter than 0.15 s ($size bytes)"
	[ "$size" -le $MAX ] || fail "$name.sln: longer than 20 s ($size bytes)"
done < "$CLIPS"
[ "$n" -gt 0 ] || fail "no names in $CLIPS"

for name in $(cut -d'|' -f1 "$CLIPS" | sort | uniq -d); do
	fail "$name is listed twice in clips.txt"
done

# the sum counts every clip there is, named or not
for f in "$VOICE_DIR"/*.sln; do
	[ -f "$f" ] || continue
	name=${f##*/}
	name=${name%.sln}
	grep -q "^$name|" "$CLIPS" || fail "$name.sln has no name in clips.txt"
	sum=$((sum + $(wc -c < "$f")))
done
[ $sum -le $SUM_MAX ] || fail "all clips are $sum bytes, more than $SUM_MAX"

if [ $fails -ne 0 ]; then
	echo "voice_check_test: $fails failed"
	exit 1
fi
echo "voice_check_test: ok, $n clips, $sum bytes"
