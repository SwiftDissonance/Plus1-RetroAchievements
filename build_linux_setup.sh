#!/bin/bash
# build_linux_setup.sh: build/InfinityPlus1-Setup-linux.sh, the setup for Linux and the Steam Deck
# (the Windows setup is build_setup_exe.bat).
#
#   bash build_linux_setup.sh                       (on Linux, or: wsl -d Ubuntu-24.04 -- bash build_linux_setup.sh)
#   bash build_linux_setup.sh nogame                the same setup without an EBOOT, as GitHub builds it: the hash comes
#                                                   from installer/code_hash.txt, port/nogame/gen stands in for the game's code
#
# One self-extracting file: installer/linux_sh_header.sh, then a tar.xz of
#   InfinityPlus1-Setup, libSDL3.so.0     the setup window (installer/setup_linux.c), built with Zig
#   payload/manifest.txt                  the EBOOT code region and hash the kit was made from
#   payload/kit/                          the Linux build kit (step 4)
#   payload/zig-x86_64-linux-<v>.tar.xz   Zig, as the offline kit has it
#   payload/files/                        README.md, LICENSE, PROVENANCE.md, docs/, licenses/README.txt,
#                                         keys/README.txt, server/, icon.png
# No game code, no file made from the game. Downloads nothing: every file comes from this repository,
# the offline kit (deps/ or PSP2I_DEPS) and the distribution's cmake, ninja, gcc, tar and xz.
# PSP2I_EBOOT: the decrypted EBOOT the kit's code hash is taken from (default FinalBuild/EBOOT.BIN).
# Everything it writes is under build/linux-setup/ and build/InfinityPlus1-Setup-linux.sh (git-ignored).
#
# MIT License (see LICENSE at the repository root).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${PLUS1_SETUP_OUT:-$ROOT/build/linux-setup}"
export PSP2I_DEPS="${PSP2I_DEPS:-$ROOT/deps}"
EBOOT="${PSP2I_EBOOT:-$ROOT/FinalBuild/EBOOT.BIN}"
ZIGTAR=$(ls "$PSP2I_DEPS"/zig-x86_64-linux-*.tar.xz 2>/dev/null | head -1 || true)
NOGAME=0
case "${1:-}" in nogame) NOGAME=1 ;; "") ;; *) echo "unknown option $1" >&2; exit 2 ;; esac
[ "$NOGAME" = 1 ] || [ -f "$EBOOT" ] || { echo "no EBOOT: set PSP2I_EBOOT, or: build_linux_setup.sh nogame" >&2; exit 1; }
[ -n "$ZIGTAR" ] || { echo "no zig-x86_64-linux-*.tar.xz in $PSP2I_DEPS (the offline kit; cmake -P port/cmake/Deps.cmake fills it)" >&2; exit 1; }
for t in cmake ninja tar xz sha256sum; do command -v "$t" >/dev/null || { echo "missing: $t" >&2; exit 1; }; done
TOOLCHAIN="$ROOT/port/cmake/zig-linux-toolchain.cmake"
mkdir -p "$OUT"
t0=$SECONDS

GEN="$ROOT/port/nogame/gen"
if [ "$NOGAME" = 0 ]; then
echo "== 1/5 The game code, only to configure the build (never packed)"
cmake -S "$ROOT/psprecomp" -B "$OUT/psprecomp" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
ninja -C "$OUT/psprecomp" allegrexrecomp >/dev/null
mkdir -p "$OUT/gen"
(cd "$ROOT/port" && "$OUT/psprecomp/tools/allegrexrecomp/allegrexrecomp" emit "$EBOOT" "$OUT/gen" recomp --hooks hooks.txt --fixes fixes.txt \
    --switches switches.txt --fps30 fps30.txt --siteload siteload.txt --hook-all --parts 12 >/dev/null)
GEN="$OUT/gen"
fi

echo "== 2/5 The kit and the setup window, with Zig for glibc 2.28"
cmake -S "$ROOT/port" -B "$OUT/port" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DPSP2I_GEN_DIR="$GEN" \
    -DPSP2I_PROD=ON -DPSP2I_PROD_DIR= >/dev/null   # the players' build, as build_setup_exe.bat; nothing is copied into prod/ (the Windows setup packs it)
ninja -C "$OUT/port" psp2i_kit plus1_setup test_steam_shortcuts >/dev/null
"$OUT/port/test_steam_shortcuts" | tail -1

echo "== 3/5 The console server, with Zig"
cmake -S "$ROOT/server" -B "$OUT/server" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" >/dev/null
ninja -C "$OUT/server" psp2i-server psp2i-gamedata >/dev/null

