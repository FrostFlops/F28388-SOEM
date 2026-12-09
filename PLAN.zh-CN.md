# F28388D 普通以太网（CM EMAC）当 EtherCAT 主站：结论与计划

> **状态更新（2026-12-09，上板之后）**：下面的计划写于第二阶段上板之前。第二阶段（身份/回显/DC、CPU1↔CM 过程数据接口、定时器中断周期）和 CPU1 中断驱动回显已经在板子上跑过，WKC 3/3、零错误、回显每周期 +1；数字和镜像哈希在 `hw/run4/RESULTS.md`，设计和摘要在 `cm/README.md` §18。
> 下文里“第二阶段只做了编译和主机测试 / 没有上板”的说法是写作当时的状态。没做的：示波器测量、`APP_ISR_SPIN_US=0` 对比、SDO/CoE。（新回显的 Zynq 主站复测已做，10 000 周期每周期 +1、滞后 1，见 `hw/run5/RESULTS.md` t4。）
> 之后对 CPU1 中断回显做了代码评审并修了五处（F1–F5），已上板复测：`hw/run5/RESULTS.md`。

日期：2026-12-09（更新版：加入上板结果和第二阶段）。本文只写事实和计划，所有结论都标明来源（上板 / 主机运行 / 仅编译 / 推断）。

**状态一句话**：CM 主站已在板子上跑通——原始 BRD 探针、SOEM slaveinfo、进 OP + 1 kHz 轮询周期（两从站链，48 000 个周期 WKC 3/3、0 丢帧）。第二阶段的功能（从站身份/回显检查与 DC、CPU1↔CM 过程数据接口、定时器中断周期 + 抖动测量）**只做了编译和 LubanCat 主机测试，一行都没在 CM 上运行过**；第二阶段还改动了已上板验证过的 `ecat_cm_slaveinfo` / `ecat_cm_slaveinfo_only` 的 CM 镜像，下一次上板必须先回归它们（4.5 第 0 步）。

**来源说明**：
- **[上板]** = `hw/run1/RESULTS.md`、`hw/run3/RESULTS.md` 里主会话记录的上板结果。我（写本文的 agent）没有运行也没有复核这些上板，只是转述；按规则本文的作者不碰板子、探头和 COM 口。
- `hw/run2` 是修复前的镜像快照，没有结果文件，已被改名为 `hw/run2_STALE_prefix_do_not_flash`，不要烧。
- 接线以 `research/00_user_topology_update.md` 为准（EtherCAT 不进局域网，串链，见第 3 节）。
- hw/run1 是评审修复前的探针（先听 5 s、非 promiscuous）；hw/run3 用的是评审修复之后的 `cm/out`（再加两处上板修复），所以评审修复里的先听 10 s、promiscuous、CPU1 心跳检查已经在板子上按设计工作（`hw/run3/RESULTS.md` 结果 1）。评审修复的其余项（DMA 错误路径、mutex 误用计数等）上板时是否被触发，RESULTS 里没有记录。

---

## 1. 结论

**可以。F28388D 的 CM EMAC + J4 上的 DP83822 能作 EtherCAT 主站：已在真实 ESC 链上跑通 SOEM 的配置和 1 kHz 轮询周期。** 依据：

| 层次 | 内容 | 来源 |
|---|---|---|
| 上板 run1（自家 ESC，直连） | J4 直连 J5（片上 ESC P0），CM 探针每 100 ms 一个 BRD，WKC=1，data=0x0091（ESC type 寄存器）；380/380 帧，0 超时；软件 RTT 25.16–25.40 µs，TX 硬件时间戳 RTT 平均 15.7 µs；链路 2.07 s 建立；`tx_ts=hw`（TTSE 对非 PTP 帧也打时间戳） | [上板] `hw/run1/RESULTS.md` |
| 上板 run3（两从站链） | 28388 J4（CM）→ F28P65 ESC（站 1，TI SII，无 PDO）→ 28388 片上 ESC（站 2，SII `C2K_ESC_TEST` rev 0x100，RxPDO 0x1600 2×UINT16、TxPDO 0x1A00 2×UINT16）。探针 WKC=2；SOEM slaveinfo 识别 2 个从站、期望 WKC 3、IOmap 8 B；`ecat_cm_slaveinfo` 进 OP 后 48 000 个 1 ms 周期：WKC 3/3、零丢帧/零超时、发送时刻偏差 0–1.8 µs、send+receive 37.3–41.5 µs、周期误差 −1.5…+1.7 µs（`err 75` 只出现在进 OP 后头几十 ms） | [上板] `hw/run3/RESULTS.md` |
| 源码阅读 + 编译 | 驱动支持原始 0x88A4 帧收发，默认收广播且不按源 MAC 过滤，能轮询、去 FCS；有若干陷阱但都能在不改 driverlib 的前提下绕开 | `research/01_cm_emac.md`；`cm/nic/nic_cm.c` |

相关事实：EMAC 是 CM 独占外设（[推断]：`driverlib/sysctl.h:1184-1188` 能分配给 CM 的共享外设只有 USB_A、ETHERCAT、CAN_A/B、MCAN_A，没有 EMAC，C2000Ware 的以太网例程也只在 CM 上用它，`cm/README.md` §3.1），所以主站只能跑在 CM 上，C28x 侧经 IPC/MSGRAM 拿过程数据；片上 ESC（J5/J6）是从站控制器，不能当主站口用。

**限制（按重要性）：**

1. **上板验证过的只有轮询周期 + SOEM 配置 + 回显的最小用例；当前 `out/` 里的镜像已经不是上板验证过的那几个。** `ecat_cpu1_esc`（RAM/FLASH）和 `ecat_cm_probe`（RAM/FLASH）的装载内容与 hw/run3 目录里的快照相同（ELF 装载段比较，`cm/README.md` §17.5；2026-12-09 复核过一次。注意 `hw/run3/ecat_cpu1_esc` 是 run3 之后修复回显频率的版本，CM 主站和它一起还没跑过，见 2.3）；`ecat_cm_slaveinfo`、`ecat_cm_slaveinfo_only` 的 CM 镜像变了（身份检查、日志、`echo_restart()`、port 的 nicdrv 应答匹配、状态检查改写），`.text` 52 280 → 56 384 B、`.bss` 39 228 → 40 268 B（slaveinfo），这些没有在板子上运行过。hw/run3 的二进制留在 `hw/run3/` 作退路。
2. **拓扑**：不能经普通交换机做周期通信，也不能把 ESC 口放在局域网上（第 3 节）。
3. **DC**：上板只证明了 SOEM 的 `ecx_configdc` 能算出传播延迟（站 2：640 ns；Zynq 主站同一条链测得 660 ns）、过程数据帧里的 FRMW 0x0910 正常、WKC 不受影响。**没有开 SYNC0、没有主站对参考钟的 PI、没有读 0x092C、没有静态漂移补偿的上板结果。** 第二阶段已写好这些（`ecat_cm_master`：静态漂移补偿 15000 个 FRMW、`ecx_dcsync0`、PI、读 0x092C；`ecat_cm_isr_dc`：同样放进定时器中断），只做了编译和主机测试（T7、T10；PI 积分项在 ±200 ppm 下稳定到 +202/−200 ns/周期）。SOEM v2.0.1 的 `samples/` 里没有静态漂移步骤（grep 不到 FRMW），所以按 ESC 数据手册 sec. I 9.1.3.3/9.1.3.6 实现。链上 F28P65 有独立晶振，28388 的两个 PHY 与 MCU 共用一个 25 MHz 晶振，所以这条链上的 DC 漂移是真实存在、可以测的，但目前没有测量。
4. **抖动 / CPU**：[上板] 只有应用自己的轮询统计（`lat`/`exec`/`per`，见上表），没有外部测量。`check_state`、重配置、日志、MDIO 会打断轮询周期，OP 期间不能做阻塞 SDO。第二阶段的定时器中断周期（`ecat_cm_isr` / `ecat_cm_isr_dc`）把周期放进 CM CPU timer 0 中断，主循环做慢工作，并带 `isr:` 直方图和示波器测试点（controlCARD 的 J2 FSI 排针：GPIO27 = J2-7 发送到接收结束、GPIO9 = J2-3 中断执行期间）：只编译 + 主机测试，没上板，所有预期数值（entry 1–2 µs、周期误差 ±1 µs 等）都是推断。
5. **资源**：CM 总 RAM 约 94 KB（C0 8 191 + C1 8 191 + SxRAM 63 480 + E0 16 383 B）。SOEM 镜像按 cm8 选项（最多 8 个从站，EC_MAXBUF 4，EC_MAXIOSEGMENTS 3，`s_ctx` 31 816 B）。第二阶段评审修复后的 `.text`/`.bss`（B）：`ecat_cm_slaveinfo` 56 384 / 40 268，`_only` 50 308 / 40 236，`ecat_cm_master` 61 392 / 40 576，`ecat_cm_pd` 60 236 / 41 532，`ecat_cm_isr` 66 312 / 42 576，`ecat_cm_isr_dc` 71 292 / 42 880（`cm/README.md` §17.5）。**CM flash 的 SECTOR4 已满**：`ecat_cm_isr` 溢出 776 B 到 SECTOR5，`ecat_cm_isr_dc` 溢出 5 756 B（map 里的 `.text.2`），`cm_soem_flash.cmd` 允许，但再加代码就会继续往 SECTOR5 走。E0RAM 已用约 94%（15 360 / 16 383 B，当前构建的 map；NIC 只有 2 个 TX 槽）。只有 CM_FLASH 配置，没有 CM_RAM（SOEM 镜像）。
6. **单 EMAC**：没有线缆冗余。J4 专用于 EtherCAT 段，不能同时接局域网跑 IP；EtherCAT 段上也没有 IP 对端（SOEM 让第 1 个从站销毁非 EtherCAT 帧，`src/ec_config.c:200-208`），要 IP 只能走 EoE 或另加网口。
7. **许可**：SOEM v2.0.1 是 GPLv3 或 rt-labs 商业许可（`LICENSE.md`）。自用研发无妨；对外分发固件，整个 CM 固件受 GPLv3 约束，或买商业许可（rt-labs 产品页，2026-12-09 复核：“From €490 / year and a €3 000 sign-up fee”，部署许可另购、价格需询价；免费版 “not intended for production use”）。
8. **CPU1↔CM 过程数据**：第二阶段已设计并实现（`common/ecat_pd_ipc.h`、`cm_slaveinfo/ecat_pd_cm.c`、`cpu1/ecat_pd_cpu1.c`、演示 `ecat_cpu1_esc_pd`）：两块三缓冲共享内存（CPU1→CM 在 CPU1TOCMMSGRAM0 的第 2 个 KB，CM→CPU1 在 CMTOCPU1MSGRAM1，各最多 256 B）、起止序号（seqlock）、布局号、IPC 标志 4 通知、超时后的输出归属策略。**只编译 + 主机测试（T8、T9），MSGRAM 的访问时间、32 位访问原子性等假设没有在硬件上验证。**

