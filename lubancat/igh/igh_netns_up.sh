#!/bin/bash
# igh_netns_up.sh - 为 IgH EtherCAT master 测试创建隔离的 veth 对
#
#   root netns : ecmi0  (master 侧, MAC 02:00:00:00:10:01)  <-- ec_master main_devices
#   netns ecigh: ecsi0  (slave/模拟器侧, MAC 02:00:00:00:10:02)
#
# 规则: 只创建/修改 ecmi0, ecsi0, netns ecigh; 绝不触碰 end0。
# 两端都关闭 IPv6 (在 link up 之前), 不配置任何 IP 地址,
# 这样内核不会发 RS/DAD/MLD, avahi/NetworkManager 也不会碰它们
# (NetworkManager 的 85-nm-unmanaged.rules 本身就把 veth 设为 unmanaged)。
set -euo pipefail

NS=ecigh
MI=ecmi0
SI=ecsi0
MI_MAC=02:00:00:00:10:01
SI_MAC=02:00:00:00:10:02

if [ "$(id -u)" != 0 ]; then echo "need root" >&2; exit 1; fi

if ! ip netns list | grep -qw "^$NS"; then
    ip netns add "$NS"
    echo "created netns $NS"
fi
ip -n "$NS" link set lo up

if ! ip link show "$MI" >/dev/null 2>&1; then
    # 直接把 peer 创建在 netns 里, 避免 ecsi0 在 root netns 出现
    ip link add "$MI" address "$MI_MAC" type veth peer name "$SI" address "$SI_MAC" netns "$NS"
    echo "created veth $MI <-> $NS:$SI"
fi

# 关闭 IPv6 (link up 之前), 并且不生成 link-local 地址
sysctl -q -w "net.ipv6.conf.$MI.disable_ipv6=1"
ip link set dev "$MI" addrgenmode none 2>/dev/null || true
ip netns exec "$NS" sysctl -q -w "net.ipv6.conf.$SI.disable_ipv6=1"
ip -n "$NS" link set dev "$SI" addrgenmode none 2>/dev/null || true

# 确认 MAC (ec_master 只按 MAC 认设备)
cur=$(cat /sys/class/net/$MI/address)
if [ "$cur" != "$MI_MAC" ]; then
    ip link set dev "$MI" address "$MI_MAC"
fi

ip link set dev "$MI" up
ip -n "$NS" link set dev "$SI" up

echo "--- root netns:"
ip -d -br link show "$MI"
echo "--- netns $NS:"
ip -n "$NS" -br link show
echo "ipv6 disabled: $MI=$(sysctl -n net.ipv6.conf.$MI.disable_ipv6)" \
     "$SI=$(ip netns exec $NS sysctl -n net.ipv6.conf.$SI.disable_ipv6)"
