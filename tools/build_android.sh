#!/bin/bash
# build_android.sh: build/InfinityPlus1-Android.apk, the Android app. It has no game code and nothing of the game: the
# player adds both files from the setup on their PC (docs/android.md).
#
#   bash tools/build_android.sh [abi ...]           (default: arm64-v8a; x86_64 for an emulator)
#
# Needs cmake, ninja, a JDK (17 or newer) and zip, and under ANDROID_HOME the NDK, build tools and platform named below
# (sdkmanager gets them). The offline kit (deps/ or PSP2I_DEPS) has SDL3's source and the decoders'. No Gradle.
# The signature: PLUS1_ANDROID_KEY, a file with a private key and its certificate (PEM, as docs/BUILDING.md makes one);
# without it a key made on the spot, and the file is named -test: Android takes no update signed with another key.
# PLUS1_ANDROID_STANDIN=1 makes the app for tools/test_android.sh instead: it takes that test's disc, not the game's.
# Everything it writes is under build/ (PLUS1_ANDROID_OUT names another folder for the parts).
#
# MIT License (see LICENSE at the repository root).
set -euo pipefail
NDK_V=28.2.13676358 TOOLS_V=35.0.1 API=35 MIN=28
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${PLUS1_ANDROID_OUT:-$ROOT/build/android}"
[ "${PLUS1_ANDROID_STANDIN:-0}" = 0 ] || { OUT="$OUT-standin"; unset PLUS1_ANDROID_KEY; }
export PSP2I_DEPS="${PSP2I_DEPS:-$ROOT/deps}"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
NDK="$SDK/ndk/$NDK_V" BT="$SDK/build-tools/$TOOLS_V" JAR="$SDK/platforms/android-$API/android.jar"
for f in "$NDK/build/cmake/android.toolchain.cmake" "$BT/aapt2" "$JAR"; do
    [ -e "$f" ] || { echo "missing: $f
get it with: sdkmanager \"ndk;$NDK_V\" \"build-tools;$TOOLS_V\" \"platforms;android-$API\"" >&2; exit 1; }
done
for t in cmake ninja javac zip openssl; do command -v "$t" >/dev/null || { echo "missing: $t" >&2; exit 1; }; done
ABIS=("$@")
[ ${#ABIS[@]} -gt 0 ] || ABIS=(arm64-v8a)
V=$(tr -d '[:space:]' < "$ROOT/VERSION")
CODE=${V##*-RA}
[[ "$CODE" =~ ^[0-9]+$ ]] || CODE=1
t0=$SECONDS

P="$OUT/package"                                       # what goes in, made anew
[ ! -d "$P" ] || rm -r "$P"
mkdir -p "$P/assets/licenses" "$OUT/java/gen" "$OUT/res"
for abi in "${ABIS[@]}"; do
    echo "== The libraries, $abi"
    B="$OUT/$abi"
    cmake -S "$ROOT/port" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-$MIN -DANDROID_STL=c++_static -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON \
        -DPSP2I_PROD=ON -DPSP2I_PROD_DIR= -DPSP2I_GEN_DIR="$ROOT/port/nogame/gen" -DPSP2I_STAND_IN="${PLUS1_ANDROID_STANDIN:-0}" > "$B.configure.log" 2>&1 || { tail -30 "$B.configure.log"; exit 1; }
    ninja -C "$B" psp2i > "$B.build.log" 2>&1 || { grep -E "error|undefined|FAILED" "$B.build.log" | head -40; exit 1; }
    mkdir -p "$P/lib/$abi"
    for n in libplus1.so libSDL3.so libpsp2i_atrac.so; do
        f=$(find "$B" -name "$n" -not -path "*/package/*" | head -1)
        [ -n "$f" ] || { echo "no $n was built" >&2; exit 1; }
        "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" --strip-unneeded "$f" -o "$P/lib/$abi/$n"
    done
    cp "$B/abi.txt" "$P/assets/"
    cp "$B"/licenses/* "$P/assets/licenses/"
done

echo "== The app"
SDLSRC=$(dirname "$(find "$OUT/${ABIS[0]}/_deps/sdl3-src" -name android-project | head -1)")/android-project/app/src/main/java
"$BT/aapt2" compile --dir "$ROOT/port/android/res" -o "$OUT/res/all.zip"
mkdir -p "$OUT/icon/drawable"
cp "$ROOT/asset/icon_source.png" "$OUT/icon/drawable/icon.png"
"$BT/aapt2" compile "$OUT/icon/drawable/icon.png" -o "$OUT/res"
"$BT/aapt2" link -I "$JAR" --manifest "$ROOT/port/android/AndroidManifest.xml" --version-code "$CODE" --version-name "$V" \
    --java "$OUT/java/gen" -A "$P/assets" -o "$OUT/base.apk" "$OUT/res/all.zip" "$OUT/res/drawable_icon.png.flat"
C="$OUT/classes"
[ ! -d "$C" ] || rm -r "$C"
mkdir -p "$C"
find "$SDLSRC" "$ROOT/port/android/java" "$OUT/java/gen" -name '*.java' > "$OUT/java/files"
javac -nowarn -Xlint:-options -source 11 -target 11 -encoding UTF-8 -classpath "$JAR" -d "$C" "@$OUT/java/files" 2> "$OUT/javac.log" || { cat "$OUT/javac.log"; exit 1; }
find "$C" -name '*.class' > "$OUT/java/classes"
"$BT/d8" --release --min-api $MIN --lib "$JAR" --output "$P" "@$OUT/java/classes"
(cd "$P" && zip -q -0 -r "$OUT/base.apk" lib && zip -q "$OUT/base.apk" classes.dex)      # the libraries as they are: used from inside
"$BT/zipalign" -P 16 -f 4 "$OUT/base.apk" "$OUT/aligned.apk"

NAME=InfinityPlus1-Android.apk KEY="${PLUS1_ANDROID_KEY:-}"
if [ -z "$KEY" ]; then
    NAME=InfinityPlus1-Android-test.apk KEY="$OUT/test_key.pem"
    [ -f "$KEY" ] || openssl req -x509 -newkey rsa:3072 -nodes -days 10000 -subj "/CN=InfinityPlus1 test" -keyout "$KEY" -out "$KEY.crt" 2>/dev/null
    [ ! -f "$KEY.crt" ] || { cat "$KEY.crt" >> "$KEY"; rm "$KEY.crt"; }
fi
[ "${PLUS1_ANDROID_STANDIN:-0}" = 0 ] || NAME=InfinityPlus1-Android-standin.apk
umask 077
openssl pkcs8 -topk8 -nocrypt -outform DER -in "$KEY" -out "$OUT/key.pk8"
openssl x509 -in "$KEY" -out "$OUT/key.crt"
mkdir -p "$ROOT/build"
"$BT/apksigner" sign --key "$OUT/key.pk8" --cert "$OUT/key.crt" --out "$ROOT/build/$NAME" "$OUT/aligned.apk"
rm -f "$OUT/key.pk8" "$ROOT/build/$NAME.idsig"
umask 022
chmod 644 "$ROOT/build/$NAME"
"$BT/apksigner" verify --print-certs "$ROOT/build/$NAME" | grep "SHA-256" | head -1
(cd "$ROOT/build" && sha256sum "$NAME" > "$NAME.sha256")
echo "Done in $((SECONDS - t0)) s: $ROOT/build/$NAME ($(du -h "$ROOT/build/$NAME" | cut -f1)), game file id $(cat "$P/assets/abi.txt")"
