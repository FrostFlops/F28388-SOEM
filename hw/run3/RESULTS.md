# 上板第 3 次：两从站链上的 CM 探针、SOEM slaveinfo、OP + 1 kHz 周期（2026-12-09）

## 接线（串链，链头线在 28388 J4）
```
28388 J4（CM EMAC 主站）→ F28P65 P0(IN) → F28P65 P1(OUT) → 28388 J5(P0)，28388 J6 空着
```
- 站 1 F28P65：Zynq 会话的 RAM 程序 ecat_emu.c（TI ESC_initHW + PDI emulation），SII = TI f28p65x pdi_test bin。
- 站 2 28388：CPU1 = `ecat_cpu1_esc`（esc_cpu1.c，PDI emulation 开，带过程数据回显），SII = `hw/sii/f2838x_esc_test.bin`（Zynq 会话经用户同意写入，备份 `hw/sii/backup_28388_before.bin` 全 0xFF）。

## 镜像（本目录快照；都是评审修复之后的 cm/out，再加下面两处上板修复）
| 镜像 | sha256 |
|---|---|
| ecat_cpu1_esc/CPU1_FLASH（含回显） | fdc9ac0e…29e2 |
| ecat_cm_probe / ecat_cm_slaveinfo_only / ecat_cm_slaveinfo（CM_FLASH，含 BMSR 修复） | 见 `sha256sum hw/run3/*/CM_FLASH/*.out` |

## 结果
1. **探针**：`reply idx=1 wkc=2 adp=0x0002 data=0x0091`，软件 RTT 约 25.0 µs，`tx_ts=hw`。评审修复后的 10 s 先听、promiscuous、CPU1 心跳检查都按设计工作。
2. **SOEM slaveinfo-only**（修复 BMSR 之后）：
   ```
   2 slave(s), expected WKC 3, IOmap 8 bytes (O 4, I 4, 1 segment(s))
   slave 1: "? M:0000059d I:10003201" rev 0x00000001  SAFE-OP  out 0 / in 0 bits  DC yes  delay 0 ns    addr 0x1001 ports 1.1.0.0
   slave 2: "C2K_ESC_TEST"            rev 0x00000100  SAFE-OP  out 32 / in 32 bits DC yes delay 640 ns addr 0x1002 ports 1.0.0.0
   slaveinfo done   emac: tx 277 rx 277
   ```
   站 2 的传播延时 640 ns（Zynq 主站同一条链测得 660 ns）。
3. **SOEM OP + 1 ms 周期**（`ecat_cm_slaveinfo`）：`all slaves OP`，之后 48 000 个周期：
   ```
   cyc 48000 wkc 3/3 err 75 noframe 0 overrun 0 lat 0..1825 ns exec 37270..41475 ns per -1545..1720 ns
   ```
   - WKC 3/3：站 2 的 LRW 输出 +2、输入 +1。输入计数靠 CPU1 回显写 SM1（ESC 手册 sec I 8.7：三缓冲 SM 激活后“has to be written first”，否则主站读不计 WKC，Zynq 会话之前看到的就是 WKC 2）。
   - err 75 只出现在进 OP 的头几十毫秒（CPU1 回显第一次写 SM1 之前），之后 47 925 个周期零错误。
   - 零丢帧、零超时；发送时刻相对截止时间 0–1.8 µs；send+receive_processdata 37.3–41.5 µs；周期误差 −1.5…+1.7 µs。

## 上板发现并修复的问题
- **nic_cm.c：PHYSTS 的 link 位读不到（真 bug）**。DP83822 的 PHYSTS.0 是 BMSR link 位的副本，而 BMSR link 位是“latched low，读 BMSR 才清除”，读 PHYSTS 不清（SNLS505H Table 8-16，`research/04_work/ref/dp83822_snls505h.txt:3840-3845`）。nic_open() 重启自协商后锁存住了“掉线”，SOEM 胶水层只读 PHYSTS，600 次轮询都看不到 link；探针恰好在 log_phy() 里读了 BMSR，所以之前能工作。修复：`nic_link_update()` 先读一次 BMSR 再读 PHYSTS。胶水层增加了 link-wait 诊断（g_oshw_mac_emac.lw_*，日志一行）。
- **esc_cpu1.c：输入不计 WKC**。增加回显（`ESC_CPU1_ECHO`，默认开）：SM1 激活时，CPU1 每 1 ms 整块读 SM0（输出）、整块写 SM1（输入，字 0 = 计数器，其后为输出回显）。

## 没验证的
- 输入数据内容（计数器 + 回显）没有用调试器读出来核对。连调试器会经 GEL 复位 CPU1/CM，会打断周期，WKC 3/3 只证明输入 SM 被正常读取并计数。
- DC：SOEM 的过程数据帧里带 FRMW 0x0910，但没开 SYNC0，也没做主站对参考钟的 PI，没读 0x092C。
- 周期抖动只有应用自己的统计（轮询驱动），没有外部测量（示波器看 SYNC0 / GPIO）。

## 注意
CM flash 里现在是 `ecat_cm_slaveinfo`：上电后会自动先听 10 s，然后进 OP 跑 1 kHz 周期。J4 永远不要接局域网；要接之前先把 CM flash 换成别的镜像。

## 补充：CPU1 回显频率 bug（Zynq 主站发现，已修复并上板复测）
- 现象（Zynq 主站，10 000 个 1 ms 周期）：WKC 全是 3，但输入计数器 10 s 只加 20，回显滞后最多约 211 个周期。
- 原因：`cpu1/cpu1_main.c` 把 `esc_cpu1_poll()` 放在了每 500 ms 才执行一次的 LED/心跳分支里，所以回显实际只有 2 Hz。
- 修复：挪到每约 1 ms 的主循环里（CPU1_FLASH sha256 34fce9c3…a911）。
- 复测（Zynq 主站，10 000 个周期）：WKC 全 3，零丢帧。计数器每周期加 1 的有 9882 次，加 0 的有 117 次（CPU1 一圈约 1.012 ms，和主站周期不同步）。回显滞后 1 个周期的有 9830 次，2 个周期的有 169 次。例：第 9999 周期写 0x4931，读回回显 0x4930。DC 差 −2 ns。
- 要做到严格每周期加 1，需要用 SYNC0 中断驱动 CPU1 的回显，留到第二阶段工作完成之后再做，以免和改 cpu1/ 的 agent 冲突。
