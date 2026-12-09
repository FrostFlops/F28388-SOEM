#!/bin/bash
# igh_netns_down.sh - 删除 igh_netns_up.sh 创建的 veth 对和 netns ecigh
#
# 注意: ec_generic 在加载时保存了 ecmi0 的 net_device 指针并在其上打开了
# packet socket (devices/generic.c: ec_gen_device_offer / create_socket),
# 它不监听 NETDEV_UNREGISTER。所以在 ec_generic 仍然加载时删除 ecmi0
# 是不安全的。本脚本会先卸载 ec_generic / ec_master (若已加载)。
set -uo pipefail

NS=ecigh
MI=ecmi0

if [ "$(id -u)" != 0 ]; then echo "need root" >&2; exit 1; fi

if lsmod | grep -q '^ec_generic'; then
    echo "ec_generic is loaded -> rmmod ec_generic ec_master first"
    if ! rmmod ec_generic; then
        echo "rmmod ec_generic failed (an application still holds the master?) - aborting" >&2
        exit 1
    fi
fi
if lsmod | grep -q '^ec_master'; then
    rmmod ec_master || { echo "rmmod ec_master failed - aborting" >&2; exit 1; }
fi

if ip link show "$MI" >/dev/null 2>&1; then
    ip link del "$MI"          # 同时删除 peer ecsi0
    echo "deleted veth $MI"
fi
if ip netns list | grep -qw "^$NS"; then
    ip netns del "$NS"
    echo "deleted netns $NS"
fi
