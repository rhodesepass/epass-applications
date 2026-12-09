#!/bin/sh
set -eu
cd /app/usb_display
exec 9>/tmp/epass-usb-display.lock
flock -n 9 || exit 1
g=/sys/kernel/config/usb_gadget/epass-display
ffs=/dev/ffs-display
child=
disk_loaded=0
wheel_loaded=0
prior=$(usbaioctl status)
prior=${prior#*func=}
prior=${prior%% *}
cleanup() {
    trap '' TERM INT HUP
    set +e
    [ -z "$child" ] || kill "$child" 2>/dev/null
    if [ -r "$g/UDC" ] && [ -n "$(cat "$g/UDC")" ]; then echo '' >"$g/UDC"; fi
    [ -z "$child" ] || wait "$child"
    umount "$ffs" 2>/dev/null
    rm -f "$g/configs/c.1/display" "$g/configs/c.1/disk" "$g/configs/c.1/wheel"
    for p in "$g/functions/ffs.display" "$g/functions/mass_storage.disk" "$g/functions/hid.wheel" "$g/configs/c.1" "$g/strings/0x409" "$g" "$ffs"; do
        [ ! -d "$p" ] || rmdir "$p"
    done
    if [ "$wheel_loaded" = 1 ]; then rmmod usb_f_hid || echo '滚轮模块仍被占用' >&2; fi
    if [ "$disk_loaded" = 1 ]; then
        rmmod usb_f_mass_storage || echo '驱动盘模块仍被占用' >&2
    fi
    case "$prior" in
        -) ;;
        greeter) usbaioctl resume ;;
        *) usbaioctl select "$prior" || usbaioctl resume ;;
    esac
}
trap cleanup EXIT
trap 'exit 1' TERM INT HUP
usbaioctl none
mkdir -p "$g/strings/0x409" "$g/configs/c.1" "$g/functions/ffs.display" "$ffs"
echo 0x1d6b >"$g/idVendor"
echo 0x0205 >"$g/idProduct"
echo 'ePass USB Display' >"$g/strings/0x409/product"
if [ -f drivers.iso ]; then
    modprobe usb_f_mass_storage
    disk_loaded=1
    mkdir "$g/functions/mass_storage.disk"
    lun="$g/functions/mass_storage.disk/lun.0"
    echo 1 >"$lun/ro"
    echo 1 >"$lun/cdrom"
    echo "$PWD/drivers.iso" >"$lun/file"
    ln -s "$g/functions/mass_storage.disk" "$g/configs/c.1/disk"
else
    echo '当前内核或安装包未提供驱动盘，仅启用视频接口。' >&2
fi
ln -s "$g/functions/ffs.display" "$g/configs/c.1/display"
modprobe usb_f_hid
wheel_loaded=1
wheel=$g/functions/hid.wheel
mkdir "$wheel"
echo 1 >"$wheel/no_out_endpoint"
echo 4 >"$wheel/report_length"
# 标准相对鼠标。按钮及 X/Y 保持零值，只有最后一个字节表达滚轮增量。
printf '%b' '\x05\x01\x09\x02\xa1\x01\x09\x01\xa1\x00' \
    '\x05\x09\x19\x01\x29\x03\x15\x00\x25\x01\x95\x03\x75\x01\x81\x02' \
    '\x95\x01\x75\x05\x81\x03\x05\x01\x09\x30\x09\x31\x09\x38' \
    '\x15\x81\x25\x7f\x75\x08\x95\x03\x81\x06\xc0\xc0' >"$wheel/report_desc"
wheel_dev=$(cat "$wheel/dev")
ln -s "$wheel" "$g/configs/c.1/wheel"
mount -t functionfs display "$ffs"
set -- /sys/class/udc/*
./usb_display_rx "$g/UDC" "${1##*/}" "/dev/hidg${wheel_dev#*:}" &
child=$!
wait "$child"
child=