---

## 2. 已完成的工作，以及到底验证到什么程度

图例：**[上板]** hw/run*/RESULTS.md 记录的上板结果（未复核）；**[运行]** 本项目 agent 真实运行并观察到（PC 或 LubanCat）；**[编译]** 只编译/链接；**[推断]** 读源码或文档推断。

### 2.1 LubanCat（RK3588S，内核 6.18.60 PREEMPT，非 RT）

全部在自建 netns + veth 里做，**没有在 end0 上发过任何 EtherCAT 帧**（end0 配置前后一致；非混杂 tcpdump 守卫抓到 0 个 0x88A4 帧，其中第一轮 SOEM 测试期间没有开守卫，只是测试都绑在 veth 上）。

| 项 | 结果 | 状态 |
|---|---|---|
| SOEM v2.0.1（49fc349） | 已在 `/root/ecat/soem` 编好，未修改 | [运行] |
| 软件 ESC 模拟器 `esc_sim`（约 1700 行 C，N 个从站，15 条命令、FMMU/SM、AL 状态机、SII、DC 模型、SM 看门狗） | `slaveinfo -map` 识别 2 个从站（WKC 6）；`simple_ng` 10000 周期；`ec_sample` 1 ms 约 101 s OP；`sim_check` 30000 周期 0 错误，40 条 PASS；5 从站、NotLRW 变体、eepromtool 都通过 | [运行] |
| 交叉验证 | 复现上述结果。**`simple_ng` 有一次 10000 里 1 次 WKC -1**：回帧 3315 µs 超过 `EC_TIMEOUTRET` 2000 µs，推断为非实时内核调度尖峰，第二次 10000/10000 | [运行] 原因 [推断] |
| IgH 1.6.14 | 已编译安装，ec_master + ec_generic 只绑 veth（ecmi0），Idle，0 从站（2026-12-09 复核：`lsmod` 有这两个模块，ecmi0 = 02:00:00:00:10:01）；igh_app 对 esc_sim 两个从站到 OP，20000 周期 WKC 6/6，0 错误；DC（AssignActivate 0x0300）跑 10 s，约 2.06 s 后到 OP，SYNC0 激活，之后 WKC 6、0 错误 | [运行]（对模拟器） |
| 发现并修复的不一致 | esc_sim 声明了邮箱 SM 但没有邮箱协议，IgH 不配置 SM0/1，模拟器却要求，导致 AL 0x0016。只改模拟器（`-M` 恢复严格模式） | [运行] |
| 失配测试 | SOEM 与 IgH 都不把“从站数不对”当错误；CM 应用必须自己检查从站数和身份。第二阶段已在 `cm_slaveinfo/ecat_app.c` 加了这项检查（`APP_ID_POLICY`，主机 T5 通过，未上板） | [运行]（对模拟器）；CM 侧检查：主机测试 |
| cyclictest | 99.9% 唤醒 < 100 µs（p99.9 为 75–92 µs），但空闲时最大 526–714 µs；`CPU_ISOLATION` 未开，`isolcpus` 无效；SCHED_FIFO 在 ssh cgroup 下 EPERM（要用 `rootcg.sh`） | [运行] |
| IgH 绑 end0 | 原生驱动不可行：end0 的 stmmac 内核内置，IgH 1.6.14/1.7 没有 RK3588 GMAC 原生驱动。`ec_generic` 技术上能绑任何网卡，但 end0 是唯一有线口、承载 SSH（本任务规则禁止），而且 end0 的 MAC <end0-mac> 本身带 LAA 位，ESC 置位后回帧源 MAC 与自身相同，经交换机会 MAC 漂移 | [推断]（MAC 是实测，后果是推断） |

**没有验证**：模拟器没有邮箱协议（CoE/FoE/EoE 不可测）、没有 SYNC0/SYNC1 脉冲和锁存、DC 漂移环是粗略的；模拟器按 Beckhoff 数据手册写，没对真实 ESC（更没对 TI ESC）校验；SOEM 自己注明 TI ESC 有 LRW 的特例（`src/ec_config.c:1368-1369`，是 `ecx_config_overlap_map_group` 的注释：“Must use this for TI ESC when using LRW”）。CM 应用用的是非 overlap 的 `ecx_config_map_group`；F2838x 的 ESC 是 Beckhoff IP core（`research/04` §2），这条注释是否指它（还是指 Sitara PRU-ICSS 的 ESC）不知道。上板时如果 LRW 的 WKC 或输入数据不对，先试 overlap 映射。

### 2.2 CM 端

| 项 | 结果 | 状态 |
|---|---|---|
| 命令行构建（Python，不依赖 make/CCS/c2k） | 12 个 target、16 个配置（`ecat_cpu1`、`ecat_cpu1_esc`、`ecat_cpu1_esc_pd`、`ecat_cpu1_esc_scope`、`ecat_cm_probe`、`soem_layout_check`、`ecat_cm_slaveinfo`、`ecat_cm_slaveinfo_only`、`ecat_cm_master`、`ecat_cm_pd`、`ecat_cm_isr`、`ecat_cm_isr_dc`），`--rebuild --strict` 我们的文件 0 warning / 0 error（`soem_layout_check` 的 5 个 warning 在上游 SOEM 文件里，和以前一样），符号地址检查通过（`cm/README.md` §17.4）。CM 的 .out 不是逐字节可重现的（同源码两次 `--rebuild`，`ecat_cm_isr.out` 有 644 B 不同、装载内容相同），核对镜像比 ELF 装载段，不比文件哈希 | [编译] |
| CPU1 伴随固件 | 25 MHz 默认（`USE_20MHZ_XTAL` 被 `#error`），ENETCLK=SYSPLL/2（100 MHz），MII 引脚和 PHY 控制，先配好再 `Device_bootCM`；CM 日志经 MSGRAM 由 CPU1 转到 SCIA；`C1: ... SYSCLK=200000000 CMCLK=125000000`，`flags=0x003F` | [上板] run1、run3（CMCLK 是 CPU1 按配置报告的值，不是测量值） |
| NIC 层 `cm/nic/nic_cm.c` | 轮询、promiscuous、MDIO 约 1 MHz、PHY 地址 1、TX 时间戳；上板修复：`nic_link_update()` 先读 BMSR 再读 PHYSTS（DP83822 PHYSTS.0 是 BMSR 锁存低 link 位的副本，读 PHYSTS 不清锁存，SNLS505H Table 8-16） | [上板] run3 |
| CM 探针 `ecat_cm_probe` | run1（修复前）WKC=1；run3（修复后，两从站链）`reply idx=1 wkc=2 adp=0x0002 data=0x0091`，软件 RTT 约 25.0 µs，`tx_ts=hw` | [上板] |
| SOEM 移植 `soem_port` + 应用 `cm_slaveinfo` | `ecat_cm_slaveinfo_only`：2 个从站，站 2 `C2K_ESC_TEST` rev 0x100，32/32 位，DC yes，延时 640 ns；`ecat_cm_slaveinfo`：`all slaves OP`，48 000 个周期（数据见第 1 节）。用的是 SOEM 默认源 MAC 01:01:01:01:01:01（组播），直连的链上没问题 | [上板] run3（评审修复后、第二阶段之前的镜像） |
| 主机验证（LubanCat，T0–T10 + T1b，实际运行） | 评审修复后 T0–T4 全 PASS；第二阶段新增 T5 身份、T6 回显、T7 DC、T8 PD 协议、T9 PD 与模拟 CPU1、T10 中断周期、T1b BASEPRI 锁（假寄存器）。最后一次（第二阶段评审修复后）T0–T10、T1b 全部 PASS，gcc 0 warning；T7 冻结用例重复 2×20 次：0 次重配置、0 次回显 mismatch（修复前约每 3 次失败 1 次）。主机用 Linux rawsock 代替 EMAC，主机时序没有参考价值 | [运行]（主机） |
| 评审修复 | 第一轮 13 条（`cm/README.md` §12）、第二阶段评审 5 条确认 + 11 条核实（§17，其中逐从站 DC 重新初始化只部分修复）| 第一轮：[上板] run3 间接证明其中先听/promiscuous/心跳；第二阶段：[运行]（主机）+ [编译]，未上板 |

**CM 上从未运行过的**：第二阶段的全部内容（见 2.4）；hw/run3 之后改过的 `ecat_cm_slaveinfo`/`_only` 镜像；评审修复里没被 run3 触发的路径（DMA_ERROR、mutex 误用计数、有超时的 SWR/TSINIT 探测在失败情形下的表现）；`.vftable` 放 C0RAM 的 fault 向量本身（flash 启动与 1 kHz 轮询周期已证明正常启动可用，fault 路径没触发过）；VTOR 切到 RAM 向量表和 CPU timer 中断（中断镜像新用）。

### 2.3 上板结果和两处上板修复（来源：`hw/run1/RESULTS.md`、`hw/run3/RESULTS.md`，[上板]）

**run3 数据**（串链 28388 J4 → F28P65 P0/P1 → 28388 J5，J6 空；站 1 = Zynq 会话的 `ecat_emu.c`，站 2 = `ecat_cpu1_esc`）：

```
2 slave(s), expected WKC 3, IOmap 8 bytes (O 4, I 4, 1 segment(s))
slave 1: "? M:0000059d I:10003201" rev 0x00000001  SAFE-OP  out 0 / in 0 bits  DC yes  delay 0 ns    addr 0x1001 ports 1.1.0.0
slave 2: "C2K_ESC_TEST"            rev 0x00000100  SAFE-OP  out 32 / in 32 bits DC yes delay 640 ns addr 0x1002 ports 1.0.0.0
cyc 48000 wkc 3/3 err 75 noframe 0 overrun 0 lat 0..1825 ns exec 37270..41475 ns per -1545..1720 ns
```

WKC 3 = 站 2 的 LRW 输出 +2、输入 +1；站 1 没有 PDO，不计。

