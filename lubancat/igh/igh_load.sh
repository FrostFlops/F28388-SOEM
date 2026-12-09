#!/bin/bash
# igh_load.sh - 只把 IgH master 绑定到 ecmi0 (MAC 02:00:00:00:10:01) 上
#
# 绝不使用 ethercatctl / systemd unit / /etc/sysconfig, 绝不绑定 end0。
# ec_generic 在 init 时遍历 init_net 的所有 ARPHRD_ETHER 设备并逐个 offer,
# ec_master 只接受 MAC == main_devices 的设备 (master/module.c: ecdev_offer),
# 因此 end0 只会被 offer 一下然后被拒绝, 不会被打开 socket。
set -euo pipefail

MI=ecmi0
MI_MAC=02:00:00:00:10:01

if [ "$(id -u)" != 0 ]; then echo "need root" >&2; exit 1; fi

# 安全检查: ecmi0 必须存在, MAC 必须正确, 并且必须是 veth
if ! ip link show "$MI" >/dev/null 2>&1; then
    echo "$MI does not exist - run igh_netns_up.sh first" >&2; exit 1
fi
cur=$(cat /sys/class/net/$MI/address)
kind=$(ip -d -o link show "$MI" | grep -o 'veth' | head -1 || true)
if [ "$cur" != "$MI_MAC" ] || [ "$kind" != "veth" ]; then
    echo "refusing: $MI mac=$cur kind=$kind" >&2; exit 1
fi
# 确保没有别的接口用了同一个 MAC (尤其 end0)
n=$(cat /sys/class/net/*/address | grep -ci "^$MI_MAC$" || true)
if [ "$n" != 1 ]; then
    echo "refusing: MAC $MI_MAC appears on $n interfaces" >&2; exit 1
fi

if ! lsmod | grep -q '^ec_master'; then
    modprobe ec_master main_devices=$MI_MAC
fi
if ! lsmod | grep -q '^ec_generic'; then
    modprobe ec_generic
fi
sleep 1
dmesg | grep -E 'EtherCAT|ec_generic' | tail -n 15
