#!/bin/bash
# run_ct.sh <outdir> - IgH 任务第 4 步: 非 RT PREEMPT 内核上的调度抖动测量 (仅信息性)
#
# 所有 cyclictest 都通过 /root/ecat/rootcg.sh 运行: 内核 CONFIG_RT_GROUP_SCHED=y,
# cgroup v2 下 ssh 会话的 session-N.scope 没有 RT 带宽, 直接 SCHED_FIFO 会 EPERM。
# cyclictest 默认在运行期间把 /dev/cpu_dma_latency 写 0 (阻止深度 idle), 退出即恢复。
# 负载测试用 hackbench (本地 socket/pipe 通信, 不产生任何网络流量), 每次 ~25 s。
# 不修改任何持久配置。
set -u
OUT=${1:-/root/ecat/cyclictest/r2}
mkdir -p "$OUT"
CT="/root/ecat/rootcg.sh cyclictest"
{
  echo "date: $(date -Is)"; uname -a; uptime
  echo "cmdline: $(sed -E 's/(PART)?UUID=[^ ]+/\1UUID=<redacted>/g; s/ubootpart=[^ ]+/ubootpart=<redacted>/g' /proc/cmdline)"
  for c in 0 4 6; do echo "cpu$c governor=$(cat /sys/devices/system/cpu/cpu$c/cpufreq/scaling_governor) cur=$(cat /sys/devices/system/cpu/cpu$c/cpufreq/scaling_cur_freq)"; done
  grep -E "CONFIG_PREEMPT=|CONFIG_PREEMPT_RT|CONFIG_HZ=|CONFIG_NO_HZ_FULL|CONFIG_CPU_ISOLATION|CONFIG_RT_GROUP_SCHED=" /boot/config-$(uname -r)
  cyclictest --help 2>&1 | head -1
  cat /sys/devices/system/cpu/cpu*/cpuidle/state*/name 2>/dev/null | sort | uniq -c
  for s in /sys/devices/system/cpu/cpu7/cpuidle/state*; do echo "cpu7 $(basename $s) $(cat $s/name) latency=$(cat $s/latency)us"; done 2>/dev/null
} > "$OUT/env.txt" 2>&1

run() { # name, extra args...
  local name=$1; shift
  echo "### $CT -m -p 90 -i 1000 -l 20000 -t1 $* -q -h 2000" > "$OUT/$name.txt"
  $CT -m -p 90 -i 1000 -l 20000 -t1 "$@" -q -h 2000 >> "$OUT/$name.txt" 2>&1
  echo "$name: $(grep -E '^T:' "$OUT/$name.txt") | $(grep -E '^# Histogram Overflows' "$OUT/$name.txt")"
}
loadrun() { # name, extra args...
  local name=$1; shift
  hackbench -s 512 -l 1000000 -g 8 -f 10 >/dev/null 2>&1 &
  local hb=$!
  sleep 1
  run "$name" "$@"
  kill $hb 2>/dev/null; pkill -x hackbench 2>/dev/null; wait $hb 2>/dev/null
}
run idle_noaff
run idle_a7
run idle_a3
run idle_a7_laptop --laptop
loadrun hackbench_noaff
loadrun hackbench_a7
echo done