**两处上板修复（都已进 `cm/`，不要回退）：**
1. `nic/nic_cm.c` 的 `nic_link_update()`：先读一次 BMSR 再读 PHYSTS。DP83822 的 BMSR link 位“latched low，读 BMSR 才清”，`nic_open()` 重启自协商后锁存住了“掉线”，SOEM 胶水层只读 PHYSTS，600 次轮询都看不到 link；探针恰好在 `log_phy()` 里读了 BMSR，所以 run1 能工作。胶水层加了 link-wait 诊断 `g_oshw_mac_emac.lw_*`。
2. `cpu1_esc/esc_cpu1.c` 加回显（`ESC_CPU1_ECHO`，默认开）：三缓冲 SM 激活后必须先由 PDI 写一次，否则主站读输入不计 WKC（Zynq 会话之前看到的 WKC 2）。（RESULTS 引的 ESC 手册 sec I 8.7 原文讲的是“PDI 停用 SM 后重新激活”时 “has to be written first”，`research/esc_datasheet/sec1.txt:3936-3943`；初次激活同样适用是推断，上板 WKC 2→3 与之相符。）每 1 ms CPU1 整块读 SM0（输出）、整块写 SM1（字 0 = 计数器，其后为输出回显）。另外 Zynq 主站发现回显实际只有 2 Hz（`esc_cpu1_poll()` 放在 500 ms 的 LED 分支里），已挪进约 1 ms 的主循环（CPU1_FLASH sha256 34fce9c3…a911）。**镜像对应关系**：按 `hw/run3/RESULTS.md` 的镜像表，CM 的 48 000 周期那次用的 CPU1 是修复前的 `fdc9ac0e…29e2`（回显 2 Hz，WKC 不受影响；2026-12-09 在 `E:\C2000` 下按哈希找不到这个文件）；`hw/run3/ecat_cpu1_esc/` 里的快照后来被换成了修复后的 `34fce9c3…`（文件时间 11:11，CM 快照 10:58），它只和 Zynq 主站一起上过板，CM 主站 + 它的组合还没跑过（当前 `cm/out/ecat_cpu1_esc` 与它装载内容相同）。修复后的复测（Zynq 主站）10 000 个周期：计数器每周期 +1 的 9882 次、+0 的 117 次（CPU1 一圈约 1.012 ms，与主站周期不同步），回显滞后 1 周期 9830 次、2 周期 169 次。严格每周期 +1 需要 SYNC0 或同步触发（第二阶段的 IPC 触发模式提供后者，未上板）。

**上板时没验证的（RESULTS 自己写的）**：输入数据内容（计数器 + 回显）没用调试器读出来核对，WKC 3/3 只证明输入 SM 被正常读取并计数；没开 SYNC0、没有 PI、没读 0x092C；没有外部的周期抖动测量。

### 2.4 第二阶段：做了什么、验证到哪一层

第二阶段三项功能 + 一轮评审修复，全部**只编译 + LubanCat 主机测试，未上板**。每项都是编译选项或独立 target，默认的 `ecat_cm_slaveinfo` 的帧序列和周期行为不变（`cm/README.md` §14–§17）。

| 项 | 内容 | target | 主机测试 | 上板 |
|---|---|---|---|---|
| (a) 从站身份检查 | `ecx_config_init` 后对照 `APP_ID_TABLE`（默认 = hw/run3 的链：0x59D/0x10003201 rev 1，再 rev 0x100）；策略 0 关 / 1 告警 / 2 拒绝进 OP（从站留在 PRE-OP 后写回 INIT，DC 设置跳过）。**补上了原来“CM 应用不检查从站数和身份”的缺口**（默认镜像是告警，`ecat_cm_master`、`ecat_cm_isr_dc` 拒绝） | `ecat_cm_master`、`ecat_cm_isr_dc`（策略 2，`build/targets.py`）；其余镜像策略 1 | T5 | 没有 |
| (b) 回显检查 | 对 32 out/32 in 位、名字以 `C2K_ESC_TEST` 开头的从站：字 0 = 周期号，字 1 = 其反码，统计 ok/stale/mismatch/stall/jump 和滞后直方图，每秒一行 | `ecat_cm_master`（`APP_ECHO_CHECK=1`）、`ecat_cm_pd`、`ecat_cm_isr*` | T6 | 没有 |
| (c) DC | `manualstatechange` 映射 → `ecx_configdc` → 读参考钟 0x0008 判 64 位 → 复位 0x0930 滤波 → 15000 个单独 FRMW 0x0910 → `ecx_dcsync0` 并读回 0x0981/0x09A0/0x0990 → 再请求 SAFE-OP；主站 PI（ec_sample 的整数增益 1/100、1/50000，带 4 条抗误对齐保护）；周期外每 10 ms 读非参考从站 0x092C | `ecat_cm_master`（`APP_DC=1`）；`ecat_cm_isr_dc`（同样 `APP_DC=1`，PI 在中断里） | T7（±200 ppm 与 +400 µs 跳变用主机上的 `--wrap` 时钟模拟；esc_sim 的 0x092C 恒为 0，只测了读路径和统计） | 没有 |
| CPU1↔CM 过程数据 | 见第 1 节限制 8；输出归属 CPU1/app/hold/zero，CPU1 丢失（10 ms 无新映像）后默认回到主站的回显图案 | `ecat_cm_pd` + `ecat_cpu1_esc_pd`（演示：1 kHz CPU timer 0 或 IPC 标志同步触发） | T8（83 项功能检查，含压力测试共 88 项）、T9（CPU1 暂停 300 ms 的接管/丢失） | 没有 |
| 定时器中断周期 | CM CPU timer 0 中断，deadline 前 20 µs 唤醒并忙等；收发在同一中断里；主循环做 `check_state`（阻塞）、日志、邮箱；`isr_*` 直方图；port 选项 `OSAL_F2838X_CM_LOCK_BASEPRI`（SOEM 的 mutex 用 BASEPRI 0x20，默认 0 = 旧代码不变）、EMAC 胶水在 `nic_send/recv/service` 前后屏蔽中断；`cm_time.c` 的 `CM_TIME_IRQ_SAFE`；示波器测试点 | `ecat_cm_isr`、`ecat_cm_isr_dc`、CPU1 `ecat_cpu1_esc_scope`（带测试点交接，非默认 target） | T1b（假 BASEPRI）、T10（SCHED_FIFO 线程扮演中断；含 DC、PD、丢站、SDO 压测、丢回复） | 没有 |
| 第二阶段评审修复 | 回复必须与同下标请求匹配（port 的 `nicdrv.c`，选项 `OSHW_F2838X_CM_RX_MATCH` 默认 1）；破坏性重配置要连续两次检查确认；回显检查/PD 的 VALID 不再把 SAFE-OP 周期当有效（新标志 `ECAT_PD_IF_OP`）；中断版 rx 超时按每帧限制；输出 HOLD/重用改为每周期重写 IOmap；中断版先打日志再进 OP | 以上镜像 | T0–T10 全 PASS | 没有 |

**没做 / 剩下的缺口**（`cm/README.md` §17.3）：被重配置的 DC 从站不重新做 DC 初始化（只是状态报告正确）；中断结束时离下一个截止时刻太近就跳过的安全网没做；同类型的旧应答（旧 LRW 配给同一组的新 LRW）仍会被收下；从站自己离开 OP 而 WKC 仍完整时主站不触发状态检查（以前就是这样）；轮询版进 OP 后的日志刷新没改（已上板验证的行为）。

**第二阶段的预期数值全是推断**：回显滞后 1–2、DC 锁定几秒、`iterm` ≈ 两块板晶振的 ppm 差、中断 `entry` 1–2 µs、`isr` 60–75 µs、周期误差 ±1 µs、`pd_cm_outputs/inputs` 每周期几 µs。

---

## 3. 拓扑建议

**核心事实（来源 `research/04_topology_and_slave.md`，依据 Beckhoff ESC 数据手册）**

- ESC 不看、不改目的 MAC，只把源 MAC 的 bit1 置 1；P1 没链路时帧从 P0 回环。数据手册明确说主站与第一个从站之间不能放非网管交换机（`research/esc_datasheet/sec1.txt:1830-1836`）。
- 经学习型交换机：广播帧去程和回程各泛洪一次；1–4 kHz 周期 PDO 每周期 2 个广播帧，即 2000–8000 帧/秒打到每台主机，还会被 Wi‑Fi AP 以基本速率发到空口（按 6 Mbit/s 粗算 1 kHz 约占 50%，4 kHz 超过 100%、该射频瘫痪；估算值，`research/04` §4.2）。
- P0 和 P1 同时接入同一局域网会形成二层环路和广播风暴；P0 在局域网上而主站把 0x0100[0] 写成 0（SOEM 对第 2 个及以后的从站就这样写）会让 ESC 反射所有广播。
- SOEM 默认源 MAC 01:01:01:01:01:01 是组播地址，交换机可能丢，Linux bridge 一定丢。**当前 CM 构建有意保持这个默认值**（`cm/soem_port/config/f2838x_cm_options.cmake` 末尾注释：为了和 Linux SOEM 的帧逐字节相同），直连时无所谓。只有必须经过交换机/bridge 时，才在这个选项文件里加一行 `set(EC_PRIMARY_MAC ...)`，改成单播、bit1=0、置 bit1 后不等于任何真实设备 MAC 的地址（例如不能用 <end0-mac 清掉 bit1 后的地址>，置位后就是 LubanCat end0；`research/04` §3.3）。上游不用动。

**当前接线（以 `research/00_user_topology_update.md` 为准，由用户插线）**：EtherCAT 一律不进局域网；局域网上只剩鲁班猫 end0（SSH）和家用设备。

| 阶段 | 接线 | 目的 / 状态 |
|---|---|---|
| A. run1（已做，[上板]） | 28388 J4（CM 主站）直连 J5（ESC P0），J6 空 | CM 探针对自家 ESC |
| B. 串链（**当前，run3 用的就是它**，[上板]） | 链头线：Zynq PS **或** 28388 J4 → F28P65 P0(IN，两网口侧上面那个)；固定线 F28P65 P1(OUT，下面那个) → 28388 J5；28388 J6 空 | 站 1 = F28P65 ESC（独立晶振；Zynq 会话的 RAM 程序 `ecat_emu.c`，TI `ESC_initHW` + PDI emulation，SII = TI f28p65x pdi_test bin，身份 0x59D/0x10003201 rev 1，无 PDO），站 2 = 28388 ESC（CPU1 `ecat_cpu1_esc`，SII = `hw/sii/f2838x_esc_test.bin`，rev 0x100，带回显） |
| C. 建议（未采购） | LubanCat 加 USB 千兆网卡（r8152 / ax88179 内核模块已确认存在）直连链尾空的 P1/OUT 口（或 J5 前），在该卡上抓包或跑 esc_sim/上游 SOEM；end0 只走 SSH | 对真实 ESC 的上游 SOEM 参照；录下真实线上帧（与模拟器黄金 pcap 只能比开头的广播初始化，见 4.1） |

