#!/bin/bash
# Finds private or copyrighted files. Runs in CI.
set -uo pipefail
cd "$(dirname "$0")/.."
bad=0; fail() { echo "FOUND: $1"; bad=1; }
while IFS= read -r -d '' f; do
  [ -e "$f" ] || continue
  case "$f" in
    # These two project-built assets are compared with the source builds in CI.
    studio/assets/loader/lantern_loader_payload.bin|studio/assets/loader/lantern_loader_payload_s5iix.bin) ;;
    *.bin|*.upd|*.UPD|*.wad|*.WAD|*.keystore|*.jks|*.MOV|*.mov|*.MP4|*.mp4|*.RW2|*.JPG|*.dis|*exiv2*|.env|*/.env) fail "$f (firmware, dump, recording or key)";;
  esac
  [ "$(stat -c %s "$f")" -gt 5000000 ] && fail "$f (over 5 MB)"
done < <(git ls-files -z)
pat='/home/[a-z][a-z0-9_-]+/|/Users/[A-Za-z]|/run/media/[a-z]|(Body|Lens|Internal)SerialNumber +[A-Za-z]+ +[0-9]+ +[A-Z0-9]|BEGIN [A-Z ]*PRIVATE KEY|gh[pousr]_[A-Za-z0-9]{30}'
if git grep -nIE "$pat" -- . ':!scripts/check_public.sh' ':!studio/third_party' ':!doom/generic' | grep -vE '/home/you/|/run/media/me/' | cut -c1-200; then fail "private text (listed above)"; fi
[ $bad = 0 ] && echo "OK: nothing private or copyrighted found"
exit $bad
