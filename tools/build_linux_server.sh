#!/bin/bash
# build_linux_server.sh: the Linux server archive.
#
#   bash tools/build_linux_server.sh            (on Linux, from anywhere)
#   wsl -d Ubuntu-24.04 -- bash tools/build_linux_server.sh    (from Windows, in the repository)
#
# Builds infinityplus1-server and infinityplus1-gamedata (Release) and packs
#   build/linux/InfinityPlus1-server-linux-x86_64-<version>.tar.gz  (+ .sha256)
# with the docs the Windows setup ships, the licences and tools/linux_server/ (README.md and its
# banner, the systemd unit, the stop script). Downloads nothing: it needs cmake, Zig from the offline kit (or gcc/clang: ZIG=off or CC=)
# and ninja or make, from the distribution. VERSION= names the archive (default: git describe,
# else "dev"). Everything it writes is under build/linux/ (git-ignored).
#
# MIT License (see LICENSE at the repository root).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/linux"
BUILD="$OUT/build"
NAME=InfinityPlus1-server
STAGE="$OUT/stage/$NAME"

for t in cmake tar sha256sum objdump; do
    command -v "$t" >/dev/null || { echo "missing: $t (install it from your distribution)" >&2; exit 1; }
done
GEN=()
command -v ninja >/dev/null && GEN=(-G Ninja)
[ "$(uname -m)" = x86_64 ] || echo "note: building on $(uname -m), not x86_64: the archive is named after this machine" >&2
ARCH="$(uname -m)"
if [ -z "${VERSION:-}" ]; then
    VERSION="$(git -C "$ROOT" describe --always --dirty 2>/dev/null || true)"
    VERSION="${VERSION:-dev}"
fi

echo "== 1/3 Build (Release) in $BUILD"
# The compiler: by default Zig for x86_64-linux-gnu.2.28 (port/cmake/zig-linux-toolchain.cmake), so the
# archive runs on glibc 2.28 and newer whatever distribution builds it; Zig comes from the offline kit
# (deps/zig-x86_64-linux-<version>.tar.xz, or PSP2I_DEPS) or PSP2I_ZIG. ZIG=off, or CC=, or no Zig in
# the kit: the distribution's compiler (the archive then needs that distribution's glibc or newer).
KIT="${PSP2I_DEPS:-$ROOT/deps}"
TOOLCHAIN=()
if [ "${ZIG:-on}" != off ] && [ -z "${CC:-}" ] && { [ -n "${PSP2I_ZIG:-}" ] || ls "$KIT"/zig-x86_64-linux-*.tar.xz >/dev/null 2>&1; }; then
    export PSP2I_DEPS="$KIT"
    TOOLCHAIN=(-DCMAKE_TOOLCHAIN_FILE="$ROOT/port/cmake/zig-linux-toolchain.cmake")
    [ -f "$BUILD/CMakeCache.txt" ] && ! grep -q zig-linux-toolchain "$BUILD/CMakeCache.txt" && rm -rf "$BUILD"
    echo "compiler: Zig, for glibc ${PSP2I_GLIBC:-2.28}"
else
    [ -f "$BUILD/CMakeCache.txt" ] && grep -q zig-linux-toolchain "$BUILD/CMakeCache.txt" && rm -rf "$BUILD"
    echo "compiler: the distribution's (${CC:-cc})"
fi
cmake -S "$ROOT/server" -B "$BUILD" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release "${TOOLCHAIN[@]}" ${CC:+-DCMAKE_C_COMPILER="$CC"} >/dev/null
cmake --build "$BUILD" --target psp2i-server psp2i-gamedata

echo "== 2/3 Stage in $STAGE"
rm -rf "$OUT/stage"
mkdir -p "$STAGE/docs/images" "$STAGE/licenses"
install -m 755 "$BUILD/infinityplus1-server" "$BUILD/infinityplus1-gamedata" "$STAGE/"
strip "$STAGE/infinityplus1-server" "$STAGE/infinityplus1-gamedata" 2>/dev/null || true
install -m 755 "$ROOT/tools/linux_server/stop-server.sh" "$STAGE/"
install -m 644 "$ROOT/tools/linux_server/README.md" "$ROOT/tools/linux_server/infinityplus1-server.service" "$STAGE/"
# The docs for players and server owners: the same 9 as the Windows setup (build_setup_exe.bat).
for d in server-admin operator-guide drop-table-rows SAVES TEXTURE_PACKS lockon movement multimode-direct retroachievements; do
    install -m 644 "$ROOT/docs/$d.md" "$STAGE/docs/"
done
install -m 644 "$ROOT/docs/images/banner.png" "$STAGE/docs/images/"   # the README's banner
# The licences of what is linked in: ours, ENet, stb_image. glibc is the system's (not shipped).
install -m 644 "$ROOT/LICENSE" "$STAGE/licenses/InfinityPlus1-LICENSE.txt"
install -m 644 "$ROOT/net/enet/LICENSE" "$STAGE/licenses/enet-LICENSE.txt"
install -m 644 "$ROOT/port/third_party/stb/LICENSE" "$STAGE/licenses/stb-LICENSE.txt"
# Built with Zig: its runtime code (compiler-rt) is linked in, under Zig's licence.
ZLIC=$(ls "$BUILD"/zig-kit/zig-x86_64-linux-*/LICENSE 2>/dev/null | head -1)
if [ ${#TOOLCHAIN[@]} -gt 0 ] && [ -n "$ZLIC" ]; then install -m 644 "$ZLIC" "$STAGE/licenses/zig-LICENSE.txt"; fi

# The oldest glibc the programs need: the newest GLIBC_x.y symbol version they ask for.
GLIBC="$(objdump -T "$STAGE/infinityplus1-server" "$STAGE/infinityplus1-gamedata" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)"
echo "needs: ${GLIBC/_/ } or newer; libraries: $(objdump -p "$STAGE/infinityplus1-server" | awk '/NEEDED/ {printf "%s ", $2}')"

echo "== 3/3 Pack"
TGZ="$OUT/$NAME-linux-$ARCH-$VERSION.tar.gz"
rm -f "$TGZ" "$TGZ.sha256"
tar -C "$OUT/stage" --owner=0 --group=0 --numeric-owner --sort=name -czf "$TGZ" "$NAME"
(cd "$OUT" && sha256sum "$(basename "$TGZ")" > "$(basename "$TGZ").sha256")
echo "Done: $TGZ ($(du -h "$TGZ" | cut -f1))"
cat "$TGZ.sha256"
