#!/bin/bash
# sim_stop.sh - 停止 sim_start.sh 启动的 esc_sim (SIGINT -> 打印统计后退出)
BASE=/root/ecat
PIDF=$BASE/esc_sim.pid
[ -f "$PIDF" ] || { echo "no pid file"; exit 0; }
pid=$(cat "$PIDF")
if kill -0 "$pid" 2>/dev/null; then
    kill -INT "$pid"
    for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$pid" 2>/dev/null || break; sleep 0.2; done
    kill -0 "$pid" 2>/dev/null && { echo "esc_sim did not exit, SIGKILL"; kill -9 "$pid"; }
    echo "esc_sim (pid $pid) stopped"
fi
rm -f "$PIDF"