echo "== 4/5 Staging"
S="$OUT/stage"
rm -rf "$S"
mkdir -p "$S/payload/files/docs/images" "$S/payload/files/licenses" "$S/payload/files/keys" "$S/payload/files/server"
install -m 755 "$OUT/port/InfinityPlus1-Setup" "$S/"
strip "$S/InfinityPlus1-Setup" 2>/dev/null || true
cp -L "$OUT/port/libSDL3.so.0" "$S/" 2>/dev/null || cp "$OUT/port/kit/lib/libSDL3.so.0" "$S/"
cp -r "$OUT/port/kit" "$S/payload/kit"
cp "$ZIGTAR" "$S/payload/"
# README.md and every file it links to, at the same paths (the Windows setup packs the same)
install -m 644 "$ROOT/README.md" "$ROOT/LICENSE" "$ROOT/PROVENANCE.md" "$S/payload/files/"
install -m 644 "$ROOT/docs/images/banner.png" "$S/payload/files/docs/images/"
install -m 644 "$ROOT/installer/licenses_README.txt" "$S/payload/files/licenses/README.txt"
for d in BUILDING server-admin operator-guide drop-table-rows SAVES TEXTURE_PACKS lockon movement multimode-direct retroachievements; do
    install -m 644 "$ROOT/docs/$d.md" "$S/payload/files/docs/"
done
install -m 644 "$ROOT/installer/keys_README.txt" "$S/payload/files/keys/README.txt"
install -m 755 "$OUT/server/infinityplus1-server" "$OUT/server/infinityplus1-gamedata" "$ROOT/tools/linux_server/stop-server.sh" "$S/payload/files/server/"
strip "$S/payload/files/server/infinityplus1-server" "$S/payload/files/server/infinityplus1-gamedata" 2>/dev/null || true
install -m 644 "$ROOT/asset/icon_source.png" "$S/payload/files/icon.png"
{
    if [ "$NOGAME" = 0 ]; then "$S/InfinityPlus1-Setup" --code-hash "$EBOOT"
    else printf 'code_lo=0x08804040\ncode_hi=0x08DFC170\ncode_hash=%s\n' "$(head -1 "$ROOT/installer/code_hash.txt" | tr -d '[:space:]')"; fi
    # the kit's own hash: a new kit means a rebuild on update (the setup compares this line, docs: setup_linux.c build_game)
    kithash=$(cd "$S/payload/kit" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum | cut -c1-8)
    echo "built=$(date -u +%Y-%m-%d) $(git -C "$ROOT" describe --always --dirty 2>/dev/null || echo dev) kit $kithash"
    echo "zig=$(basename "$ZIGTAR")"
} > "$S/payload/manifest.txt"
cat "$S/payload/manifest.txt"
echo "newest glibc: $(objdump -T "$S/InfinityPlus1-Setup" "$S/libSDL3.so.0" "$S/payload/files/server/infinityplus1-server" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)"

echo "== 5/5 Packing"
mkdir -p "$ROOT/build"   # a fresh checkout has none (with PLUS1_SETUP_OUT nothing else makes it)
SH="$ROOT/build/InfinityPlus1-Setup-linux.sh"
tar -C "$S" --owner=0 --group=0 --numeric-owner --sort=name -cf - . | xz -T0 -6 > "$OUT/payload.tar.xz"
HEAD="$OUT/header.sh"
sed "s/PAYLOAD_AT_/PAYLOAD_AT_PLACEHOLDER/" "$ROOT/installer/linux_sh_header.sh" > "$HEAD.in"
# the header's own length decides where the payload starts: a fixed-width number keeps it stable
n=$(( $(wc -c < "$HEAD.in") - $(printf 'PAYLOAD_AT_PLACEHOLDER' | wc -c) + 10 + 1 ))
sed "s/PAYLOAD_AT_PLACEHOLDER/$(printf '%010d' "$n")/" "$HEAD.in" > "$HEAD"
[ "$(wc -c < "$HEAD")" -eq $((n - 1)) ] || { echo "header length mismatch" >&2; exit 1; }
cat "$HEAD" "$OUT/payload.tar.xz" > "$SH"
chmod 755 "$SH"
(cd "$(dirname "$SH")" && sha256sum "$(basename "$SH")" > "$(basename "$SH").sha256")
echo "Done in $((SECONDS - t0)) s: $SH ($(du -h "$SH" | cut -f1))"
cat "$SH.sha256"
