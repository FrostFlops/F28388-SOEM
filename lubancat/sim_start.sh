#!/bin/bash
# sim_start.sh - 在 netns ecsim 里后台启动 esc_sim (绑定 ecs0), 记录 pid 文件
# 用法: sim_start.sh [esc_sim 额外参数...]      例: sim_start.sh -n 2 -v
# 日志: /root/ecat/logs/esc_sim.log (每次覆盖), pid: /root/ecat/esc_sim.pid
set -euo pipefail
BASE=/root/ecat
PIDF=$BASE/esc_sim.pid
LOG=${SIM_LOG:-$BASE/logs/esc_sim.log}
mkdir -p "$BASE/logs"

if [ -f "$PIDF" ] && kill -0 "$(cat "$PIDF")" 2>/dev/null; then
    echo "esc_sim already running (pid $(cat "$PIDF"))" >&2
    exit 1
fi
ip -n ecsim link show ecs0 >/dev/null 2>&1 || { echo "netns ecsim/ecs0 missing: run $BASE/netns_up.sh" >&2; exit 1; }

# ip netns exec 直接 exec 目标程序, 所以 $! 就是 esc_sim 本身的 pid
ip netns exec ecsim "$BASE/esc_sim/esc_sim" -i ecs0 "$@" > "$LOG" 2>&1 &
echo $! > "$PIDF"
sleep 0.3
if ! kill -0 "$(cat "$PIDF")" 2>/dev/null; then
    echo "esc_sim failed to start:" >&2; cat "$LOG" >&2; rm -f "$PIDF"; exit 1
fi
echo "esc_sim started, pid $(cat "$PIDF"), log $LOG"
