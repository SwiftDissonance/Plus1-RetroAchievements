#!/bin/sh
# InfinityPlus1 setup for Linux and the Steam Deck: one self-extracting file.
# Start it (double-click it, or: sh InfinityPlus1-Setup-linux.sh). It unpacks the setup into a
# temporary folder, opens the setup window, and removes that folder when the window closes.
# Nothing is downloaded. Options go to the setup (for scripts: --install --game ... --dir ...).
# If a double-click opens this file in a text editor instead: right-click it, Properties,
# Permissions, tick "Is executable", then double-click again (or run: sh <this file>).
set -e
SELF=$(readlink -f "$0")
DIR=$(dirname "$SELF")
T=$(mktemp -d "${TMPDIR:-/tmp}/infinityplus1-setup.XXXXXX")
trap 'rm -rf "$T"' EXIT INT TERM
echo "InfinityPlus1 setup: unpacking..."
tail -c +PAYLOAD_AT_ "$SELF" | tar -xJ -C "$T"
set +e
# the discs are looked for next to this file (PLUS1_SETUP_DIR, when set, names another folder)
PLUS1_SETUP_DIR="${PLUS1_SETUP_DIR:-$DIR}" PLUS1_RELAUNCH="$T/relaunch" "$T/InfinityPlus1-Setup" "$@"
r=$?
if [ -f "$T/relaunch" ]; then     # "Play", or an update is done: the game, in this very process (Steam goes on counting it)
    G=$(cat "$T/relaunch")
    rm -rf "$T"
    trap - EXIT INT TERM
    cd "$(dirname "$G")" && exec "$G"
fi
exit $r
