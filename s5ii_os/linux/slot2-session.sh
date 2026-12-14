#!/bin/sh
# For a camera Linux development image with private mount namespaces.
# Use in place of its DFS startup command, once the dedicated endpoint
# exists. Never stop or alter an already running DFS.
set -eu
PATH=/bin:/usr/bin:/sbin:/usr/sbin
export PATH
die() { echo "$*" >&2; exit 1; }
[ "$(uname -m)" = aarch64 ] && [ "$(uname -r | cut -d- -f1)" = 4.19.124 ] ||
    die 'Requires camera Linux 4.19.124'
[ -x /usr/pvc/bin/dfs ] && [ -c /dev/lb-sdd1 ] &&
    [ -c /dev/sdd0 ] && [ -c /dev/sdd1 ] || die 'Missing DFS or Slot 2 endpoint'
[ -r /sys/class/misc/lb-sdd1/dev ] || die 'Slot 2 module unavailable'
[ "$(cat /sys/class/block/sda1/dev)" = 8:1 ] || die 'USB partition unavailable'
[ -r /proc/self/mountinfo ] || die 'Missing procfs'
if grep -qE '^[^ ]+ [^ ]+ 8:[01] ' /proc/self/mountinfo; then
    die 'USB volume is already mounted'
fi
for proc in /proc/[0-9]*/comm; do
    if [ -r "$proc" ] && [ "$(cat "$proc" 2>/dev/null)" = dfs ]; then
        die 'DFS already running'
    fi
done
# Only the new DFS instance sees the virtual second slot. Neither the
# system mount namespace nor the original device nodes are modified.
exec unshare --mount --propagation private /bin/sh -eu -c '
    mount --bind /dev/lb-sdd1 /dev/sdd1
    [ /dev/lb-sdd1 -ef /dev/sdd1 ] && [ ! /dev/sdd0 -ef /dev/sdd1 ] || exit 1
    exec /usr/pvc/bin/dfs "$@"
' slot2-dfs "$@"
