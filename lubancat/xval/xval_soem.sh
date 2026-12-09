#!/bin/bash
# xval_soem.sh - 交叉验证: 按 README_soem_sim.md 重跑 SOEM 对 esc_sim 的测试 (netns ecsim, ecm0 <-> ecs0)
# 日志与抓包全部写到 /root/ecat/xval/ (不覆盖原 agent 的 logs/ 与 pcap/)。只用 veth, 绝不碰 end0。
# 用法: [TAG=前缀] xval_soem.sh all|base|var|mis   (TAG 加在日志/抓包名前, 例如 TAG=post_ 表示修复后的重跑)
set -uo pipefail
B=/root/ecat
X=$B/xval
S=$B/soem/build/samples
mkdir -p $X/logs $X/pcap
cd $X

sim() {   # sim NAME esc_sim-args...
    local name=${TAG:-}$1; shift
    $B/sim_stop.sh >/dev/null 2>&1
    SIM_LOG=$X/logs/esc_sim_$name.log $B/sim_start.sh "$@" || exit 1
}
endsim() { $B/sim_stop.sh; }
cap() {   # cap NAME cmd...   (tcpdump on ecm0 only)
    local name=${TAG:-}$1; shift
    tcpdump -i ecm0 -s 0 -U --immediate-mode -Z root -w $X/pcap/$name.pcap ether proto 0x88a4 2> $X/logs/$name.tcpdump.log &
    local tp=$!
    sleep 1
    local t0=$(date +%s.%N)
    "$@" > $X/logs/$name.log 2>&1
    local rc=$?
    local t1=$(date +%s.%N)
    sleep 1.5
    kill -INT $tp; wait $tp 2>/dev/null
    echo "== $name rc=$rc wall=$(echo "$t1 - $t0" | bc) s; $(tail -2 $X/logs/$name.tcpdump.log | tr '\n' ' ')"
}

$B/netns_up.sh > $X/logs/netns_up.log 2>&1 || { cat $X/logs/netns_up.log; exit 1; }
case "${1:-all}" in
all|base)
  sim slaveinfo -n 2;  cap slaveinfo_map   $S/slaveinfo/slaveinfo ecm0 -map;  endsim
  sim simple_ng -n 2;  cap simple_ng       $S/simple_ng/simple_ng ecm0;        endsim
  sim ec_sample -n 2;  cap ec_sample       $S/ec_sample/ec_sample ecm0 1000;   endsim
  sim sim_check_x -n 2; cap sim_check_x    $B/soem_test/sim_check -i ecm0 -n 2 -t 30 -x; endsim
  ;;&
all|var)
  sim notlrw -n 2 -L;  cap sim_check_notlrw $B/soem_test/sim_check -i ecm0 -n 2 -t 10; endsim
  sim n5 -n 5 -4;      cap slaveinfo_n5_4byte $S/slaveinfo/slaveinfo ecm0;   endsim
  sim eep -n 2;        cap eepromtool_info  $S/eepromtool/eepromtool ecm0 1 -i
                       cap eepromtool_read  $S/eepromtool/eepromtool ecm0 2 -r $X/logs/sii_slave2_xval.bin; endsim
  ;;&
all|mis)
  # (c) 失配测试: 模拟器 3 个从站而程序期望 2 个; 以及反过来 1 个从站
  sim mis_n3 -n 3;     cap mis_n3_sim_check  $B/soem_test/sim_check -i ecm0 -n 2 -t 5
                       cap mis_n3_slaveinfo  $S/slaveinfo/slaveinfo ecm0; endsim
  sim mis_n3s -n 3;    cap mis_n3_simple_ng  $S/simple_ng/simple_ng ecm0; endsim
  sim mis_n1 -n 1;     cap mis_n1_sim_check  $B/soem_test/sim_check -i ecm0 -n 2 -t 5; endsim
  ;;
esac
echo "xval_soem done $(date)"
