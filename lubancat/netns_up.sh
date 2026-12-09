#!/bin/bash
# netns_up.sh - 为 SOEM + esc_sim 测试创建隔离的 veth 对 (幂等, 可重复执行)
#
#   root netns : ecm0  (master 侧, MAC 02:00:00:00:00:01)  <-- SOEM 用这个接口
#   netns ecsim: ecs0  (从站模拟器侧, MAC 02:00:00:00:00:02) <-- esc_sim -i ecs0
#
# 规则: 只创建/修改 ecm0, ecs0, netns ecsim; 绝不触碰 end0。
# 两端在 link up 之前关闭 IPv6 并设 addrgenmode none, 不配置任何 IP 地址,
# 这样内核不会发 RS/DAD/MLD; NetworkManager 的 85-nm-unmanaged.rules
# 本身就把 veth 设为 unmanaged。veth 的 offload 对 0x88A4 原始帧无意义,
# 但为避免 GRO/GSO 合并帧, 这里统一关掉 (只作用于 ecm0/ecs0)。
set -euo pipefail

NS=ecsim
M=ecm0
S=ecs0
M_MAC=02:00:00:00:00:01
S_MAC=02:00:00:00:00:02

if [ "$(id -u)" != 0 ]; then echo "need root" >&2; exit 1; fi

if ! ip netns list | grep -qw "^$NS"; then
    ip netns add "$NS"
    echo "created netns $NS"
fi
ip -n "$NS" link set lo up

if ! ip link show "$M" >/dev/null 2>&1; then
    # 如果 ecs0 残留在 root netns (异常情况), 先删掉它 (会连带删除 peer)
    if ip link show "$S" >/dev/null 2>&1; then ip link del "$S"; fi
    if ip -n "$NS" link show "$S" >/dev/null 2>&1; then ip -n "$NS" link del "$S"; fi
    # 直接把 peer 创建在 netns 里, 避免 ecs0 在 root netns 出现
    ip link add "$M" address "$M_MAC" type veth peer name "$S" address "$S_MAC" netns "$NS"
    echo "created veth $M <-> $NS:$S"
fi

# 确认 peer 确实在 netns 里
if ! ip -n "$NS" link show "$S" >/dev/null 2>&1; then
    echo "ERROR: $S not found in netns $NS (run netns_down.sh then retry)" >&2
    exit 1
fi

# 关闭 IPv6 (link up 之前), 并且不生成 link-local 地址
sysctl -q -w "net.ipv6.conf.$M.disable_ipv6=1"
ip link set dev "$M" addrgenmode none 2>/dev/null || true
ip netns exec "$NS" sysctl -q -w "net.ipv6.conf.$S.disable_ipv6=1"
ip -n "$NS" link set dev "$S" addrgenmode none 2>/dev/null || true

# 确认 MAC
[ "$(cat /sys/class/net/$M/address)" = "$M_MAC" ] || ip link set dev "$M" address "$M_MAC"
[ "$(ip netns exec "$NS" cat /sys/class/net/$S/address)" = "$S_MAC" ] || ip -n "$NS" link set dev "$S" address "$S_MAC"

# 关 offload (失败也无所谓, 只是保险)
if command -v ethtool >/dev/null 2>&1; then
    ethtool -K "$M" gro off gso off tso off tx off rx off >/dev/null 2>&1 || true
    ip netns exec "$NS" ethtool -K "$S" gro off gso off tso off tx off rx off >/dev/null 2>&1 || true
fi

ip link set dev "$M" up
ip -n "$NS" link set dev "$S" up

echo "--- root netns:"
ip -br link show "$M"
echo "--- netns $NS:"
ip -n "$NS" -br link show
echo "ipv6 disabled: $M=$(sysctl -n net.ipv6.conf.$M.disable_ipv6)" \
     "$S=$(ip netns exec $NS sysctl -n net.ipv6.conf.$S.disable_ipv6)"
echo "addresses on $M (should be none):"; ip -br addr show dev "$M"
