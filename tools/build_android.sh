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
# PLUS1_ANDROID_FULL=1 also makes build/InfinityPlus1-Android-Full.apk, which builds the game file on the device: the
# same app with the recompiler and Zig's compiler in it (BuildService.java). For one ABI only.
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

FULL="${PLUS1_ANDROID_FULL:-0}"
[ "$FULL" = 0 ] || [ ${#ABIS[@]} = 1 ] || { echo "the full app is for one ABI" >&2; exit 1; }
P="$OUT/package"                                       # what goes in, made anew
[ ! -d "$P" ] || rm -r "$P"
mkdir -p "$P/assets/licenses" "$OUT/java/gen" "$OUT/res"
for abi in "${ABIS[@]}"; do
    echo "== The libraries, $abi"
    B="$OUT/$abi"
    cmake -S "$ROOT/port" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-$MIN -DANDROID_STL=c++_static -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON \
        -DPSP2I_PROD=ON -DPSP2I_PROD_DIR= -DPSP2I_GEN_DIR="$ROOT/port/nogame/gen" -DPSP2I_STAND_IN="${PLUS1_ANDROID_STANDIN:-0}" > "$B.configure.log" 2>&1 || { tail -30 "$B.configure.log"; exit 1; }
    ninja -C "$B" psp2i allegrexrecomp plus1_guard > "$B.build.log" 2>&1 || { grep -E "error|undefined|FAILED" "$B.build.log" | head -40; exit 1; }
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
"$BT/aapt2" link -I "$JAR" --manifest "$ROOT/port/android/AndroidManifest.xml" --java "$OUT/java/gen" -o "$OUT/base.apk" \
    "$OUT/res/all.zip" "$OUT/res/drawable_icon.png.flat"
C="$OUT/classes"
[ ! -d "$C" ] || rm -r "$C"
mkdir -p "$C"
find "$SDLSRC" "$ROOT/port/android/java" "$OUT/java/gen" -name '*.java' > "$OUT/java/files"
javac -nowarn -Xlint:-options -source 11 -target 11 -encoding UTF-8 -classpath "$JAR" -d "$C" "@$OUT/java/files" 2> "$OUT/javac.log" || { cat "$OUT/javac.log"; exit 1; }
find "$C" -name '*.class' > "$OUT/java/classes"
"$BT/d8" --release --min-api $MIN --lib "$JAR" --output "$P" "@$OUT/java/classes"

KEY="${PLUS1_ANDROID_KEY:-}" END=
if [ -z "$KEY" ]; then
    END=-test KEY="$OUT/test_key.pem"
    [ -f "$KEY" ] || openssl req -x509 -newkey rsa:3072 -nodes -days 10000 -subj "/CN=InfinityPlus1 test" -keyout "$KEY" -out "$KEY.crt" 2>/dev/null
    [ ! -f "$KEY.crt" ] || { cat "$KEY.crt" >> "$KEY"; rm "$KEY.crt"; }
fi
[ "${PLUS1_ANDROID_STANDIN:-0}" = 0 ] || END=-standin
mkdir -p "$ROOT/build"

apk() {   # <name> <manifest> <zip's options for the libraries>
    local name="$1$END.apk"
    "$BT/aapt2" link -I "$JAR" --manifest "$2" --version-code "$CODE" --version-name "$V" \
        -A "$P/assets" -o "$OUT/base.apk" "$OUT/res/all.zip" "$OUT/res/drawable_icon.png.flat"
    (cd "$P" && zip -q $3 -r "$OUT/base.apk" lib && zip -q "$OUT/base.apk" classes.dex)
    "$BT/zipalign" -P 16 -f 4 "$OUT/base.apk" "$OUT/aligned.apk"
    (umask 077; openssl pkcs8 -topk8 -nocrypt -outform DER -in "$KEY" -out "$OUT/key.pk8")
    openssl x509 -in "$KEY" -out "$OUT/key.crt"
    "$BT/apksigner" sign --key "$OUT/key.pk8" --cert "$OUT/key.crt" --out "$ROOT/build/$name" "$OUT/aligned.apk"
    rm -f "$OUT/key.pk8" "$ROOT/build/$name.idsig"
    "$BT/apksigner" verify --print-certs "$ROOT/build/$name" | grep "SHA-256" | head -1
    (cd "$ROOT/build" && sha256sum "$name" > "$name.sha256")
    echo "made $ROOT/build/$name ($(du -h "$ROOT/build/$name" | cut -f1))"
}

compiler() {   # what BuildService.java runs, and all it reads: into the package
    local abi=${ABIS[0]} arch tag sha url cpu a="$P/assets/compiler" z n f i
    case "$abi" in
    arm64-v8a) arch=aarch64 tag=manylinux_2_17_aarch64.manylinux2014_aarch64.musllinux_1_1_aarch64
        sha=b7c5f02fccd40f89b999ee16a1f5ddced56e6182370f8affe494bcf8a28cf07e url=91/72/bb7c4f098ba3e535fa2ebefd9f26327ba63fb0672562959255cb5dd37aff
        cpu="-target-cpu generic -target-feature +v8a -target-feature +fp-armv8 -target-feature +neon -target-abi aapcs -enable-tlsdesc -mframe-pointer=non-leaf" ;;
    x86_64) arch=x86_64 tag=manylinux_2_12_x86_64.manylinux2010_x86_64.musllinux_1_1_x86_64
        sha=ea6cc5d87b033cf0aedfbc8f9549a908cae6c50ac31f1698188fa48a74524b54 url=59/e3/2a34676370a11c36b7cd04ffb2439c1089c0530cf4b01408c77cf7f8d9c3
        cpu="-target-cpu x86-64 -mframe-pointer=all" ;;
    *) echo "no compiler for $abi" >&2; exit 1 ;;
    esac
    # Zig as its project packs it for Python: the same version the setups carry, one program that needs no library
    f="ziglang-0.17.1-py3-none-$tag.whl" z="$OUT/zig-$arch"
    mkdir -p "$PSP2I_DEPS"
    [ -f "$PSP2I_DEPS/$f" ] || curl -fsSL -o "$PSP2I_DEPS/$f.part" "https://files.pythonhosted.org/packages/$url/$f"
    [ ! -f "$PSP2I_DEPS/$f.part" ] || mv "$PSP2I_DEPS/$f.part" "$PSP2I_DEPS/$f"
    echo "$sha  $PSP2I_DEPS/$f" | sha256sum -c --quiet || { echo "$f is not the right file" >&2; exit 1; }
    [ -d "$z" ] || { mkdir -p "$z.part" && unzip -q -o "$PSP2I_DEPS/$f" -d "$z.part" && mv "$z.part" "$z"; }
    cp "$z/ziglang/zig" "$P/lib/$abi/libzig.so"
    for n in allegrexrecomp:recomp plus1_guard:guard; do
        "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" "$(find "$OUT/$abi" -name "${n%:*}" -type f | head -1)" -o "$P/lib/$abi/lib${n#*:}.so"
    done
    chmod 755 "$P/lib/$abi"/*.so
    cp "$z/ziglang/LICENSE" "$P/assets/licenses/zig-LICENSE.txt"
    cp "$z/ziglang/lib/libc/musl/COPYRIGHT" "$P/assets/licenses/musl-COPYRIGHT.txt"
    cp "$z/ziglang/lib/libcxx/LICENSE.TXT" "$P/assets/licenses/LLVM-LICENSE.txt"

    # the headers, only those the game's code comes to
    mkdir -p "$a/inputs" "$a/lib" "$a/include"
    for n in hooks fixes switches fps30 siteload; do cp "$ROOT/port/$n.txt" "$a/inputs/"; done
    cp -r "$ROOT/psprecomp/include/psprecomp" "$a/include/"
    printf '#include <psprecomp/%s.h>\n' recomp_rt dispatch vfpu hle > "$OUT/headers.c"
    local sys=("$z/ziglang/lib/include") d="$z/ziglang/lib/libc/include" opts=()
    sys+=("$d/$arch-linux-musl" "$d/generic-musl" "$d/${arch/x86_64/x86}-linux-any" "$d/any-linux-any")
    for f in "${sys[@]}"; do opts+=(-isystem "$f"); done
    "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" -target "$arch-linux-musl" -nostdinc "${opts[@]}" -I "$ROOT/psprecomp/include" \
        -D__ANDROID__ -DNDEBUG -std=gnu11 -M "$OUT/headers.c" | tr -d '\\' | tr ' ' '\n' | grep "^$z/" | sort -u > "$OUT/headers.txt"
    for i in "${!sys[@]}"; do
        mkdir -p "$a/sys$i"
        grep "^${sys[$i]}/" "$OUT/headers.txt" | while IFS= read -r f; do n="$a/sys$i/${f#"${sys[$i]}"/}"; mkdir -p "$(dirname "$n")"; cp "$f" "$n"; done || true
    done
    echo "void plus1_stub(void) {}" > "$OUT/stub.c"              # only their names count: where the game file finds its functions
    for n in plus1 c m; do "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" -target "$arch-linux-android$MIN" -nostdlib -shared -Wl,-soname,lib$n.so "$OUT/stub.c" -o "$a/lib/lib$n.so"; done

    # What "zig cc -O1" has its compiler do (zig cc -###; it says -O2 itself), less the debug information: the setups' code
    { printf '%s\n' clang -cc1 -triple $arch-unknown-linux-musl -O2 -emit-obj -disable-free -clear-ast-before-backend -disable-llvm-verifier \
        -discard-value-names -mrelocation-model pic -pic-level 2 -fhalf-no-semantic-interposition -ffp-contract=off -fno-rounding-math \
        -mconstructor-aliases -funwind-tables=2 $cpu -nostdsysteminc -nobuiltininc
      for i in "${!sys[@]}"; do printf '%s\n' -isystem "{cc}/sys$i"; done
      printf '%s\n' -D NDEBUG -D __ANDROID__ -I "{gen}" -I "{cc}/include" -std=gnu11 -ferror-limit 19 -fgnuc-version=4.2.1 \
        -vectorize-loops -vectorize-slp -x c "{in}" -o "{out}"; } > "$a/cc.txt"
    printf '%s\n' ld.lld -shared -Bsymbolic -soname plus1game.so -z max-page-size=16384 --no-as-needed --build-id=none --hash-style=both -s \
        "{objects}" "{cc}/lib/libplus1.so" "{cc}/lib/libc.so" "{cc}/lib/libm.so" -o "{out}" > "$a/ld.txt"
    (cd "$a" && find . -type f ! -name files.txt | sed 's,^\./,,' | sort) > "$OUT/files.txt"
    mv "$OUT/files.txt" "$a/files.txt"
}

apk InfinityPlus1-Android "$ROOT/port/android/AndroidManifest.xml" -0           # the libraries as they are: used from inside
if [ "$FULL" != 0 ]; then
    compiler
    sed 's/android:extractNativeLibs="false"/android:extractNativeLibs="true"/' "$ROOT/port/android/AndroidManifest.xml" > "$OUT/AndroidManifest.xml"
    apk InfinityPlus1-Android-Full "$OUT/AndroidManifest.xml" -9                # taken out at the install: a program has to be a file
fi
echo "Done in $((SECONDS - t0)) s, game file id $(cat "$P/assets/abi.txt")"
