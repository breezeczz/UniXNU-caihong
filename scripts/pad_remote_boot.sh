#!/system/bin/sh
# Runs under Magisk on the bound OPD2404. The next Android boot restores recovery_a.
set -eu
set -o pipefail
umask 077
base=/data/adb/caihong-remote-boot
recovery=/dev/block/sde28
misc=/dev/block/sda3
boot=/dev/block/sda15
stock=329fe065b099d1072c8425e572699f3fba6c2fca26c29bbf8a0753808646ee66
fail() { echo "caihong: $*" >&2; exit 1; }
digest() { sha256sum "$1" | cut -d ' ' -f 1; }
verified() { [ "$(digest "$1")" = "$2" ] || fail "SHA-256 mismatch on $1"; }

[ "$(getprop ro.serialno)" = e04f9d16 ] && [ "$(getprop ro.product.model)" = OPD2404 ] || fail 'wrong tablet'
[ "$(getprop ro.boot.slot_suffix)" = _a ] && [ "$(getprop ro.boot.flash.locked)" = 0 ] || fail 'stock unlocked slot A required'
[ "$(readlink -f /dev/block/by-name/recovery_a)" = "$recovery" ] && [ "$(blockdev --getsize64 "$recovery")" = 104857600 ] &&
    [ "$(cat /sys/class/block/sde28/start)" = 3003440 ] || fail 'wrong recovery geometry'
[ "$(readlink -f /dev/block/by-name/misc)" = "$misc" ] && [ "$(blockdev --getsize64 "$misc")" = 1048576 ] || fail 'wrong misc partition'
cd "$base"
exec 0>lock
flock -xn 0 || fail 'another update is running'

bcb_template() {
    dd if=/dev/zero of="$1" bs=2048 count=1 status=none
    printf %s "$2" | dd of="$1" conv=notrunc status=none
}
restore() {
    [ -f armed ] || return 0
    verified stock.img "$stock"
    if [ "$(digest "$recovery")" != "$stock" ]; then
        dd if=stock.img of="$recovery" bs=4M conv=notrunc,fsync status=none
        verified "$recovery" "$stock"
    fi
    dd if="$misc" of=bcb.current bs=2048 count=1 status=none
    if cmp -s bcb.current bcb.once; then
        dd if=bcb.empty of="$misc" bs=32 count=1 conv=notrunc,fsync status=none
        dd if="$misc" bs=2048 count=1 status=none | cmp - bcb.empty
    fi
    rm armed
    fsync .
    echo 'Stock recovery_a restored and verified.'
}
case "$1" in
    reboot)
        [ -f armed ] && [ "$(cat armed)" = "$2" ] || fail 'launch receipt has changed'
        dd if="$misc" bs=2048 count=1 status=none | cmp - bcb.once
        # Clear Qualcomm DLOAD/ramdump cookies so any hardware watchdog bite
        # or warm reset cleanly reboots to Android instead of black-screening.
        echo 0 > /sys/module/qcom_dload_mode/parameters/download_mode 2>/dev/null || true
        echo 0 > /sys/kernel/dload/emmc_dload 2>/dev/null || true
        echo none > /sys/kernel/dload/dload_mode 2>/dev/null || true
        setprop sys.powerctl reboot,recovery
        exit 0 ;;
    restore) restore; exit 0 ;;
    launch|update) ;;
    *) fail 'unknown operation' ;;
esac
[ "$(getprop sys.boot_completed)" = 1 ] || fail 'Android must be fully booted'
[ ! -s /metadata/ota/state ] && [ -z "$(ls -A /metadata/ota/snapshots)" ] || fail 'OTA snapshot in use'
[ ! -f armed ] || fail 'a launch is already armed; restore it first'
stage=$2
case "$stage" in "$base"/upload-*) ;; *) fail 'invalid upload path' ;; esac
[ "$(dirname "$stage")" = "$base" ] || fail 'invalid upload directory'
expected=$3
launcher=${4:-}
[ "$(readlink -f /dev/block/by-name/unixnu-boot)" = "$boot" ] && [ "$(blockdev --getsize64 "$boot")" = 1073741824 ] &&
    [ "$(cat /sys/class/block/sda15/start)" = 361142272 ] && [ -z "$(ls /sys/class/block/sda15/holders)" ] || fail 'wrong macOS Boot geometry'
dev=$(cat /sys/class/block/sda15/dev)
[ -z "$(awk -v dev="$dev" '$3 == dev { print }' /proc/self/mountinfo)" ] || fail 'macOS Boot is mounted'
[ "$(cat /sys/class/power_supply/battery/capacity)" -ge 10 ] || fail 'charge the tablet before flashing'
if [ -f "$stage/boot.gz" ]; then
    gzip -dc "$stage/boot.gz" > "$stage/boot.fat"
    [ "$(stat -c %s "$stage/boot.fat")" = 1073741824 ] || fail 'wrong macOS Boot image size'
    verified "$stage/boot.fat" "$expected"
    touch payload-incomplete
    sync
    dd if="$stage/boot.fat" of="$boot" bs=4M conv=notrunc,fsync status=none
    verified "$boot" "$expected"
    rm payload-incomplete
    fsync .
    echo "macOS Boot SHA-256 verified: $expected"
else
    [ ! -f payload-incomplete ] || fail 'reinstall a complete macOS Boot build'
    [ "$1" = launch ] && [ "$expected" = resident ] || fail 'missing Boot upload'
fi
[ "$1" != update ] || exit 0
verified "$stage/launcher.img" "$launcher"
[ "$(stat -c %s "$stage/launcher.img")" = 104857600 ] || fail 'wrong launcher size'
verified "$recovery" "$stock"
if [ ! -e stock.img ]; then
    dd if="$recovery" of=stock.new bs=4M conv=fsync status=none
    verified stock.new "$stock"
    mv stock.new stock.img
fi
verified stock.img "$stock"
bcb_template bcb.empty ''
bcb_template bcb.old bootonce-bootloader
bcb_template bcb.once caihong-once
dd if="$misc" of=bcb.current bs=2048 count=1 status=none
cmp -s bcb.current bcb.empty || cmp -s bcb.current bcb.old || fail 'pending Android bootloader request'
# Journal the original recovery before changing either partition.
echo "${stage##*/}" > armed
sync
dd if="$stage/launcher.img" of="$recovery" bs=4M conv=notrunc,fsync status=none
verified "$recovery" "$launcher"
# A printable private command keeps Android init from writing persistent
# boot-recovery. Qualcomm's PMIC recovery reason selects recovery for this boot.
dd if=bcb.once of="$misc" bs=32 count=1 conv=notrunc,fsync status=none
dd if="$misc" bs=2048 count=1 status=none | cmp - bcb.once
rm -rf "$stage"
sync
echo "recovery_a SHA-256 verified: $launcher"
echo 'One-time recovery boot armed.'