串链的使用规则：
- **链头线谁测谁插**：默认插在 Zynq PS（Zynq 主站，F28P65 板归 Zynq 会话）；CM 要当主站时把链头线从 Zynq PS 拔下插到 28388 J4（run3 就是这样做的）。同一时刻只有一个主站有 link，没插链头线的主站没有 link、不发帧；两边都有“先静默再发”的防护。
- F28P65 跑的是 RAM 里的 `pdi_hal_test`/`ecat_emu.c`，**断电后由 Zynq 会话重新加载**；CM 上板前要确认它在跑（否则站 1 不应答，链断）。
- 两片 ESC 时钟独立，可以测 DC 漂移补偿。
- 以后有 USB 网卡时，鲁班猫的网卡接链尾空口，end0 不动。

补充：
- 28388 的 J4 PHY、P0 PHY 和 MCU 共用一个 25 MHz 晶振（经 CDCLVC1104），所以**单卡 J4↔J5 测不出 DC 漂移**（`research/04` §5.2；[推断]，原理图网表是脚本近似提取）。串链后站 1（F28P65 自己的晶振）与站 2 之间才有真实漂移。
- 需要看线上帧：隔离小网里用带镜像口的交换机，或 LubanCat 两块 USB 网卡 + `tc mirred` 透明转发。不要用 Linux bridge。
- J4 **绝不**接局域网。CM 的先听 10 s（promiscuous）只是启发式：一个恰好安静 10 s 的局域网仍会被当成直连，接着 `ecx_config_init` 的广播写就会发进局域网。安全只靠接线（`cm/README.md` §11.6）。
- 板子丝印存在分歧：SPRUIL8B Table 2 把以太网 RJ45 标成 J5、J4 为 USB；任务说明与原理图/BOM 分析都说 J4 是 CM 以太网口。run1/run3 的上板结果（J4 ↔ J5 能通、J4 → F28P65 → J5 的链能通）与“J4 = CM EMAC、J5 = ESC P0”一致，没有发现矛盾。

---
## 4. 硬件就绪后的测试步骤

通用前提：**与正在用板子的会话确认**（主会话做所有上板运行；链头线在 Zynq PS 时 CM 没有 link）；链头线插在 28388 J4、固定线 F28P65 P1 → 28388 J5 已接好、F28P65 正在跑 `ecat_emu.c`；J4 不接局域网；不要定义 `USE_20MHZ_XTAL`。每一步通过后再做下一步。

c2k 命令：run1 的探针命令是 [上板] 已执行的（`hw/run1/RESULTS.md`）；run3 的 RESULTS 只记了镜像和结果，没有记命令；下面 4.3 以后的命令来自 `cm/README.md` §14.6/§15.10/§16.7，**我没有运行过**（参数对照 `c2k.py` 源码核过：`run` 接受多个目标、`--any-out`、`--baud`、`--uart-seconds`、可重复且**按顺序**匹配的 `--expect`（纯子串匹配 `text.find`，不是正则，所以 `slave(s)` 里的括号没问题），`c2k.py:1055-1071`、`2048-2061`。另外 `run` 在启动后约 1.5 s（`--settle`）会把每个核 halt 一下读 PC、确认已离开 boot ROM，再继续运行，`c2k.py:1366-1384`；这时 CM 还在等 CPU1 心跳/链路，预计无影响）。

另外注意：
- `c2k run` 会**覆盖** CPU1 和 CM 的 flash，另一个会话之后要自己恢复它的镜像。
- 板子在 c2k 结束后继续运行：探针每 100 ms 发一个 BRD，`ecat_cm_slaveinfo` 每 1 ms 发过程数据帧，直到复位或写 `ctrl.stop`。flash 里的镜像每次上电也会自动跑（先听 10 s 之后就发）；run3 结束时 CM flash 里是 `ecat_cm_slaveinfo`，之后别的会话是否改烧不知道。**J4 接回局域网之前，先擦掉或换掉 CM 镜像。**
- 调试器连接会经 GEL 复位核，会打断周期；一般直接断电，只有要读变量时才连。
- 要和板上的镜像核对，比较 ELF 装载段，不比文件哈希（CM 的 .out 不是逐字节可重现的）；`cm/README.md` §17.5 / §16.7 有当前哈希。

### 4.0 28388 需要什么固件才会应答（已就绪，供复核）

- CPU1 必须跑 ESC 初始化，否则 ESC 不应答：用 `ecat_cpu1_esc`（伴随固件 + `cm/cpu1_esc/esc_cpu1.c`，PDI emulation 开，带过程数据回显）。run1 的 `C1: ESC init flags=0x000B`（CLOCKED | MEM_INIT | PDI_EMU，EEPROM 空白）。
- ECAT 时钟必须用 SYSPLL/2（不能用 `ESC_initHW` 里的 AUXPLL 500 MHz：`ethercat_slave_cpu1_hal.c:1071-1073` 把 AUXPLL 设成 25×20 = 500 MHz，而 `device.c:141` 让 CMCLK = AUXPLL/1，CM 就会跑在 500 MHz）。本构建 `cm/cpu1_esc/esc_cpu1.c:118-120` 用 SYSPLL/2、不碰 AUXPLL（源码核对；日志里的 `CMCLK=125000000` 是 CPU1 按配置报告的值，不是测量值；中断镜像会在 CM 上用 IPC 计数器实测 CPU timer 的频率，`measured ≈125000000`）。
- SII EEPROM 是 U18 CAT24C16。**现在已写入** `hw/sii/f2838x_esc_test.bin`（`hw/sii/make_sii.py` 生成：TI 头 + STRINGS/GENERAL/FMMU/SYNCM/RXPDO 0x1600/TXPDO 0x1A00，2 个 UINT16 输入 + 2 个输出；Rev 0x100，SYNC 脉冲宽度字 = 0）：Zynq 会话经用户同意写入，写之前的备份 `hw/sii/backup_28388_before.bin` 全 0xFF（`hw/run3/RESULTS.md`）。证据：run3 的 slaveinfo 读出站 2 = `C2K_ESC_TEST`、rev 0x100、32/32 位。写入后 CPU1 的 `ESC init flags` 预期是 0x000F（多出 `ESC_CPU1_F_EEPROM_OK`，`esc_cpu1.h:33-37`），RESULTS 里没有记录这个值。
- 换 ESC 属主（CPU1 ↔ CM）之后必须断电重启（`research/04` 引 UG 第 5 章）；EEPROM 再写之前先备份。
- 28388 SII 的 SYNC 脉冲宽度字为 0（`hw/sii/f2838x_esc_test.bin` 字 2），按 ESC 手册这是“循环确认”模式：CPU1 不读 0x098E，第一个脉冲之后 SYNC0 引脚保持有效，示波器在 SYNC0 引脚上不会看到周期脉冲（推断）。

### 4.1 LubanCat SOEM 对真实 ESC 链（可选，需要 USB 网卡，用户尚未决定购买；不再是上板的前置条件）

SII 已写入、CM 已能识别从站（run3），所以不再需要这一步才能上板。它的价值是：用已验证过的上游 SOEM 在真实 ESC 上给出逐帧参照，以及为 DC（4.6 第 3 项）提供对照。网卡名下面写作 `ecat0`，以 `ip link` 实际为准；**不要动 end0**。要接在链尾空的 P1/OUT 口（F28P65 之后的链上是 2 个从站，单接 28388 J5 时是 1 个）。


LubanCat 上 NetworkManager 在运行（2026-12-09 只读核对：`systemctl is-active NetworkManager` = active，netplan `00-default-use-network-manager.yaml`），新插的 USB 网卡默认会被它接管并发 DHCP / IPv6 RS 等非 EtherCAT 帧。所以 link up 之前先把它设成不受管、关掉 IPv6（都是运行时设置，重启即失效，不写配置文件；做法同 `igh_netns_up.sh`）。插卡的那一刻 NM 可能已经发了几帧 DHCP，对直连的 ESC 无害（0x0100[0] 复位值为 1，ESC 默认就销毁非 EtherCAT 帧，`research/04` §2.5；SOEM 也会把第 1 个从站写成 1），但会出现在抓包里。

```bash
ssh -o BatchMode=yes root@<lubancat-ip>
ip -br link                                   # 找到新网卡（r8152/ax88179 一般叫 enx<MAC>），确认不是 end0
nmcli device set ecat0 managed no             # 运行时生效，不持久
sysctl -w net.ipv6.conf.ecat0.disable_ipv6=1
ip link set ecat0 up                          # 不配 IP；这是新网卡，不是 end0
cd /root/ecat/soem/build/samples
./slaveinfo/slaveinfo ecat0 -map              # 先看从站数、AL 状态、Man/ID
./eepromtool/eepromtool ecat0 1 -i            # 只读头部
./eepromtool/eepromtool ecat0 1 -r /root/ecat/sii_backup.bin   # 备份 SII
./eepromtool/eepromtool ecat0 1 -w /root/ecat/f2838x_esc_test.bin  # 之前把 hw/sii/ 的 bin scp 过去；断电重启板子后再测
```

`-r` 读多少由 SII 字 0x3E 决定：`(值+1)×128` 字节，上限 512 KB（`samples/eepromtool/eepromtool.c:340-341`）。EEPROM 空白时这个字是 0xFFFF，所以会读满 512 KB，耗时远长于正常的 2 KB；文件里只有前 2 KB（CAT24C16 的容量）有意义，其余是地址回绕的重复内容（推断）。

参照二进制：`/root/ecat/soem/build/samples/*` 是上游默认选项（EC_MAXBUF 16）编的，帧里的 index 字节和 CM（EC_MAXBUF 4）不同。要和 CM 的帧逐字节比较，用主机测试留下的 `/root/ecat/cmport_fix/bin/si_up_cm8`（上游 `slaveinfo.c` + 上游 Linux nicdrv + cm8 选项；2026-12-09 只读核对文件存在）在同一块网卡上再跑一次并抓包。

| 看什么 | 成功 | 失败时说明什么 |
|---|---|---|
| `slaveinfo` | 链尾口接入时 2 个从站（站 1 Man 0x0000059D / ID 0x10003201 / Rev 0x1，站 2 `C2K_ESC_TEST` Rev 0x100，与 hw/run3 的 CM 结果一致）；只接 28388 J5 时 1 个，Man 0x0000059D、ID 0x10003201、Rev 0x00000100（Man/ID 与 TI 的 `f2838x_cpu1_pdi_test_app.bin` 相同，TI 原镜像 Rev 是 0x1，本仓库 `hw/sii/make_sii.py` 改成 0x100 以示区别；已用 Python 解析两个 bin 的头部核对） | 0 个从站：ESC 没初始化（CPU1 镜像不对）、网线 / 端口没 link |
| 端口状态 | slaveinfo 的 `Activeports:1.0.0.0`（P0 open、其余 closed）。SOEM 例程不能读任意寄存器，要看原始 0x0110 需另写小工具，或用 IgH `ethercat reg_read`（要把 IgH 另行绑到这块网卡，目前只绑 veth） | 网卡没有 carrier：P0 没 link，PHY 复位未释放（GPIO155）或 CPU1 没跑 ESC 初始化 |
| 写 SII 后 | 断电重启后 CPU1 打印 `ESC init flags=0x000F`，slaveinfo 显示新身份和 32/32 bit 的 PDO，进 SAFE-OP | 仍是 0xFFFFFFFF：SII 没写进去或校验和不对 |
| `simple_ng ecat0` | 进 OP；WKC 与 slaveinfo 的 `Calculated workcounter`（应为 3）相同、不报 wrong | 到不了 SAFE-OP/OP（AL 状态不跟随 AL control）：PDI emulation 没开（`flags` 里没有 0x0008）或 CPU1 镜像不对。进了 OP 但 WKC 小于计算值：SM/FMMU 配置和 SII 不符，先查 SII 的 SYNCM/PDO 类别 |

