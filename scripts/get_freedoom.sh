#!/bin/bash
# Downloads Freedoom (free game data) to doom/freedoom1.wad, used by the OS tests.
set -euo pipefail
out=$(cd "$(dirname "$0")/.." && pwd)/doom/freedoom1.wad
sum=7323bcc168c5a45ff10749b339960e98314740a734c30d4b9f3337001f9e703d
if [ -e "$out" ] && echo "$sum  $out" | sha256sum -c --quiet 2>/dev/null; then echo "Already there: $out"; exit 0; fi
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 3 -o "$tmp/f.zip" https://github.com/freedoom/freedoom/releases/download/v0.13.0/freedoom-0.13.0.zip
unzip -q -j "$tmp/f.zip" '*/freedoom1.wad' -d "$tmp"
echo "$sum  $tmp/freedoom1.wad" | sha256sum -c --quiet
mv "$tmp/freedoom1.wad" "$out"; echo "Saved $out"
