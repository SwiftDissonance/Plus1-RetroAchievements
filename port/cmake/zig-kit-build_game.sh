#!/bin/bash
# build_game.sh (in the Linux build kit; the Windows kit has
# build_game.ps1): builds InfinityPlus1 on this PC from the player's own EBOOT.BIN, with Zig and the
# prebuilt kit, for x86_64-linux-gnu.<glibc> (the kit's glibc.txt). No Python, no CMake.
#   build_game.sh --eboot <EBOOT.BIN> --zig <zig> --out <folder for InfinityPlus1> [--work <folder>] [--jobs N]
# --work (default <out>/build) gets gen/ (the game code, never shipped) and the objects; Zig's caches
# stay in it. --jobs: parallel compiles and the number of parts (default: this PC's processors).
#
# MIT License (see LICENSE at the repository root).
set -euo pipefail
KIT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
EBOOT= ZIG= OUT= WORK= JOBS=$(nproc 2>/dev/null || echo 4)
while [ $# -gt 0 ]; do
    case "$1" in
        --eboot) EBOOT="$2"; shift 2 ;;
        --zig) ZIG="$2"; shift 2 ;;
        --out) OUT="$2"; shift 2 ;;
        --work) WORK="$2"; shift 2 ;;
        --jobs) JOBS="$2"; shift 2 ;;
        *) echo "build_game.sh: unknown option $1" >&2; exit 2 ;;
    esac
done
[ -n "$EBOOT" ] && [ -n "$ZIG" ] && [ -n "$OUT" ] || { echo "usage: build_game.sh --eboot <EBOOT.BIN> --zig <zig> --out <folder> [--work <folder>] [--jobs N]" >&2; exit 2; }
[ "$JOBS" -ge 1 ] 2>/dev/null || JOBS=1
WORK="${WORK:-$OUT/build}"
TARGET="x86_64-linux-gnu.$(cat "$KIT/glibc.txt")"
mkdir -p "$OUT" "$WORK/gen" "$WORK/obj" "$WORK/zigcache"
export ZIG_GLOBAL_CACHE_DIR="$WORK/zigcache" ZIG_LOCAL_CACHE_DIR="$WORK/zigcache"
step() { local name=$1; shift; local t0=$SECONDS; "$@"; echo "$name: $((SECONDS - t0)) s"; }

emit() {   # 1. the game code, from the player's EBOOT
    rm -f "$WORK"/gen/*.c "$WORK"/gen/*.h
    local d="$KIT/inputs"
    "$KIT/bin/allegrexrecomp" emit "$EBOOT" "$WORK/gen" recomp --hooks "$d/hooks.txt" --fixes "$d/fixes.txt" \
        --switches "$d/switches.txt" --fps30 "$d/fps30.txt" --siteload "$d/siteload.txt" --hook-all --parts "$JOBS" > /dev/null
}
compile() {   # 2. compile it, JOBS at a time, the largest files first
    rm -f "$WORK"/obj/*.o
    ls -S "$WORK"/gen/*.c | xargs -P "$JOBS" -I{} sh -c \
        'f="$1"; b=$(basename "$f" .c); exec "$2" cc -target "$3" -std=gnu11 -O1 -DNDEBUG -I "$4/gen" -I "$5/include" -c "$f" -o "$4/obj/$b.o"' \
        _ {} "$ZIG" "$TARGET" "$WORK" "$KIT"
}
link() {   # 3. link with the kit's prebuilt code (link.rsp: paths relative to the kit folder)
    # -s: no debug information (the player needs none)
    (cd "$KIT" && "$ZIG" c++ -target "$TARGET" -O1 -s "$WORK"/obj/*.o @link.rsp -o "$OUT/InfinityPlus1")
    # the libraries the game loads from its own folder (SDL3, the ATRAC/H.264 decoder) and the licences
    cp "$KIT"/lib/*.so* "$OUT/"
    mkdir -p "$OUT/licenses" && cp "$KIT"/licenses/* "$OUT/licenses/"
}
step emit emit
step compile compile
step link link
echo "built: $OUT/InfinityPlus1"
