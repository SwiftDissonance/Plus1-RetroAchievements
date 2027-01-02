#!/bin/bash
# test_android.sh <kit> <zig>: the Android app in an emulator, on a stand-in for the game (test_android.py). <kit>: what
# psp2i_kit makes (any platform's has the same Android part). Needs an emulator that runs already, one that lets adb be
# root (an image without Google Play), x86_64, 1600 x 720 and lying on its side, and what build_android.sh needs.
# Screenshots: build/android-test/.
#
# MIT License (see LICENSE at the repository root).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KIT="$(cd "$1" && pwd)" ZIG="$(realpath "$2")" W="$ROOT/build/android-test"
PKG=io.github.swiftdissonance.plus1
IN=/data/data/$PKG/files OUT=/sdcard/Android/data/$PKG/files
mkdir -p "$W"
fail() { echo "FAILED: $*"; shot failed; adb shell "tail -60 $OUT/logs/console_log.txt" || true
         adb logcat -d -v brief | grep -E "SDL|plus1|AndroidRuntime|DEBUG|linker" | tail -60; exit 1; }
shot() { adb exec-out screencap -p > "$W/$1.png"; }
game() { adb shell pidof $PKG:game | tr -d '\r' || true; }
until_ok() { local n=$1 what=$2; shift 2; for ((; n > 0; n--)); do "$@" > /dev/null 2>&1 && { echo "ok: $what"; return; }; sleep 1; done; fail "$what"; }
logged() { adb shell "grep -q '$1' $OUT/logs/console_log.txt"; }
text() { adb exec-out uiautomator dump /dev/tty 2>/dev/null | grep -q "$1"; }
press() {                                                # the button with this text
    local p a b c d n
    for n in 1 2 3; do
        p=$(adb exec-out uiautomator dump /dev/tty 2>/dev/null | grep -o "text=\"$1\"[^>]*bounds=\"[^\"]*\"" | sed 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]"/\1 \2 \3 \4/' | head -1)
        [ -z "$p" ] || break
        adb shell input swipe 1500 600 1500 200 300; sleep 1      # further down
    done
    [ -n "$p" ] || fail "no button: $1"
    read -r a b c d <<< "$p"
    tap $(((a + c) / 2)) $(((b + d) / 2))
}
running() { [ -n "$(game)" ]; }
tap() { adb shell input tap "$1" "$2"; sleep 2; }

echo "== The stand-ins"
python3 "$ROOT/tools/test_android.py" "$W"
"$ZIG" cc -target x86_64-linux-musl -fPIC -D__ANDROID__ -fsigned-char -ffp-contract=off -std=gnu11 -O1 -DNDEBUG -I "$KIT/include" -c "$W/game.c" -o "$W/game.o"
echo "void plus1_stub(void) {}" > "$W/stub.c"
for n in plus1 c m; do "$ZIG" cc -target x86_64-linux-musl -nostdlib -shared -Wl,-soname,lib$n.so "$W/stub.c" -o "$W/lib$n.so"; done
"$ZIG" ld.lld -shared -Bsymbolic -soname plus1game.so -z max-page-size=16384 --no-as-needed --build-id=none --hash-style=both -s \
    "$W/game.o" "$W/libplus1.so" "$W/libc.so" "$W/libm.so" -o "$W/game.plus1"
printf '%-63s\n' "PLUS1GAME1 $(cat "$KIT/android/abi.txt")" >> "$W/game.plus1"
PLUS1_ANDROID_STANDIN=1 PLUS1_ANDROID_FULL=1 bash "$ROOT/tools/build_android.sh" x86_64

