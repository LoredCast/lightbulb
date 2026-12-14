#!/bin/sh
# Packs a macOS build as <build dir>/lightbulb-studio-macos-arm64.zip with "Lightbulb Studio.app" inside.
#   packaging/macos/build_app.sh build/mac
# The app is signed ad hoc (Apple Silicon runs no unsigned code), not with a developer ID, so the
# first start needs right-click > Open, or: xattr -dr com.apple.quarantine "Lightbulb Studio.app"
set -eu
b=${1:?usage: build_app.sh <build dir>}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
app="$b/Lightbulb Studio.app"
zip="$b/lightbulb-studio-macos-arm64.zip"

test -d "$b/lightbulb-studio.app"
test ! -e "$app" || { echo "$app exists: use a clean build folder" >&2; exit 1; }
ditto "$b/lightbulb-studio.app" "$app"
# Only code belongs in Contents/MacOS; Studio also looks for the helper in ../Resources
mv "$app/Contents/MacOS/lb_usb_helper.py" "$app/Contents/Resources/"
cp "$repo/LICENSE" "$repo/THIRD_PARTY.md" "$app/Contents/Resources/"
strip "$app/Contents/MacOS/lightbulb-studio"
codesign --force --sign - --timestamp=none "$app"
codesign --verify --strict --verbose=2 "$app"
lipo -archs "$app/Contents/MacOS/lightbulb-studio" | grep -qw arm64
ditto -c -k --sequesterRsrc --keepParent "$app" "$zip"
ls -l "$zip"