抓包：`tcpdump -p -i ecat0 -w ...`。和 `lubancat/pcap/soem_slaveinfo_map.pcap`（模拟器 2 个从站的黄金抓包）只能比开头那段与从站无关的广播初始化（`src/ec_config.c:67-118`，前 16 个左右请求）；从数从站的 BRD 开始，帧序列取决于从站数和 SII 内容，真实单个 ESC 一定不同。这一步录下的抓包（尤其是 `si_up_cm8` 那份）才是 CM 上板时的参照。注意 SOEM 会给网卡打开 IFF_PROMISC（`oshw/linux/nicdrv.c:164-166`）。

4.1 之后要把网线从 USB 网卡改回原位（J5 / 链尾）再做 4.2 以后的步骤；4.2 以后只需要现有的链，不依赖 4.1。

### 4.2 CM 探针（原始 BRD）

- run1（[上板]，直连 J4↔J5，修复前镜像）：
  ```bash
  cd E:/C2000
  python c2k.py run E:/C2000/ecat_master/hw/run1/ecat_cpu1_esc E:/C2000/ecat_master/hw/run1/ecat_cm_probe \
    --board f28388d --any-out --baud 115200 --uart-seconds 25 \
    --expect "link up 100 Mbit/s full" --expect "wkc=1"
  ```
  预期（该文件所记）：`phy(open) id=2000:a240 ... sor1=0fcf`，`link up 100 Mbit/s full duplex`，`reply idx=1 wkc=1 adp=0x0001 data=0x0091`，摘要 `to=0 dup=0 ecat_other=0 non_ecat=0 rbu=0 miss=0`。
- run3（[上板]，两从站链，评审修复后的探针）：`reply idx=1 wkc=2 adp=0x0002 data=0x0091`，先听 10 s、promiscuous、CPU1 心跳检查按设计工作；用 `cm/out/ecat_cm_probe` 重跑时把 `--expect` 换成 `"wkc=2"`，`--uart-seconds 25` 仍够。
- 失败判断：`wkc=0` 且 `to` 随 `tx` 增长 = ESC 没初始化；`dup>0` = 回路里不止预期的 ESC 或有环；`TX stopped: frames received while listening ...` = 先听窗口收到了帧，J4 在局域网上，不要强制发送；`nic_open failed rc=-9/-10/-11` 的含义和逐项检查表见 `cm/README.md` §8。

### 4.3 CM SOEM `slaveinfo_only`（run3 [上板] 通过；当前 `out/` 版本未重跑，见 4.5 第 0 步）

```bash
cd E:/C2000
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc E:/C2000/ecat_master/cm/out/ecat_cm_slaveinfo_only \
  --board f28388d --any-out --baud 115200 --uart-seconds 30 \
  --expect "2 slave(s), expected WKC 3" --expect "slaveinfo done" --expect "summary:"
```

预期（run3 的输出，两从站链）：`2 slave(s), expected WKC 3, IOmap 8 bytes (O 4, I 4, 1 segment(s))`，站 1 `M:0000059d I:10003201` rev 1、站 2 `C2K_ESC_TEST` rev 0x100，延时 640 ns，SAFE-OP，`slaveinfo done`。当前版本另有 `options:`、`identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok`，结束时两行 `summary:`（第二行应为 `state checks 0 recoveries 0 deferred 0 | echo not-OP 0 | dc recovered 0 | port: replies not matching their request 0`，`cm/README.md` §16.7）。注意这个模式不是纯只读：和上游 slaveinfo 一样会写站地址、FMMU/SM，`ecx_config_map_group` 映射完就请求 SAFE-OP（`src/ec_config.c:1336-1343`），只是不进 OP。失败判据与调试变量（`g_ecat`、`g_oshw_mac_emac`、`g_nic_stats`、`g_nic_mmc`）见 `cm/README.md` §11.6。

### 4.4 CM 周期 OP（`ecat_cm_slaveinfo`，run3 [上板] 通过；当前 `out/` 版本未重跑）

```bash
cd E:/C2000
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc E:/C2000/ecat_master/cm/out/ecat_cm_slaveinfo \
  --board f28388d --any-out --baud 115200 --uart-seconds 40 \
  --expect "identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok" \
  --expect "all slaves OP" --expect "cyclic loop" --expect "cyc "
```

预期（run3 实测值；当前版本除开头的 `E` 外预计相同，推断）：`all slaves OP`，之后每秒一行 `cyc N wkc 3/3 err E noframe 0 overrun 0 lat a..b ns exec c..d ns per e..f ns`，`E` 只在进 OP 后头几十 ms 增长（CPU1 第一次写 SM1 之前，run3 是 75），之后 `err/noframe/overrun` 保持 0。[推断] run3 那次的 CPU1 回显只有 2 Hz（见 2.3），SOEM 在映射时就写了 SM1（`src/ec_config.c:619-668` `ecx_map_sm()`），回显只看 SM1 的使能位（`cpu1_esc/esc_cpu1.c` `esc_cpu1_echo()`），所以那 75 个错误很可能是在等 CPU1 下一次 500 ms 轮询；当前的 CPU1 镜像约每 1 ms 回显一次，开头的 `E` 预计接近 0。如果仍是几十，说明这个解释不对，要报告；`lat` 0–1.8 µs，`exec` 37–41.5 µs，`per` −1.5…+1.7 µs。调试器看 `g_ecat.cycles / wkc_errors / wkc_noframe / overruns / lat_hist[] / per_err_*`；停止：`g_ecat.ctrl.stop = 1`。用调试器暂停 CM 会触发从站 SM watchdog（常见 100 ms），恢复后 `check_state` 会 ACK 并重回 OP，属预期（当前版本要连续两次检查确认才重配置，大约晚 100 ms）。要单步调试，用 `build.py ecat_cm_slaveinfo --opt off` 重编。

### 4.5 第二阶段上板顺序（全部未执行；每步的完整预期值、失败表见括号里的 README 节）

先把镜像准备好：CPU1 `ecat_cpu1_esc`、`ecat_cpu1_esc_pd`、`ecat_cpu1_esc_scope`；CM `ecat_cm_master`、`ecat_cm_pd`、`ecat_cm_isr`、`ecat_cm_isr_dc`（均在 `cm/out/<target>/<config>/`）。README 各节里写的 SHA-256 有几处已过时，当前值以 `cm/README.md` §17.5 / §16.7 为准，或直接比装载段。

| 步 | CPU1 / CM | 看什么 | README |
|---|---|---|---|
| 0（必做，先于其余） | `ecat_cpu1_esc` + `ecat_cm_slaveinfo`，再 `ecat_cpu1_esc` + `ecat_cm_slaveinfo_only`（即 4.3、4.4） | 和 hw/run3 一致（WKC 3/3，lat/exec/per 同量级）；多出的只有 `options:`、`identity check ... ok`、`echo check ... off`、`summary:`。不对时：用 hw/run3 的二进制（`hw/run3/ecat_cm_slaveinfo/CM_FLASH/...`）确认链本身没问题，再按改动排查——先 `-D OSHW_F2838X_CM_RX_MATCH=0`，再 `-D APP_ID_POLICY=0` | §16.7 第 0 步 |
| 1 | `ecat_cpu1_esc` + `ecat_cm_master`（身份检查策略 2 + 回显检查 + DC） | `identity check ... ok`；`DC: reference clock features ...: 64-bit DC`（32 位警告 = PI 结果不可信）；`DC: static drift compensation done: 15000 frames in N ms, 0 without reply`（N 预估 300–800）；两条 `DC: SYNC0 slave ...` 不能带 `(NOT ACTIVE)`；每秒四行：`cyc`、`echo s2:`（lag 1–2，stall/jump/mism 0）、`dc: err ... iterm ... lock`（几秒内 lock 1；`|iterm|` < 约 100 ns/ms，≈ F28P65 与 28388 的晶振差 ppm）、`dc diff s2:`（预期几十 ns，推断） | §14.6 |
| 2 | `ecat_cpu1_esc_pd` + `ecat_cm_pd`；再带 `-D ECAT_PD_DEMO_PAUSE_AT=25000` 测丢失与接管；再带 `-D ECAT_PD_DEMO_TRIGGER=1` 测同步触发；`ecat_cpu1_esc` + `ecat_cm_pd` 测回退 | `pd: layout 0x...`、`pd: owner cpu1`、`torn 0`、CPU1 `busy 0`、`C1: pd echo s2 ok` 滞后 2–4 tick（推断）；暂停用例的 `lost 1` 与 `owner app → cpu1`；同步触发时 `frame lag 1:~1000` 且无其它 bin。`torn`/`busy` 持续增长 = 一致性假设（32 位访问原子）不成立，要报告 | §15.10 |
| 3 | `ecat_cpu1_esc_scope` + `ecat_cm_isr`（`--expect` 顺序：`C1: ESC init flags` → `cycle interrupt: CPU timer 0 at` → `all slaves OP` → `cycle interrupt: on` → `isr: entry` → `echo s2: ok`） | `measured ≈125000000`；每秒 `isr: entry ... start ... isr ... load ... late 0 early 0`；`cyc` 与轮询版同量级；没有 `osal: N mutex misuse`；`overrun` 0。不对时：`cycle interrupt: on` 后没有 `cyc` = 中断没进来（`g_isr_cm.arms`、`vtor` 应为 0x1FFFE800、`PRIMASK was 1`）；CM 日志停住可能是 fault | §16.7 第 1 步 |
| 4 | 同第 3 步的镜像，示波器（**先问用户能不能接探头、接在哪里**）：CH1 → J2-7（GPIO27，地 J2-8），CH2 → J2-3（GPIO9，地 J2-4），≥ 100 MS/s，CH1 上升沿触发 | CH1 周期及抖动（预期 1.000 ms、亚 µs，推断）、CH1 高电平 37–42 µs、CH2→CH1 约 15–19 µs、CH2 宽度 60–75 µs（这几个数也都是推断：37–42 µs 来自轮询版 run3 的 `exec`，其余按代码估算），与同时间的 `isr:` 行对照。J2 的 1 号脚位置和 9/10 脚（网表读出 9 脚空、10 = 3V3）没有对着实物核对 | §16.4、§16.7 第 2 步 |
| 5 | 可选：`ecat_cm_isr` 加 `-D APP_ISR_SPIN_US=0` | 量“中断本身”的时序（不带等待）；做完用默认选项重编 | §16.7 第 3 步 |
| 6 | `ecat_cpu1_esc_scope` + `ecat_cm_isr_dc` | DC 的 PI 放进中断：同第 1 步的 DC 行加 `isr:` 行；示波器上 CH1 平均周期 / 第 3 步的 ≈ 1 + `iterm` × 10⁻⁶（比比值，不比绝对值） | §16.7 第 4 步 |
| 7 | `ecat_cpu1_esc_pd` + `ecat_cm_isr`（CPU1 控制环 + 中断周期） | 同第 2 步，加 `isr:` 行；要同时看测试点，`build.py ecat_cpu1_esc_pd -D ECAT_CPU1_SCOPE_PINS=1`，做完重编默认 | §16.7 第 5 步 |

