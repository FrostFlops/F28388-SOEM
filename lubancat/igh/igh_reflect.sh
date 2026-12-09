#!/bin/bash
# igh_reflect.sh on|off|status
#
# 可选的 "空环路" 反射器: 在 netns ecigh 的 ecsi0 ingress 上用 tc mirred
# 把收到的 EtherType 0x88A4 帧原样发回 (ingress -> egress 同一接口)。
# 效果相当于一条没有任何从站、帧原样返回的 EtherCAT 线路:
#   master 能收到自己的帧 (WKC=0) -> "0 slaves", 不再每秒打印 "datagrams TIMED OUT"。
#
# !!! 运行软件 ESC 模拟器之前必须先 "igh_reflect.sh off" !!!
# (否则模拟器的回复和反射的原帧会同时回到 master)
# 只作用于 netns ecigh 里的 ecsi0, 绝不触碰 end0。
set -euo pipefail
NS=ecigh
SI=ecsi0
if [ "$(id -u)" != 0 ]; then echo "need root" >&2; exit 1; fi

case "${1:-status}" in
on)
    ip netns exec "$NS" tc qdisc replace dev "$SI" ingress
    ip netns exec "$NS" tc filter replace dev "$SI" parent ffff: prio 1 \
        protocol 0x88a4 matchall action mirred egress redirect dev "$SI"
    ;;
off)
    ip netns exec "$NS" tc qdisc del dev "$SI" ingress 2>/dev/null || true
    ;;
status)
    ;;
*)
    echo "usage: $0 on|off|status" >&2; exit 2;;
esac
echo "--- tc on $NS:$SI"
ip netns exec "$NS" tc qdisc show dev "$SI"
ip netns exec "$NS" tc -s filter show dev "$SI" ingress 2>/dev/null || true
