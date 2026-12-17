#!/bin/sh
# Fetch tinyalsa (pinned) into ./tinyalsa. Re-run any time.
set -e
cd "$(dirname "$0")"
REPO=https://github.com/tinyalsa/tinyalsa
COMMIT=0310596

if [ ! -d tinyalsa/.git ]; then
	git clone -q "$REPO" tinyalsa
fi
git -C tinyalsa checkout -q "$COMMIT"
echo "tinyalsa ready in $(pwd)/tinyalsa at $COMMIT"