命令格式同 4.3/4.4（`python c2k.py run <CPU1 目录> <CM 目录> --board f28388d --any-out --baud 115200 --uart-seconds <30–50> --expect ...`），具体 `--expect` 列表直接抄对应 README 节。表里和 README 里的 `build.py ... -D ...` 变体要在 `E:/C2000/ecat_master/cm/build` 下运行（README §16.7 第 3、5 步和 §15.10 第 2、3 步紧跟在 `cd E:/C2000` 的代码块后面，照抄会找不到 `build.py`；也可以写全路径，build.py 按自身位置找文件）；变体会覆盖同一个 `out/` 目录，做完用默认选项重编后 CM .out 的文件哈希会和 §17.5 不同（不是逐字节可重现的），以装载段为准。可选的调试器变量：CM `g_ecat.id_*`、`g_ecat.echo[0].lag_hist[]`、`g_ecat.dc_iterm`、`g_ecat.slave[2].dcdiff_*`、`g_ecat.isr_*`、`g_isr_cm`、`g_pd`；CPU1 `g_pd_cpu1`、`g_pd_demo`、`g_cpu1_flags`（`ecat_cpu1_esc_scope` 或带 `ECAT_CPU1_SCOPE_PINS=1` 的镜像应含 0x80；其余镜像正常上电启动时是 0x3F，`common/ecat_ipc.h:46-53`）。

### 4.6 DC

分三步，各自独立：
1. **同源（J4↔J5 单卡）**：只能验证 SOEM 的 `ecx_configdc` 算出传播延迟并写 0x0920（`src/ec_dc.c:301`）、0x0928（`src/ec_dc.c:405`）——run3 已经看到延时（站 2 = 640 ns）。不能验证漂移补偿（PTP 与 IPC 走速一致，run1 的结论）。
2. **独立晶振（串链，F28P65 + 28388；现在就是这条链）**：站 1 = DC 参考时钟。运行 `ecat_cm_master`（轮询）或 `ecat_cm_isr_dc`（中断），见 4.5 第 1、6 步。判据：`DC: reference clock features` 为 64 位；`dc:` 行 `lock 1` 且误差在 ±几 µs；`iterm` 稳定在两块晶振的 ppm 差；站 2 的 0x092C（`dc diff s2:`）收敛不发散。0x092C 的符号约定按 ESC 数据手册（sec2.txt:4229-4245），主机上 esc_sim 的 0x092C 恒为 0，**符号和数值只能上板才看得到**。F28P65 一侧是 Zynq 会话的固件，开 SYNC0 对它的影响按推断无害，未验证。
3. **LubanCat 对照（需要 USB 网卡）**：`/root/ecat/rootcg.sh ./ec_sample/ec_sample ecat0 1000`（第二个参数单位是 µs，`ec_sample.c:318`；经 `rootcg.sh` 才拿得到 SCHED_FIFO，`osal/linux/osal.c:117` 设失败时 ec_sample 不检查，会以普通优先级跑）对真实 ESC，作为 DC 行为的参考。模拟器的 0x092C 只是粗略模型，不能当参考。

---

## 5. 风险与未决问题

**风险（按严重性）**

| 风险 | 来源 / 状态 |
|---|---|
| EtherCAT 帧进入家庭局域网：广播风暴、MAC 漂移、SSH 中断 | 接线保证；固件的先听 + 守卫只是启发式。CM flash 里一直留着会上电自动跑的镜像（run3 结束时是 `ecat_cm_slaveinfo`） |
| **当前 `out/` 的 `ecat_cm_slaveinfo`/`_only` 不是上板验证过的二进制**（第二阶段加了身份检查、nicdrv 应答匹配、状态检查改写等） | 下一次上板 4.5 第 0 步先回归；hw/run3 的二进制作退路，按选项分段排查（`OSHW_F2838X_CM_RX_MATCH=0`、`APP_ID_POLICY=0`） |
| 第二阶段全部功能（身份/回显/DC、PD 接口、中断周期、BASEPRI 锁）只编译 + 主机测试 | 主机的 mutex 是上游 pthread 的，BASEPRI 版只有假寄存器的单元测试（T1b）；“BASEPRI 足以保护主循环与中断之间的 SOEM 状态”是按 `research/02` §7.3 和对 nicdrv.c 的核对推断的 |
| 中断周期的时序假设：CPU timer 0 的速率与 CMCLK、NVIC 优先级、VTOR 切换、中断延迟、主循环屏蔽中断的最长时间（预估 ≤ 15 µs，20 µs 提前量是否够）、flash 等待对抖动的影响 | 全是推断；上板后看 `isr hist entry` 和 `late` |
| 中断周期丢帧时要等满 rx 超时，约 40 µs/70 µs 的中断时间用于忙等回帧；每帧限制已做（主机上 T10 丢回复用例：负载 ≈ 52%，0 overrun） | 主机结果；CM 上没有 Linux 那种 RT 限流兜底（推断） |
| 周期仍是单上下文（轮询版）：`check_state` / 重配置阻塞周期；OP 中不能 SDO；mutex 在默认配置下是空操作，不能在中断里调用 SOEM（误用只计数）。中断版把 `ecx_mbxhandler` 留在主循环做阻塞调用 | 设计限制。真实链上从站是否支持 CoE 不知道，所以中断镜像的 SDO 压测默认关；esc_sim 没有邮箱协议，邮箱/CoE/FoE/EoE 全没测过 |
| DC：SYNC0 开启后的行为、两片 ESC 是否 64 位 DC、静态漂移补偿是否有帮助、PI 在真实晶振上的收敛和锁定、0x092C 符号；28388 的 SII SYNC 脉冲宽度 0 = 循环确认（引脚常有效）；重配置后的 DC 从站不会恢复 DC（未实现） | 全部未上板；主机上 esc_sim 的 DC 模型很粗 |
| CPU1↔CM 共享内存协议：假设两核对 MSGRAM 的 32 位对齐访问是单次总线访问、C28x 不需要屏障；MSGRAM 访问时间、`pd_cm_outputs/inputs` 的周期开销（会推迟帧发送）、CPU1 定时器中断时长、IPC 标志 4 中断路径 | 推断；主机压力测试去掉屏障也 0 不一致，所以没证明屏障必需；`torn`/`busy` 增长是上板的失败信号 |
| CPU1 栈余量：M1 整块被 0x3F8 字的栈占满，PD 中断 + 格式化器用到它，没量 | 未测 |
| CPU1 回显（上板）与主站周期不同步，计数器每周期 +0 或 +1（9882/117），回显滞后 1–2 个周期 | [上板] Zynq 主站测量；严格 +1 需要同步触发（PD 接口的 IPC 触发模式，未上板） |
| CM flash 的 SECTOR4 已满，`ecat_cm_isr*` 溢出到 SECTOR5（链接命令允许） | 再加代码继续往 SECTOR5 长；只有 CM_FLASH 配置 |
| 同类型的旧应答仍会被收下（旧 LRW 配给同一组的新 LRW、旧 AL 状态读配给新的）；从站自己离开 OP 而 WKC 完整时不触发状态检查 | `cm/README.md` §17.3，已知，未处理 |
| 回显检查/PD 的有效性依赖 OP 状态检查周期（约 100 ms）：一次 AL 读没应答会让回显检查暂停一个检查周期 | 宁可少查不误报；主机 `notop` 0–178 |
| CM 的 .out 不是逐字节可重现的，文件哈希只说明“是不是这一次的文件” | 用 ELF 装载段比较 |
| EMAC DMA 可达 RAM：S0–S3、E0；C0/C1 仅 CPU（SPRSP14E §8.3.8.8/8.3.8.9，`research/01` §B.4 转述）；E0RAM 已用约 94%；不要把 `.bss` 或 NIC 缓冲挪进 C0/C1 | 文档（未实测） |
| CM_FLASH 向量表：flash 里的 `.vftable` 没被烧写，表放进 C0RAM | 正常启动与轮询周期已上板；fault 向量与 VTOR 切到 RAM 表（中断镜像）未上板 |
| `hw/run2` 快照是修复前的 SOEM 镜像 | 已改名 `hw/run2_STALE_prefix_do_not_flash`，用 `cm/out` 重新做快照 |
| 8 个 RX 描述符固定在预编译库里；局域网后台广播可能填满（RBU），丢 EtherCAT 帧 | 直连时应为 0；run1 `rbu=0` |
| `EC_MAXBUF`=4：`ecx_getindex` 缓冲耗尽时会静默复用在途下标；已加运行时检查（段数 + BlockLRW + 主循环可能在途的 1 帧） | 已缓解，主机验证 |
| 缩小 `EC_MAXMBX` / `EC_MAXEEPBITMAP` 会静默禁用邮箱或让 SII 类别读成 0xFF | 保持默认 1486 / 4 KB |
| PHY strap：run1 SOR1=0x0FCF 与推断的 0x0FC3 有差，PHY 地址 1 能访问，ID 0x2000:A24x，已读到；DP83822 的 BMSR latched-low 陷阱已修 | [上板] 已确认可用 |
| 同一 LAN 上还有别的主站/ESC 时，index 串扰、回帧重复 | 拓扑保证 |
| 单 ESC 链上的“链头线”协调：CM 当主站时 Zynq 会话的主站没有 link，F28P65 断电后要由 Zynq 会话重新加载 | 靠两个会话协调 |
| 许可（GPLv3） | 见第 1 节 |
| 一个 LubanCat 内核问题：非 RT，无 `isolcpus`，空闲最大延迟 0.5–0.7 ms；T10 要 SCHED_FIFO，测试脚本在运行期把自己放进根 cgroup（不持久） | 实测 |
| IgH 模块用 gcc 15.2 编、内核用 gcc 14.2 编（vermagic 一致，已运行，但是潜在风险） | 观察 |

