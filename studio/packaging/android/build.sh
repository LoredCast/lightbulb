#!/bin/bash
# Builds and signs the Android app. Needs cmake, ninja, zip and a JDK (17 or 21).
#   ANDROID_SDK  SDK with build-tools and platforms     ANDROID_NDK  NDK r27 or newer
#   LB_KEYSTORE  signing key (created on first use; keep it, updates need the same key)
#   LB_KEYSTORE_PASS  its password (default: lightbulb)
#   LB_OUT       where the .apk goes (default: dist/)   LB_WORK      build folder
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
: "${ANDROID_SDK:?set ANDROID_SDK}" "${ANDROID_NDK:?set ANDROID_NDK}"
work=${LB_WORK:-$root/build/android}; out=${LB_OUT:-$root/dist}; abis=${LB_ABIS:-"arm64-v8a"}
key=${LB_KEYSTORE:-$HOME/.local/share/lightbulb-studio/android-signing.keystore}
export LB_KEYSTORE_PASS=${LB_KEYSTORE_PASS:-lightbulb}
bt=$(ls -d "$ANDROID_SDK"/build-tools/* | sort -V | tail -1); jar=$(ls "$ANDROID_SDK"/platforms/android-3[5-9]/android.jar | sort -V | tail -1)
[ -n "${JAVA_HOME:-}" ] && export PATH="$JAVA_HOME/bin:$PATH"
mkdir -p "$work" "$out"; rm -rf "$work/apk" "$work/classes" "$work/res"; mkdir -p "$work/apk" "$work/classes"
sdl=
for abi in $abis; do
  b="$work/$abi"
  cmake -S "$root" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_static ${LB_CMAKE_ARGS:-}
  cmake --build "$b"
  mkdir -p "$work/apk/lib/$abi"; strip="$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"
  cp "$b/libmain.so" "$(find "$b" -name libSDL3.so | head -1)" "$work/apk/lib/$abi/"
  "$strip" "$work/apk/lib/$abi/"*.so
  sdl=$(sed -n 's/^SDL3_SOURCE_DIR:STATIC=//p' "$b/CMakeCache.txt")
done
javac -nowarn -encoding UTF-8 -source 8 -target 8 -bootclasspath "$jar:$bt/core-lambda-stubs.jar" -d "$work/classes" \
  "$sdl"/android-project/app/src/main/java/org/libsdl/app/*.java "$here"/java/org/s5iiunlock/lightbulb/*.java 2> >(grep -v warning >&2 || true)
"$bt/d8" --release --min-api 28 --lib "$jar" --output "$work/apk" $(find "$work/classes" -name '*.class')
"$bt/aapt2" compile --dir "$here/res" -o "$work/res.zip"
"$bt/aapt2" link -o "$work/unsigned.apk" -I "$jar" --manifest "$here/AndroidManifest.xml" "$work/res.zip"
(cd "$work/apk" && zip -q "$work/unsigned.apk" classes.dex && zip -q -9 -r "$work/unsigned.apk" lib)
"$bt/zipalign" -f -P 16 4 "$work/unsigned.apk" "$work/aligned.apk"
if [ ! -f "$key" ]; then
  mkdir -p "$(dirname "$key")"
  keytool -genkeypair -keystore "$key" -storepass:env LB_KEYSTORE_PASS -alias lightbulb -keyalg RSA -keysize 3072 -validity 20000 -dname "CN=Lightbulb Studio" >/dev/null 2>&1
  chmod 600 "$key"
fi
"$bt/apksigner" sign --ks "$key" --ks-pass env:LB_KEYSTORE_PASS --v4-signing-enabled false --out "$out/lightbulb-studio.apk" "$work/aligned.apk"
"$bt/apksigner" verify "$out/lightbulb-studio.apk" && ls -la "$out/lightbulb-studio.apk"
