#!/bin/bash
# cap_run.sh NAME CMD... - 在 ecm0 上抓包 (只抓 0x88A4) 的同时运行 CMD
# 结果: /root/ecat/pcap/NAME.pcap, 命令输出: /root/ecat/logs/NAME.log
# 只抓 ecm0 (veth, master 侧), 绝不碰 end0。
set -uo pipefail
NAME=$1; shift
BASE=/root/ecat
mkdir -p "$BASE/pcap" "$BASE/logs"
PCAP=$BASE/pcap/$NAME.pcap
LOG=$BASE/logs/$NAME.log
rm -f "$PCAP"
tcpdump -i ecm0 -s 0 -U --immediate-mode -Z root -w "$PCAP" ether proto 0x88a4 2> "$BASE/logs/$NAME.tcpdump.log" &
TPID=$!
sleep 1
"$@" > "$LOG" 2>&1
RC=$?
sleep 1.5
kill -INT $TPID 2>/dev/null
wait $TPID 2>/dev/null
echo "cmd rc=$RC; $(tail -2 "$BASE/logs/$NAME.tcpdump.log" | tr '\n' ' ')"
ls -la "$PCAP"
exit $RC