已缓解的旧风险：“CM 应用不检查从站数和身份”（现在有身份检查，默认镜像告警、`ecat_cm_master` 和 `ecat_cm_isr_dc` 拒绝进 OP，主机 T5 通过，未上板）；“SII 内容未知”（已写入，见 4.0）。

**未决问题**

- 是否购买 USB 千兆网卡（最好 2 块）和带镜像口的交换机——用户决定。
- 链头线接 Zynq 还是 28388 J4 的协调（两个会话共用 F28P65）。
- 第二阶段上板的顺序和时间：4.5 的第 0 步回归是前提；示波器测试点接不接、接在哪由用户决定。
- 家用交换机/路由器型号及其对组播源 MAC、未知单播泛洪、storm control 的行为（未知）。
- F2838x CM 是否实现 DWT CYCCNT；EMAC DMA 能否访问 MSGRAM/flash（未查 TRM SPRUII0 §3.12）。
- 产品用途：自用还是出货；若出货，rt-labs 商业许可条款（按设备还是按项目）与 GPLv3 对 CPU1/CPU2 固件、TI 运行库的影响（需法务判断）；是否需要签（免费的）ETG/Beckhoff 主站授权协议。
- 真实链上 CM 的周期和从站数上限：只有 2 从站、1 ms 周期的实测（exec 37–41 µs）；更多从站、更短周期没有预算或测量（中断版预期 `isr` 60–75 µs、负载 6–8%，推断）。
- CoE/SDO 在真实从站上是否可用（F28P65、28388 的邮箱支持）；OP 中的邮箱流量是否需要。
- 逐从站 DC 重新初始化（0x0920/0x0928/0x0930/SYNC0）是否要做（`cm/README.md` §17.3）；中断结束时“离下一个截止时刻太近就跳过”的安全网是否要做。
- 28388 SII 的 SYNC 脉冲宽度是否改成非 0，以便 SYNC0 在示波器上可见、以及将来用 SYNC0 触发 CPU1 回显。

---

## 6. 方案对比

依据 `research/03_alt_masters.md`（含编译探针；除 SOEM 外都没在 CM 上运行过）。

| 方案 | 许可 | 对 CM 的适配 | 我们做到的 | 评价 |
|---|---|---|---|---|
| **SOEM v2.0.1（裸机）** | GPLv3 / rt-labs 商业 | 核心不调 malloc，`EC_MAX_MAPT=1` 时无线程；ecx_contextt 默认 191 768 B 放不下，当前 cm8 选项 31 816 B（EC_MAXIOSEGMENTS 3；修复前为 4 时 31 824 B）；核心 .text 链接前约 32 KB，链接进镜像约 22.7 KB | 移植、编译、主机逐帧验证；上板：探针、slaveinfo、OP + 1 kHz 轮询周期（hw/run1、hw/run3） | **首选**（学习/bring-up），也是出货的首选，但要买商业许可 |
| CherryECAT v3.0.0 | Apache-2.0，FoE/EoE 仅商业版 | 要 RTOS（C2000Ware 带 FreeRTOS）；PHY 表无 DP83822；默认读 DWT_CYCCNT；README 硬件门槛高于 CM（CoreMark/MHz > 5、cache > 16K） | 仅编译探针（commit `7cd8915413`，是否就是 v3.0.0 tag 没核对） | 可选的第二阶段 |
| IgH 1.6.14 | GPLv2（用户态库 LGPL） | Linux 内核模块，不能移植到 CM | 在 LubanCat 上构建并对模拟器跑通 | 只做 LubanCat 上的对照参考 |
| EtherCrab 0.7.1 | MIT/Apache-2.0 | no_std，但需要 async 执行器；要 Rust 工具链（不能用 TI 编译器），没有 F2838x HAL | 未做 | 参考 |
| KickCAT | CeCILL-C | 主站只支持 Linux/PikeOS/Windows | 未做 | 跳过 |
| acontis / KPA / Hilscher netX | 商业 | 列出的平台里没有 C2000 | 未评估 | 若架构可以换：主站放 Sitara（IBV/acontis）或 Linux SBC，28388 作从站 |

TI 官方态度：没有 F28388D 主站例程，推荐第三方，同时听说过客户改开源代码（E2E 1393914，已读全文；其他 E2E 内容只是搜索摘要）。另有一条 E2E（1451659）的搜索摘要说“TMS320F28388D cannot be used as an EtherCAT master, only a slave device”并建议用 Sitara（原帖被人机验证挡住，没读到全文，`research/03` §2.7）。[推断] 这应理解为“TI 不提供/不支持主站”，不是硬件做不到；hw/run1、hw/run3 的上板结果（CM 能当主站）与字面意思相反，但它不是 TI 支持的方案，出了问题也得不到 TI 支持。没有找到公开的 C2000 / TM4C / MSP432E4 上的 SOEM 或 EtherCAT 主站移植（弱证据）。

---

## 6b. 上游维护：移植层如何与 SOEM 上游分开

这是用户的明确要求。细节在 `cm/soem_port/UPSTREAM.md`，这里是摘要。

| 项 | 做法 |
|---|---|
| 钉住版本 | `v2.0.1` / `49fc34923b973c17700592319159af22157350c9`，写在 `config/upstream.pin`。每次构建 `gen_ec_options.py --pin` 检查 checkout 在该 commit 且 `git status` 为空，否则构建失败 |
| 上游目录 | `third_party/SOEM` 只读，**一个字节不改**，不往里放文件；**patch 数 = 0**（`patches/` 只有 README） |
| 用到的上游文件 | 原地编译 `src/ec_{base,coe,config,dc,eoe,foe,main,print,soe}.c`，与上游 `CMakeLists.txt:76` 的 `add_library(soem …)` 完全相同；头文件 `include/soem/*.h`、`osal/osal.h`、`ec_options.h.in`。链接时丢掉未引用函数（`ec_eoe`、`ec_foe` 代码为 0 字节进镜像） |
| 不用的上游文件 | `osal/{linux,win32,rtk}`、`oshw/{linux,win32,rtk}`、`contrib/`、`samples/`（只在主机测试中原样编译）、`cmake/`；include 路径里没有任何上游 port 目录 |
| 我们的移植层 | `cm/soem_port/osal/f2838x_cm/`（`osal_defs.h`、`osal.c`）、`oshw/f2838x_cm/`（`oshw.[ch]`、`nicdrv.[ch]`、`oshw_mac.h`、`oshw_mac_f2838x_emac.[ch]`）；目录结构与上游 `osal/<port>/`、`oshw/<port>/` 一致 |
| 与硬件的边界 | `nicdrv.c` 只通过 `oshw_mac.h` 的 4 个函数碰 MAC；只有 `oshw_mac_f2838x_emac.c` 知道 EMAC，下面是 `cm/nic/nic_cm.c` 和 C2000Ware。`nicdrv.[ch]`、`oshw.[ch]`、`oshw_mac.h` 不依赖 C2000Ware 头，这点在 LubanCat 上用 gcc 编译验证（T2–T4）。`osal.c` 例外：它 `#include "driverlib_cm.h"`（`osal.c:36`）读 IPC 计数器，主机测试 T1 用的是假头文件 `test/host/fake_driverlib/driverlib_cm.h` |
| 配置 | 只走 SOEM 自己的 CMake 缓存变量机制：`config/f2838x_cm_options.cmake`（`cmake -C` 可直接用）；`gen_ec_options.py` 从上游模板和默认值生成 `ec_options.h`，选项名拼错或模板有未知变量直接报错；输出与真 CMake 的 `configure_file` 逐字节相同（LubanCat 实测） |
| 第二阶段对移植层的改动（都是选项，默认值不改变已上板的行为） | `OSAL_F2838X_CM_LOCK_BASEPRI`（默认 0；0x20 时 SOEM 的 mutex 在线程态把 BASEPRI 提到 0x20，处理态不动，误用计数）；EMAC 胶水在该选项非 0 时屏蔽中断包住 `nic_send/recv/service`；`OSHW_F2838X_CM_RX_MATCH`（默认 1）；`cm_time.c` 的 `CM_TIME_IRQ_SAFE`（读 IPC 计数器时关中断，防 COUNTERL/COUNTERH 锁存错位）。选项仍只经生成的 `ec_options.h` 和 port 自己的头；**上游 SOEM 仍是 v2.0.1、`git status` 为空、patch 数 0**，构建检查 |
| 编译器适配 | 全靠编译选项：`--c11` relaxed、packed 结构尺寸/偏移静态断言、`check_packed_codegen.py` 检查 armcl 生成的访存；只对上游那一组压 #190/#515 两类已知 warning |
| 与上游 Linux `nicdrv.c` 的差异（升级时逐条核对） | 1 socket 换成 4 个 MAC 函数；2 去掉 `ppoll`，直接轮询；3 不支持冗余；4 只有回帧不短于请求帧才当应答（加固）；5 `oshw_mac_init` 接收线上字节序 MAC；6 回帧必须与同下标的请求匹配（第二阶段加固，选项 `OSHW_F2838X_CM_RX_MATCH`，`UPSTREAM.md` §4.4 第 6 条） |
| 升级步骤 | 看 `UPSTREAM.md` §10 的流程：先 fetch、对比 v2.0.1..新版本里 `oshw/*/nicdrv.c`、`osal/osal.h`、`ec_options.h.in`、`CMakeLists.txt` 等的差异 → 再 checkout 并更新 pin → 重新核对上面 6 条差异 → 重跑 `build.py --strict`、`check_packed_codegen.py`、`test_upstream_candidate.py` 和 LubanCat `run_host_tests.sh`（T0–T10 必须全部 PASS，T7 冻结用例建议 `STALL_REPEAT=20`）。（`UPSTREAM.md` §10 共 9 步：取新版本 → 看接口差异 → 切换并更新 pin → 重新生成选项并重编 → 检查二进制层面 → 检查 patch → 在 LubanCat 用新 tag 重跑主机测试并对比帧 → 上板重测 → 更新 `UPSTREAM.md` 的记录）。上板重测现在应按 `cm/README.md` §16.7 第 0 步（回归）再 §14.6 / §15.10 / §16.7 做；`UPSTREAM.md` 第 8 步原来写的 §11.6 是第一次上板的旧顺序，第 4 步的重编列表原来漏了 `ecat_cm_isr`、`ecat_cm_isr_dc`（它们才用到 port 的 BASEPRI 选项），这两处已在 `UPSTREAM.md` 里改正。LubanCat 上 `/root/ecat/soem` 也要切到同一 tag，否则逐帧对比没有意义。有价值的先例：v2.0.1 的 `a1e924d`（Refs CVE-2026-82947）改了各 port 的 `nicdrv.c`；分叉 nicdrv 的 port 要手工合并，我们的 nicdrv.c 已按它加了边界检查 |
| 备选的 nicdrv 方案 | 另一路 probe（`research/03_upstream_split_probe`）证明上游 `oshw/rtk/nicdrv.c` 加两个小 shim 头（`shim/kern/kern.h` 约 30 行、空的 `shim/drivers/ioctl.h`）可以**完全不改**直接编译（armcl 0 error / 5 warning 全在上游文件，tiarmclang 0 warning），那是方案 A；现用方案 B（自己的 nicdrv.c，改自 Linux 版）与上游的差异只能手工同步，上面 6 条差异就是维护成本 |
| 可上游化 | `upstream_candidates/cmake/` 里有可提交上游的 `f2838x_cm.cmake` 和工具链示例，`test_upstream_candidate.py` 用 `git archive` 副本 + 上游自己的 CMake、Ninja 和 armcl 成功构建过 `libsoem.a`（只有上游 4 条 warning）。提交上游需要签 CLA，由用户决定 |
| 如果必须改上游 | 优先级：编译选项 → 预定义宏 → forced-include 兼容头 → patch。patch 放 `patches/NNNN-*.patch`，只打在 `git archive` 的构建副本上。build.py 里“打 patch 的副本”目前**没实现**（因为一直是 0 个 patch） |

