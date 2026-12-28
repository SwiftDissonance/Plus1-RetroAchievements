#!/bin/sh
# stop-server.sh [reason]: stop the InfinityPlus1 server running in this folder cleanly, through
# server_data/admin_inbox (docs/server-admin.md, "Your own program"): the players are told, and
# accounts and held mail are written. The systemd unit runs it as ExecStop.
# Run it from the server's folder, or set PLUS1_DIR. PLUS1_WAIT: seconds to wait (default 20).
cd "${PLUS1_DIR:-$(dirname "$0")}" || exit 1
reason="${*:-The server is stopping.}"
inbox=server_data/admin_inbox
mkdir -p "$inbox" || exit 1
id="stop-$$"
printf '/shutdown %s\n' "$reason" > "$inbox/$id.tmp" && mv "$inbox/$id.tmp" "$inbox/$id.cmd" || exit 1
# The server reads the inbox every second and deletes the .cmd file once it has run it.
i=0
while [ -e "$inbox/$id.cmd" ] && [ "$i" -lt "${PLUS1_WAIT:-20}" ]; do sleep 1; i=$((i + 1)); done
if [ -e "$inbox/$id.cmd" ]; then
    rm -f "$inbox/$id.cmd"
    echo "stop-server.sh: the server did not read $inbox (is it running in $(pwd)?)" >&2
    exit 1
fi
rm -f "$inbox/$id.out"
# systemd: give the server a moment to end on its own before the unit's own stop goes on.
[ -n "$MAINPID" ] && while kill -0 "$MAINPID" 2>/dev/null && [ "$i" -lt "${PLUS1_WAIT:-20}" ]; do sleep 1; i=$((i + 1)); done
exit 0
