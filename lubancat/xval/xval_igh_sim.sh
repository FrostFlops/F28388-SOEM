#!/bin/bash
# xval_igh_sim.sh start NAME [esc_sim args] | stop
# 在 IgH 的 netns ecigh 里对 ecsi0 启动/停止 esc_sim (交叉验证用)。
# pid: /root/ecat/xval/esc_sim_igh.pid, 日志: /root/ecat/xval/logs/esc_sim_igh_NAME.log
# 只用 veth ecsi0; esc_sim 自己也拒绝物理网卡和 end0。
set -uo pipefail
X=/root/ecat/xval
PIDF=$X/esc_sim_igh.pid
mkdir -p $X/logs
case "${1:-}" in
start)
    name=$2; shift 2
    if [ -f $PIDF ] && kill -0 "$(cat $PIDF)" 2>/dev/null; then echo "already running pid $(cat $PIDF)"; exit 1; fi
    # reflector 必须关闭 (否则原帧和模拟器回复都会回到 master)
    if ip netns exec ecigh tc qdisc show dev ecsi0 | grep -q ingress; then echo "igh reflector is ON - refusing" >&2; exit 1; fi
    ip netns exec ecigh /root/ecat/esc_sim/esc_sim -i ecsi0 "$@" > $X/logs/esc_sim_igh_$name.log 2>&1 &
    echo $! > $PIDF
    sleep 0.3
    kill -0 "$(cat $PIDF)" 2>/dev/null || { cat $X/logs/esc_sim_igh_$name.log; rm -f $PIDF; exit 1; }
    echo "esc_sim (ecigh/ecsi0) pid $(cat $PIDF) log $X/logs/esc_sim_igh_$name.log"
    ;;
stop)
    [ -f $PIDF ] || { echo "not running"; exit 0; }
    pid=$(cat $PIDF)
    if kill -0 $pid 2>/dev/null; then
        kill -INT $pid
        for i in $(seq 20); do kill -0 $pid 2>/dev/null || break; sleep 0.1; done
        kill -0 $pid 2>/dev/null && kill -9 $pid
        echo "esc_sim pid $pid stopped"
    fi
    rm -f $PIDF
    ;;
*) echo "usage: $0 start NAME [args] | stop" >&2; exit 2;;
esac