---

## 7. 文件索引

根目录 `E:\C2000\ecat_master\`。

**文档**

| 路径 | 内容 |
|---|---|
| `PLAN.zh-CN.md` | 本文 |
| `research/00_user_topology_update.md` | 当前接线（权威）和历史接线 |
| `research/01_cm_emac.md` | CM EMAC 驱动移植简报（陷阱、PHY、PTP、RAM），file:line 引用 |
| `research/01_cm_emac_sketch/` | 早期 NIC 草稿 `nic_cm_sketch.c` 与符号核对（只编译） |
| `research/02_soem.md` | SOEM v2.0.1 作主站的分析、footprint、编译器适配、线程方案 |
| `research/02_soem_probe/`、`research/soem_footprint/` | SOEM 编译/链接探针（含 rtk shim） |
| `research/03_alt_masters.md` | SOEM / CherryECAT / EtherCrab / IgH / KickCAT 等对比 |
| `research/03_upstream_split_probe/` | 上游 SOEM 完全不改的编译探针（armcl + tiarmclang） |
| `research/cherryecat_compile_probe/` | CherryECAT 编译探针 |
| `research/04_topology_and_slave.md`、`research/04_work/` | 交换机行为、拓扑、ESC 从站、SII、原理图网表 |
| `research/esc_datasheet/` | Beckhoff ESC 数据手册章节与提取文本 |
| `lubancat/README_soem_sim.md` | esc_sim + SOEM 测试，含 §11 交叉验证 |
| `lubancat/README_igh.md` | IgH 构建、安装、netns、cyclictest，含 §11 交叉验证 |
| `cm/README.md` | CM 构建系统、CPU1 伴随固件、探针、SOEM 移植与应用、上板顺序、评审修复记录（§12）、上板结果（§13）、应用功能 身份/回显/DC（§14）、CPU1↔CM 过程数据接口（§15）、定时器中断周期与示波器测试点（§16）、第二阶段评审修复（§17，含当前镜像哈希 §17.5）；§14.6、§15.10、§16.7 是上板测试计划 |
| `cm/soem_port/UPSTREAM.md` | 上游跟踪说明 |
| `cm/soem_port/patches/README.md` | patch 规则（目前无 patch） |
| `hw/run1/RESULTS.md` | 第 1 次上板结果（CM 探针 → 自家 ESC，直连） |
| `hw/run3/RESULTS.md` | 第 3 次上板结果（两从站链：探针、slaveinfo、OP + 1 kHz，两处上板修复） |

**LubanCat 侧**

| 路径 | 内容 |
|---|---|
| `lubancat/esc_sim/` | 软件 ESC 模拟器 `esc.c/.h`、`sii.c`、`main.c`、`Makefile`、SII dump |
| `lubancat/soem_test/sim_check.c`、`Makefile` | 基于 SOEM 的检查程序 |
| `lubancat/{netns_up,netns_down,sim_start,sim_stop,cap_run}.sh` | netns、模拟器、抓包脚本 |
| `lubancat/pcap/` | 黄金抓包：`soem_slaveinfo_map.pcap`、`soem_simple_ng.pcap`、`sim_check_x.pcap` |
| `lubancat/logs_soem_sim/` | 测试输出 |
| `lubancat/igh/`（`igh_*.sh`、`rootcg.sh`、`igh_app/`、`cyclictest/`、`logs/`） | IgH 加载脚本、应用、cyclictest 结果 |
| `lubancat/xval/`（`xval_*.sh`、`pcap_cmp.py`、`pcap_rtt.py`、`logs/`、`pcap/`） | 交叉验证脚本、日志、抓包 |
| 板上 `/root/ecat/`、`/opt/etherlab` | 工作目录、IgH 安装（ec_master + ec_generic 还加载着，绑在 veth ecmi0） |
| 板上 `/root/ecat/cmport_fix/` | 第一轮评审修复后主机测试 T0–T4 的源码副本、构建和结果；`bin/si_up_cm8` 是 cm8 选项的上游 slaveinfo（4.1 的逐帧参照）。第二阶段各 agent 的临时目录和 netns/veth 已删除，结果已拷回 PC 的 `cm/soem_port/test/host/results/`（`logs/summary_app_features.txt`、`summary_pd.txt`、`summary_isr.txt`，`logs_app_features/`、`logs_pd/`、`logs_isr/`、`logs_review2/`） |

**CM / CPU1 侧（`cm/`）**

| 路径 | 内容 |
|---|---|
| `build/build.py`、`build/targets.py` | Python 构建引擎和 target 定义（armcl / cl2000 直接调用） |
| `common/ecat_ipc.h` | CPU1/CM 共用的 MSGRAM 握手块和日志环（含 `ECAT_C1F_SCOPE_TO_CM` 等标志） |
| `common/ecat_pd_ipc.h` | 过程数据共享内存协议（`ecat_pd_c1` @ CM 0x20080400 / CPU1 0x039200，`ecat_pd_cm` @ CM 0x20082800 / CPU1 0x038400） |
| `cpu1/`（`cpu1_main.c`、`ecat_cpu1.[ch]`） | CPU1 伴随固件 |
| `cpu1/`（`ecat_pd_cpu1.[ch]`、`ecat_pd_demo.[ch]`） | CPU1 侧过程数据 API 和演示（target `ecat_cpu1_esc_pd`） |
| `cpu1_esc/`（`esc_cpu1.[ch]`） | 并行 agent 写的 CPU1 ESC 初始化 + 过程数据回显（上板用，我没审查） |
| `cm_common/`（`cm_log.[ch]`、`cm_time.[ch]`） | CM 日志环和时基 |
| `nic/nic_cm.[ch]` | CM EMAC + DP83822 轮询 NIC 层 |
| `cm_probe/`（`probe_main.c`、`probe.h`） | 原始 EtherCAT 探针 |
| `cm_slaveinfo/`（`ecat_app.[ch]`、`main_cm.c`） | SOEM 应用（slaveinfo / OP 周期；身份检查、回显检查、DC、中断周期的 `APP_*` 选项） |
| `cm_slaveinfo/`（`ecat_pd_cm.[ch]`、`ecat_isr_cm.[ch]`） | CM 侧过程数据接口（`APP_PD`）、CPU timer 0 中断与测试点（`APP_ISR`） |
| `soem_port/osal/f2838x_cm/`、`soem_port/oshw/f2838x_cm/` | SOEM 移植层 |
| `soem_port/config/`（`f2838x_cm_options.cmake`、`upstream.pin`） | 选项和钉住版本 |
| `soem_port/tools/`（`gen_ec_options.py`、`check_packed_codegen.py`、`map_budget.py`、`test_upstream_candidate.py`） | 生成与检查工具 |
| `soem_port/upstream_candidates/cmake/` | 可提交上游的 CMake 文件 |
| `soem_port/test/host/`（`run_host_tests.sh` T0–T10 + T1b、`test_pd.c`、`test_osal.c`、`main_host.c`、`pcap_dgrams.py`、`results/`） | LubanCat 主机测试及结果 |
| `link/`（`cm_ecat_sections.cmd`、`cpu1_ecat_sections.cmd`、`cm_soem_flash.cmd`、`cm_probe_flash.cmd`、`cm_pd_sections.cmd`、`cpu1_pd_sections.cmd`） | 附加链接文件 |
| `out/<target>/<config>/` | 构建产物（`.out`、`.map`、`build_manifest.json`、`budget.txt`）。target：`ecat_cpu1`、`ecat_cpu1_esc`、`ecat_cpu1_esc_pd`（仅 CPU1_FLASH）、`ecat_cpu1_esc_scope`、`ecat_cm_probe`、`ecat_cm_slaveinfo`、`ecat_cm_slaveinfo_only`、`ecat_cm_master`、`ecat_cm_pd`、`ecat_cm_isr`、`ecat_cm_isr_dc`、`soem_layout_check` |

**硬件运行（`hw/`）**

| 路径 | 内容 |
|---|---|
| `hw/run1/` | 第 1 次上板所烧写镜像快照 + `RESULTS.md`（评审修复前版本） |
| `hw/run3/` | 第 3 次上板所烧写镜像快照（`ecat_cpu1_esc`、`ecat_cm_probe`、`ecat_cm_slaveinfo_only`、`ecat_cm_slaveinfo`；评审修复后、含两处上板修复、第二阶段之前）+ `RESULTS.md`。**这是上板验证过的二进制，保留作回归退路** |
| `hw/run2_STALE_prefix_do_not_flash/` | 原 `hw/run2/`：第 2 次计划使用的修复前镜像快照（`EC_MAXIOSEGMENTS 4`，没有 `rx_promisc`、心跳检查），没有结果文件。**已过时，不要烧** |
| `hw/sii/`（`make_sii.py`、`f2838x_esc_test.bin`、`backup_28388_before.bin`） | 为 28388 ESC 生成的 SII EEPROM 镜像（2048 B，**已写入**，run3），以及写之前的备份（全 0xFF） |
| `hw/specs/f2838x_cpu1_pdi_hal_test_app.projectspec` | PDI HAL test 工程描述 |

**第三方**：`third_party/SOEM`（v2.0.1，只读，git 状态干净）。
