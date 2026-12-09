#!/bin/bash
# netns_down.sh - 拆除 netns_up.sh 建立的测试网络 (幂等)
# 只操作 ecm0 / ecs0 / netns ecsim, 绝不触碰 end0。
set -uo pipefail

NS=ecsim
M=ecm0
S=ecs0

if [ "$(id -u)" != 0 ]; then echo "need root" >&2; exit 1; fi

# 先停掉 netns 里还在跑的进程 (esc_sim 等)
if ip netns list | grep -qw "^$NS"; then
    pids=$(ip netns pids "$NS" 2>/dev/null || true)
    if [ -n "$pids" ]; then
        echo "killing processes in netns $NS: $pids"
        kill $pids 2>/dev/null || true
        sleep 0.5
        pids=$(ip netns pids "$NS" 2>/dev/null || true)
        [ -n "$pids" ] && kill -9 $pids 2>/dev/null || true
    fi
fi

# 删除 veth 一端即可连带删除 peer
if ip link show "$M" >/dev/null 2>&1; then
    ip link del "$M" && echo "deleted $M"
fi
if ip netns list | grep -qw "^$NS"; then
    if ip -n "$NS" link show "$S" >/dev/null 2>&1; then
        ip -n "$NS" link del "$S" && echo "deleted $NS:$S"
    fi
    ip netns del "$NS" && echo "deleted netns $NS"
fi
# 异常残留: ecs0 在 root netns
if ip link show "$S" >/dev/null 2>&1; then ip link del "$S" && echo "deleted stray $S"; fi
exit 0