echo "== The app on Android $(adb shell getprop ro.build.version.release)"
adb root > /dev/null; sleep 3; adb wait-for-device
adb uninstall $PKG > /dev/null 2>&1 || true
adb install "$ROOT/build/InfinityPlus1-Android-standin.apk"
adb shell settings put secure immersive_mode_confirmations confirmed      # its "Got it" is over a new app's first full screen
adb logcat -c
adb shell am start -W -n $PKG/.SetupActivity
until_ok 30 "the start screen asks for the files" text "Choose the game file"
shot start
adb shell am force-stop $PKG
adb push "$W/game.plus1" "$W/disc.iso" /data/local/tmp/
adb shell "cp /data/local/tmp/game.plus1 /data/local/tmp/disc.iso $IN/ && chown \$(stat -c %u:%g $IN) $IN/* && restorecon -R $IN && chmod 400 $IN/*"
adb shell am start -W -n $PKG/.SetupActivity
until_ok 30 "both files are there, and fit" text "✓  Game file"
shot files
at=$(adb exec-out uiautomator dump /dev/tty 2>/dev/null | grep -o 'text="Play"[^>]*bounds="[^"]*"' | sed 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]"/\1 \2 \3 \4/')
read -r x0 y0 x1 y1 <<< "$at"
tap $(((x0 + x1) / 2)) $(((y0 + y1) / 2))
until_ok 60 "OpenGL ES" logged "renderer: OpenGL"
until_ok 20 "sound" logged "audio: playing through SDL3"
until_ok 20 "the game's code runs" logged "starting module_start"
sleep 5
shot game

echo "== The menu"
first=$(game)
tap 800 37; tap 340 246; tap 1060 224             # MENU, Network, Account
shot typing
adb shell input text PlayerOne; sleep 2
adb shell input keyevent ENTER; sleep 2
shot typed
until_ok 20 "a name typed on the phone's keyboard" adb shell "grep -q PlayerOne $OUT/Plus1*.ini"
tap 340 410; sleep 8                              # Updates: asks GitHub
shot updates
until_ok 20 "GitHub answers" adb shell "grep '\[update\]' $OUT/logs/game_log.txt | grep -vq 'asking\|failed'"
adb shell input keyevent BACK; sleep 1
adb shell input keyevent HOME; sleep 3
adb shell am start -n $PKG/.SetupActivity > /dev/null; sleep 4
[ "$(game)" = "$first" ] || fail "the game goes on after Home"
tap $(((x0 + x1) / 2)) $(((y0 + y1) / 2)); sleep 3
shot back
tap 340 452; tap 340 452                          # Restart game, twice
again() { local p; p=$(game); [ -n "$p" ] && [ "$p" != "$first" ]; }
until_ok 40 "Restart game" again
sleep 12
tap 800 37; tap 340 494; tap 340 494              # Quit game
over() { [ -z "$(game)" ]; }
until_ok 30 "Quit game" over
echo "== The full app: the game file made on the device"
adb install -r "$ROOT/build/InfinityPlus1-Android-Full-standin.apk"
adb shell rm "$IN/game.plus1" "$OUT/logs/console_log.txt"
adb shell am start -W -n $PKG/.SetupActivity
until_ok 30 "it offers to build" text "Build the game"
shot full
adb shell pm grant $PKG android.permission.POST_NOTIFICATIONS    # else Android asks
press "Build the game"
pieces() { [ "$(adb shell "ls $IN/build/obj 2>/dev/null | grep -c 'o$'" | tr -d '\r')" -ge 8 ]; }
until_ok 90 "the first pieces" pieces
shot building
press "Stop building"
halted() { adb shell "tail -1 $OUT/logs/build_log.txt" | grep -q "stopped"; }
until_ok 20 "it stops" halted
adb shell cat "$OUT/logs/build_log.txt"
sleep 2
press "Build the game"
built() { adb shell "tail -1 $OUT/logs/build_log.txt" | grep -q "done"; }
until_ok 120 "the build, from there on" built
adb shell cat "$OUT/logs/build_log.txt"
grep_to_do=$(adb shell "grep 'to do' $OUT/logs/build_log.txt")
[[ "$grep_to_do" != *"98 to do"* ]] || fail "it did not go on from the finished pieces"
until_ok 20 "it fits" text "✓  Game file"
shot built
tap $(((x0 + x1) / 2)) $(((y0 + y1) / 2))
until_ok 60 "the game's code runs" logged "starting module_start"
until_ok 30 "and returns, as the stand-in does" over
adb logcat -d -v brief | grep -E "FATAL EXCEPTION|System.err.*(Error|Exception)|Fatal signal" && fail "errors in the log"
echo "== All of it works"
