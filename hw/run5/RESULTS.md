# 上板第 5 次：CPU1 中断回显评审修复（F1–F5）的板上复测（2026-12-09）

本文只写日志里能看到的数字，日志在 `hw/run5/logs/`（仓库只提交 `*.log`；`*.json`、`*.txt`、镜像目录只留在本地）。`*.log` 开头有上一次运行的尾巴（在 `C1: ecat_cpu1 companion` 那行之前），不计入结果。没有用示波器。

## 改了什么
run4 之后评审了中断驱动的 CPU1 回显（`cm/cpu1_esc/esc_cpu1.c`、`esc_cpu1.h`、`cm/cpu1/cpu1_main.c`），修了五处：
- **F1**：主循环里的两个回退（rescue、free-run）现在每个决定都在关中断下、紧挨着回显之前做。以前是开中断测试、关中断回显，中间 ISR 可能已经回显：多一次回显，或者 rescue 计数虚增。现在如果有回显中断挂着（新函数 `esc_irq_pending()`：ESCSS INTR_MIS 的 IRQ/SYNC0 位）或 `echo_irq` 变了就跳过。把 AL 事件掩码切回去（SYNC0 不再 live）之后看门函数直接返回，让刚解除屏蔽的 SM0 中断先来。
- **F2**：新函数 `esc_sm0_take()`。SM0 激活时总是把缓冲取走（读第一个和最后一个字节），即使这个缓冲不能回显（起始或长度为奇数、长于 64 字节）。以前这种布局会让 0x0220[8] 一直置位，PDI IRQ 也一直在。计入新计数器 `g_esc.sm0_skipped`。SM0 现在在检查 SM1 之前取。
- **F3**：SYNC0 ISR 第一次进来时自己置 `sync0_live = 1` 并写 0x0204 = 0。这样 LRW 已经在循环时再开 SYNC0，也不会有周期得到第二次（SM0）回显。主循环只负责 live 1 → 0 的切换（`ESC_CPU1_SYNC0_LIVE_MS` 个主循环内没有 SYNC0 中断，在关中断下做）。
- **F4**：`C1: echo w …` 统计行从关中断下取的快照打印，各字段一致。run4 里 pdi 减 irq 差 3 是打印错位。
- **F5**：free-run 只在 SM0 未激活，或激活后主站还没写过 SM0 时才做（SM0 状态 0x0805[5:4] = 11，“没有写入过缓冲”；PDI 读 0x0805 没有副作用，ESC 手册 sec. I：PDI 读到的是实际值）。所以慢主站（周期 > `ESC_CPU1_FREERUN_MS`）不会再得到多余的回显。Rescue（SM0 事件挂着至少 2 个主循环、没有中断回显）没变。

## 拓扑
和 run4 相同：28388 J4（CM，SOEM 主站）→ F28P65 ESC（站 1，无过程数据）→ 28388 J5（站 2 `C2K_ESC_TEST`，CPU1 回显）。J4 没有接局域网。

## 镜像
完整 sha256 和装载段摘要在 `SHA256SUMS.txt`（CM 的 .out 不逐字节可重现，比较用 `load=`）。

| 目录（`hw/run5/…/<配置>/`） | sha256 | load |
|---|---|---|
| ecat_cpu1_esc/CPU1_FLASH（修复后的回显，默认 SYNC0 模式） | bebcbdcdbc21… | d1f3a5d59278609b |
| ecat_cm_master/CM_FLASH | d53c9c8b8db8… | f3df489a2fd68a7b |
| ecat_cm_isr/CM_FLASH | 817c754bb26c… | a8374f7ec3f8b681 |
| ecat_cm_slaveinfo/CM_FLASH | 25458743ec49… | d9eb05df22cf88c5 |

三个 CM 镜像是 run4 同名镜像的拷贝（sha256 相同）。`SHA256SUMS.txt` 里还有 `ecat_cpu1_esc/CPU1_RAM`（4cc277c3db5d…，load 80cad34b7d37ec2d），日志里没有用到。

**每个测试同时跑的镜像**（CPU1 都是上表的 `ecat_cpu1_esc/CPU1_FLASH`）

| 测试 | CM |
|---|---|
| t1 | ecat_cm_master（DC，两个从站都开 SYNC0）→ SYNC0 模式 |
| t2 | ecat_cm_isr（定时器中断周期，无 DC）→ SM0 事件模式 |
| t3 | t2 的延续（ecat_cm_isr），然后换成 ecat_cm_slaveinfo |

