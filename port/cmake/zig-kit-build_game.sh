#!/bin/bash
# build_game.sh (in the Linux build kit; the Windows kit has
# build_game.ps1): builds InfinityPlus1 on this PC from the player's own EBOOT.BIN, with Zig and the
# prebuilt kit, for x86_64-linux-gnu.<glibc> (the kit's glibc.txt). No Python, no CMake.
#   build_game.sh --eboot <EBOOT.BIN> --zig <zig> --out <folder for InfinityPlus1> [--work <folder>] [--jobs N]
# --work (default <out>/build) gets gen/ (the game code, never shipped) and the objects; Zig's caches
# stay in it. --jobs: how many compiles run at once (default: as many as fit in the memory free right
# now, at most this PC's threads). A compile that dies is done again, one at a time.
#
# MIT License (see LICENSE at the repository root).
set -euo pipefail
KIT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
EBOOT= ZIG= OUT= WORK= JOBS=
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
[ -z "$JOBS" ] || [ "$JOBS" -ge 1 ] 2>/dev/null || JOBS=1
THREADS=$(nproc 2>/dev/null || echo 4)
PARTS=$((THREADS < 12 ? 12 : THREADS > 32 ? 32 : THREADS))   # small parts need less memory each
# Compiling one file of a 12-part build (zig and its clang helper together) takes up to about 1.8 GB, two
# of the files 2.1 and 2.7 GB. So JOB_MB for each, after KEEP_MB left for the system.
JOB_MB=1792 KEEP_MB=1536
WORK="${WORK:-$OUT/build}"
TARGET="x86_64-linux-gnu.$(cat "$KIT/glibc.txt")"
mkdir -p "$OUT" "$WORK/gen" "$WORK/obj" "$WORK/zigcache"
export ZIG_GLOBAL_CACHE_DIR="$WORK/zigcache" ZIG_LOCAL_CACHE_DIR="$WORK/zigcache"
step() { local name=$1; shift; local t0=$SECONDS; "$@"; echo "$name: $((SECONDS - t0)) s"; }

emit() {   # 1. the game code, from the player's EBOOT
    rm -f "$WORK"/gen/*.c "$WORK"/gen/*.h
    local d="$KIT/inputs"
    "$KIT/bin/allegrexrecomp" emit "$EBOOT" "$WORK/gen" recomp --hooks "$d/hooks.txt" --fixes "$d/fixes.txt" \
        --switches "$d/switches.txt" --fps30 "$d/fps30.txt" --siteload "$d/siteload.txt" --hook-all --parts "$PARTS" > /dev/null
}
cc_one() {   # <file.c>: its .o appears only when it is whole
    local b; b=$(basename "$1" .c)
    "$ZIG" cc -target "$TARGET" -std=gnu11 -O1 -DNDEBUG -I "$WORK/gen" -I "$KIT/include" -c "$1" -o "$WORK/obj/$b.part" &&
        mv "$WORK/obj/$b.part" "$WORK/obj/$b.o"
}
missing() {   # the files without an object, the largest first
    local f
    ls -S "$WORK"/gen/*.c | while IFS= read -r f; do [ -f "$WORK/obj/$(basename "$f" .c).o" ] || echo "$f"; done
}
free_mb() {   # the memory free right now
    local k v _
    while read -r k v _; do [ "$k" != MemAvailable: ] || { echo $((v / 1024)); return; }; done < /proc/meminfo
    echo 0
}
compile() {   # 2. compile it, JOBS at a time, the largest files first
    rm -f "$WORK"/obj/*
    local free jobs=$JOBS f left
    free=$(free_mb)
    if [ -z "$jobs" ]; then
        jobs=$(((free - KEEP_MB) / JOB_MB))
        [ "$jobs" -le "$THREADS" ] || jobs=$THREADS
        [ "$jobs" -ge 1 ] || jobs=1
    fi
    echo "$THREADS threads, $((free / 1024)).$((free % 1024 * 10 / 1024)) GB of memory free: $jobs at a time"
    export -f cc_one
    export ZIG TARGET WORK KIT
    # a compile that dies does not stop the others: bash passes on an exit code, not the signal
    missing | tr '\n' '\0' | xargs -0 -P "$jobs" -I{} "$BASH" -c 'cc_one "$1"; exit $?' _ {} || true
    left=$(missing)
    [ -n "$left" ] || return 0
    echo "$(echo "$left" | wc -l) of the files did not compile: doing them again, one at a time"
    while IFS= read -r f; do
        cc_one "$f" < /dev/null || {
            echo "Compiling $(basename "$f") failed again. This PC probably ran out of memory:"
            echo "close other programs (or restart the PC) and run the setup again."
            return 1
        }
    done <<< "$left"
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
