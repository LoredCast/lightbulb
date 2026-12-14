#!/bin/sh
# For an authorized camera Linux development shell. Run alongside lb-ssd
# after the camera has enumerated the SSD in host mode.
set -eu
PATH=/bin:/usr/bin:/sbin:/usr/sbin
export PATH
die() {
    echo "$*" >&2
    exit 1
}
[ -x ./lb-ssd ] || die 'Run from the lb-ssd build directory'
[ -c /dev/exmem ] && [ -b /dev/sda1 ] || die 'Missing camera device nodes'
# This firmware ships static nodes even when no drive is connected.
device=$(cd -P /sys/class/block/sda1 && pwd -P) || die 'No sda1 partition'
case "$device" in
    /sys/devices/*/usb[0-9]*/*/block/sda/sda1) ;;
    *) die 'sda1 is not on the USB bus' ;;
esac
[ "$(cat /sys/class/block/sda1/dev)" = '8:1' ] || die 'Unexpected block device'
[ "$(cat /sys/class/block/sda1/ro)" = '0' ] || die 'Partition is read only'
if grep -qE '^[^ ]+ [^ ]+ 8:[01] ' /proc/self/mountinfo; then
    die 'Drive already in use'
fi
# /run is tmpfs. Never mount on a pre-existing directory.
dir=/run/lbssd
mkdir -m 700 "$dir" || die 'SSD session already active'
cleanup() {
    if [ "$mounted" = yes ]; then
        umount "$dir" || die 'Unmount failed. Keep SSD connected.'
    fi
    rmdir "$dir"
}
mounted=no
trap cleanup EXIT
mount -t exfat -o rw,nosuid,nodev,noexec /dev/sda1 "$dir"
mounted=yes
./lb-ssd
