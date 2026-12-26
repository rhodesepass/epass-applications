#!/bin/sh
owner=$1
baud=$2 bits=$3 parity=$4 stop=$5 flow=$6
case "$baud" in 1200|2400|4800|9600|19200|38400|57600|115200|230400|460800|921600) ;; *) exit 2;; esac
case "$bits" in 7|8) ;; *) exit 2;; esac
case "$parity" in N) parity_mode="-parenb";; E) parity_mode="parenb -parodd";; O) parity_mode="parenb parodd";; *) exit 2;; esac
case "$stop" in 1) stop_mode=-cstopb;; 2) stop_mode=cstopb;; *) exit 2;; esac
case "$flow" in off) flow_mode=-crtscts;; RTS/CTS) flow_mode=crtscts;; *) exit 2;; esac
power=/sys/class/power_supply/epass-bmc
detached=0
host=0
boost=0
child=
prior=
owned_modules=
alive() { kill -0 "$owner" 2>/dev/null; }
wait_role() {
    n=0
    until grep -qx "USB-HOST=$1" "$role_state"; do
        [ "$n" -lt 30 ] || return 1
        sleep .1
        n=$((n+1))
    done
}
restore() {
    if [ -n "$child" ]; then
        kill "$child" 2>/dev/null || :
        for attempt in 1 2 3 4 5; do
            kill -0 "$child" 2>/dev/null || break
            sleep .1
        done
        # 驱动阻塞时不能等 microcom 退出才关升压。
        if kill -0 "$child" 2>/dev/null; then
            kill -KILL "$child" 2>/dev/null || :
        else
            wait "$child" 2>/dev/null || :
        fi
        child=
    fi
    exec 8>&-
    if [ "$boost" = 1 ]; then
        for attempt in 1 2 3; do
            if echo otg-off >"$power/bmc_control"; then boost=0; break; fi
            sleep 1
        done
        if [ "$boost" = 1 ]; then
            echo '无法确认升压已关闭，请勿接回电脑，请重启通行证。' >&2
            logger -t terminal 'USB 升压关闭失败'
            return 1
        fi
    fi
    if [ "$host" = 1 ]; then
        for attempt in 1 2; do
            if echo peripheral >"$mode" && wait_role 0; then host=0; break; fi
        done
        if [ "$host" = 1 ]; then
            echo '无法恢复 USB 外设角色，请重启通行证。' >&2
            logger -t terminal 'USB 外设角色恢复失败'
            return 1
        fi
    fi
    if [ "$detached" = 1 ]; then
        case "$prior" in
            -) ;;
            ''|greeter) usbaioctl resume || return 1 ;;
            *) usbaioctl select "$prior" || usbaioctl resume || return 1 ;;
        esac
        detached=0
    fi
    for module in $owned_modules; do
        n=0
        while [ -d "/sys/module/$module" ]; do
            rmmod "$module" 2>/dev/null && break
            n=$((n+1))
            if [ "$n" -ge 5 ]; then
                echo "未能卸载串口模块 $module" >&2
                logger -t terminal "未能卸载串口模块 $module"
                break
            fi
            sleep .1
        done
    done
    owned_modules=
}
trap 'exit 0' TERM INT HUP
trap 'trap "" TERM HUP INT; restore || exit 3' EXIT
fail() {
    restore || { trap - EXIT; exit 3; }
    echo "$1"
    echo '在「会话」菜单选择「关闭串口」返回。'
    while alive; do sleep .3; done
    exit 1
}
set -- /sys/devices/platform/soc/4100000.usb/musb-hdrc*/mode
mode=$1
role_state=
for e in /sys/class/extcon/extcon*; do
    if [ "$(cat "$e/name" 2>/dev/null)" = 4100400.phy ]; then role_state=$e/state; break; fi
done
[ -r "$role_state" ] || fail '无法读取 USB0 PHY 角色。'
[ -w "$mode" ] && [ -w "$power/bmc_control" ] || fail '当前内核缺少 USB 串口控制接口。'
exec 9>/tmp/epass-terminal-serial.lock
flock -n 9 || fail '外接串口正被另一会话使用。'
echo '请拔下电脑或充电线。电池供电后将切换 USB。'
while alive; do
    state=$(cat "$power/status") || fail '读取电池状态失败。'
    [ "$state" = Discharging ] && break
    sleep .3
done
alive || exit 0
for module in usbserial ch341 cp210x ftdi_sio pl2303 cdc_acm; do
    [ -d "/sys/module/$module" ] && continue
    # 先登记，确保 modprobe 期间关闭会话也能按依赖逆序清理。
    owned_modules="$module $owned_modules"
    modprobe "$module" || fail "无法加载串口模块 $module。"
done
# 先确认内核与 BMC 均接受 OTG 命令，再释放可用的 gadget。
echo otg-off >"$power/bmc_control" || fail 'BMC 不支持 OTG 控制或暂时无法通信。'
reply=$(usbaioctl status) || fail '无法连接 USB 管理器。'
prior=${reply#*func=}
prior=${prior%% *}
case " $reply " in
    *" state=RETRYING "*) prior=greeter ;;
esac
detached=1
usbaioctl none || fail '释放 USB gadget 失败。'
host=1
echo host >"$mode" || fail '内核拒绝切换到 USB Host。'
wait_role 1 || fail 'USB0 PHY 未进入 Host，已取消供电。'
boost=1
echo otg-on >"$power/bmc_control" || fail 'BMC 拒绝开启 VBUS，请检查外部供电。'
echo "已开启 VBUS，等待 USB 转串口（$baud $bits$parity$stop）…"
while alive; do
    for tty in /dev/ttyUSB* /dev/ttyACM*; do
        [ -c "$tty" ] || continue
        if ! { exec 8<>"$tty"; }; then fail '打开串口失败。'; fi
        stty raw "$baud" "cs$bits" $parity_mode "$stop_mode" "$flow_mode" clocal cread <&8 ||
            fail '适配器不支持所选串口参数。'
        echo "已连接 $tty · $baud $bits$parity$stop"
        microcom -X -s "$baud" "$tty" </dev/tty &
        child=$!
        while alive && kill -0 "$child" 2>/dev/null && [ -c "$tty" ]; do sleep .2; done
        exit 0
    done
    sleep .2
done