## t1：SYNC0 模式（`t1_master_sync0.log`）
- 身份检查 ok（2 个从站，0 个不符）；DC：两站 0x0981 = 0x03，周期 1 000 000 ns。
- 日志里每一行 `echo s2:`（27 行，到最后一行 `cyc 27000`，`ok 26999`）都是计数器每周期 +1（`=0 stall 0 jump 0 run 0`）、回显滞后恒为 1（`lag 1:26999`）；`mism 0 stale 0`；WKC 3/3，`err 0 noframe 0 overrun 0`。
- DC：`lock 1`，iterm 7 ns。
- CPU1 最后一条统计行：`echo w 28250 irq 27548 resc 0 free 702 | pdi 2/0 s0 27546 live 1 mchg 1 | max 1319 t`。rescue 0；702 次 free-run 是启动阶段、SYNC0 开始之前（统计行第二条起就是 702，不再增长）；`mchg 1`；回显中断最长 1319 个计数 = 6.6 µs（200 个计数/µs）。

## t2：SM0 事件模式（`t2_isr_sm.log`）
- CM 回显检查：到最后一行 `cyc 17000`（`ok 17000`）每个周期计数器 +1、滞后 1（`lag 1:17000`），`mism 0`；WKC 3/3，err 0。
- CPU1：`echo w 8031 irq 7915 resc 0 free 116 | pdi 7915/0 s0 0 live 0 mchg 0 | max 1319 t`。rescue 0；pdi 等于 irq；116 次 free-run 在启动阶段。
- 日志开头 17 行（第 18 行是空行）是上一次运行（`ecat_cm_master`，DC）的尾巴。

## t3：延续和交还（`t3_handback.log`、`t3_handback_listen.log`）
- `t3_handback.log` 是 t2 那次运行的延续（CM 时间 161.4 s 对 cyc 149 000，与 t2 的 29.4 s 对 17 000 相差同样的 12.4 s 启动时间）：到 `cyc 152000`，回显检查 `ok 152000`，计数器 +1、`lag 1:152000`；WKC 3/3，err 0。CPU1 统计行：`echo w 150378 irq 150262 resc 0 free 116 | pdi 150262/0 s0 0 live 0 mchg 0 | max 1319 t`，rescue 0，free-run 仍是 116，pdi 等于 irq。
- **留在板子上的最终状态**：修复后的 `ecat_cpu1_esc`（CPU1_FLASH）+ `ecat_cm_slaveinfo`（轮询周期，没有回显检查）。`t3_handback_listen.log`（25 行 `cyc`，最后一行 `cyc 113000`）：WKC 3/3，err 0；`lat 0..1940 ns`，`per −1.88..+1.80 µs`。CPU1：`echo w 109635 irq 109581 resc 0 free 54 | pdi 109581/0 s0 0 live 0 mchg 0 | max 1319 t`。
- J4 永远不要接局域网。

## t4：另一个主站（Zynq）复测（2026-12-09，结果由 Zynq 会话转来，日志不在本仓库）
- 链头线换回 Zynq PS 口之后，28388 保持 t3 的交还状态（CPU1 `bebcbdcd…` + CM `ecat_cm_slaveinfo`，CM 的 J4 没有 link）。主站是 Zynq‑7015 PS 上的裸机 SOEM：`ecx_config_map_group`，两个站都进 OP，进 SAFE-OP 之前给两个站都开 1 ms 周期的 SYNC0（站 2 因此处在 SYNC0 模式），10 000 个 1 ms 周期，帧和 SYNC0 不锁相（Zynq 的定时器和 F28P65 的 DC 相差约 8 ppm）。
- 计数器：9999 次步进全部 +1，没有 0 或 2。回显滞后：9999 个周期全部是 1（第 0 个周期还没有回显：输入 `2c03 0000`、输出 `2222`，记在 ≥10 档）。最后一个周期：输出 `4931`，输入 `5312 4930`。
- WKC 10 000 个周期全是 3，丢帧 0。发送时刻比计划晚 86/112/158 ns（最小/平均/最大），往返 18.5/19.6/21.7 µs，跑完后站 2 的 DC 差 0 ns。两个站 INIT → PRE-OP → SAFE-OP → OP → INIT，状态码全是 0。
- 这次没有出现滞后 0 或 2：整个运行中帧都没有落到离 SYNC0 几 µs 以内的地方。帧恰好经过 SYNC0 附近时（回显在 SYNC0 时刻取 SM0）出现 0 或 2 仍是预期之内的边界情况（推断，没有观测到）。
- run3 之后同一个主站测轮询回显的结果是：+1 的 9882 次、+0 的 117 次，滞后 1 的 9830 次、2 的 169 次（`PLAN.zh-CN.md`）；评审修复后的中断回显把这两项都变成了每周期 +1、滞后恒为 1。

## 没测的
- F3 的场景（LRW 已经在循环时才打开 SYNC0）：`ecat_cm_master` 和 Zynq 主站都在进 OP 之前就开了 SYNC0。
- F2 的布局（奇数 SM0）：测试 SII 的 SM 都是 4 字节。
- 帧正好落在 SYNC0 附近几 µs 内的情况（t4 的漂移没有走到那里）。
- 示波器测量、SDO/CoE（和 run4 一样）。
