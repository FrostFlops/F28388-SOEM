# 上板第 4 次：第二阶段功能（身份/回显/DC、PD 接口、定时器中断周期）和 CPU1 中断驱动回显（2026-12-09）

> **注（run5 之后）**：run4 之后对中断驱动回显做了代码评审并修改了回显代码（五处修复，见 `hw/run5/RESULTS.md`）。本文里的回显镜像（`ecat_cpu1_esc_irq`、`_pd`、`_scope`）是评审之前的版本；修复后的版本和板上复测在 `hw/run5/`。

本文只写日志里能看到的数字，日志在 `hw/run4/logs/`（文件名 `sN_*`）。**推断**都标了“（推断）”。没有用示波器。

## 拓扑（串链，链头线在 28388 J4）
```
28388 J4（CM EMAC + DP83822，SOEM 主站）→ F28P65 ESC P0(IN) → F28P65 P1(OUT) → 28388 J5（片上 ESC 端口 0），J6 空着
```
- 站 1：F28P65，TI SII，没有过程数据；由另一个会话的 PDI 仿真固件运行。
- 站 2：28388 片上 ESC，名字 `C2K_ESC_TEST`，SII = `hw/sii/f2838x_esc_test.bin`（SM0 控制字节 0x24，含“中断进 AL Event Request”位；SYNC 脉宽 0）。CPU1 做 PDI 仿真和过程数据回显。
- J4 没有接局域网。

## 镜像
完整 sha256 和装载段摘要（`load=`，`hw/tools/elfload.py` 对 ELF 装载段算的摘要；CM 的 .out 不是逐字节可重现的，比较时用 `load=`）在 `SHA256SUMS.txt`。下表 sha256 只列前 12 位。

| 目录（`hw/run4/…/<配置>/`） | sha256 | load |
|---|---|---|
| ecat_cpu1_esc/CPU1_FLASH（轮询回显） | bbb929ae6750… | 4d72b096b02b0e3f |
| ecat_cpu1_esc_irq/CPU1_FLASH（新：中断回显，默认 SYNC0 模式；最终构建，s2 用的是更早的 a7efbb62…，见下） | 9d40c4c14620… | 4f3524518936021c |
| ecat_cpu1_esc_pd/CPU1_FLASH | 352de77dc432… | ccd37d47dc1e00bd |
| ecat_cpu1_esc_pd_trig_pause/CPU1_FLASH（`-D ECAT_PD_DEMO_TRIGGER=1 -D ECAT_PD_DEMO_PAUSE_AT=25000`） | 8af76b0a6f27… | 264c5827639c6fff |
| ecat_cpu1_esc_scope/CPU1_FLASH（最终构建的新回显 + 示波器测试点，`ECAT_CPU1_SCOPE_PINS=1`） | d457c760df9e… | 0147e15f7e0313e2 |
| ecat_cm_slaveinfo/CM_FLASH | 25458743ec49… | d9eb05df22cf88c5 |
| ecat_cm_slaveinfo_only/CM_FLASH | 1cd8891508f6… | 0218f63dedb63c0d |
| ecat_cm_master/CM_FLASH | d53c9c8b8db8… | f3df489a2fd68a7b |
| ecat_cm_pd/CM_FLASH | 86ecc91b14b2… | ad59dd56e90e4363 |
| ecat_cm_isr/CM_FLASH | 817c754bb26c… | a8374f7ec3f8b681 |
| ecat_cm_isr_dc/CM_FLASH | 754ffe864ed5… | 77607e880eb3efa4 |

`SHA256SUMS.txt` 里还有 `ecat_cm_probe`（CM_FLASH/CM_RAM）和 `ecat_cpu1_esc`、`ecat_cpu1_esc_irq`、`ecat_cpu1_esc_scope` 的 CPU1_RAM 配置：这一轮日志里没有用到它们。

`ecat_cpu1_esc` 的装载段和 hw/run3 的 CPU1 镜像相同（elfload.py）。

**s2 的 CPU1 镜像和上表不是同一个文件。** `logs/s2_run.json` 记录 s2 烧的是 `ecat_cpu1_esc_irq/CPU1_FLASH/ecat_cpu1_esc.out`，sha256 `a7efbb629fb7…`，而 `SHA256SUMS.txt` 里（以及 s8 用的）同名文件是 `9d40c4c14620…`。也就是 s2 之后这个文件被重新构建过；`a7efbb62…` 的文件没有留在目录里，也不在 SHA256SUMS 里。两个构建的差别只有 `esc_cpu1.c` 里 `s_sync0_idle_ms` 的初值（最终构建是 `= 0xFFFF`，开机时 SYNC0 算“不活动”）：早期构建开机时多切了两次 AL 事件掩码（s2 开机那条 CPU1 统计行就是 `mchg 2`，此时还没有 SYNC0），只是计数上的外观问题。最终构建在 s4（`ecat_cpu1_esc_scope`，SM 事件模式）、s5（`ecat_cpu1_esc_scope`，SYNC0 模式）和 s8（`ecat_cpu1_esc_irq` `9d40c4c1…`，SM 事件模式）里跑过；它在 s5 是 `mchg 1`，在 s4/s8 是 `mchg 0`。

**每个测试同时跑的 CPU1 + CM 镜像**

| 测试 | CPU1 | CM |
|---|---|---|
| s0 | ecat_cpu1_esc | ecat_cm_slaveinfo；ecat_cm_slaveinfo_only |
| s1 | ecat_cpu1_esc | ecat_cm_master |
| s2 | ecat_cpu1_esc_irq（早期构建 a7efbb62…，见上） | ecat_cm_master |
| s3 | ecat_cpu1_esc_pd | ecat_cm_pd |
| s4 | ecat_cpu1_esc_scope（最终构建） | ecat_cm_isr |
| s5 | ecat_cpu1_esc_scope（最终构建） | ecat_cm_isr_dc |
| s6 | ecat_cpu1_esc_pd | ecat_cm_isr |
| s7 | ecat_cpu1_esc_pd_trig_pause | ecat_cm_isr |
| s8 | ecat_cpu1_esc_irq（最终构建 9d40c4c1…） | ecat_cm_slaveinfo |

## 记录方式
c2k 只保留最后 1500 个串口字符，所以完整日志用 `hw/tools/uartlog.py` 采集，同时 c2k 带 `--no-uart` 运行。日志里 CPU1 的 `WARNING: CM already out of reset` 是 c2k 加载流程的正常现象。`s4/s5/s6/s7/s8` 的 `*.uartlog.txt` 是采集脚本的输出（s5 那个是端口被占用的报错，所以 s5 只有稳态那一段）。仓库里只提交 `logs/*.log`；`*.txt` 和 `*.json`（c2k 的运行记录，里面有本机路径）和镜像目录只留在本地，本文用到的它们的数字都照抄在这里。好几个 `*.log` 开头是上一次运行的尾巴（在 `C1: ecat_cpu1 companion` 那行之前）。

## s0：回归 hw/run3 已验证的镜像（`s0_slaveinfo*.txt`、`s0_only.txt`）
- 身份检查：`identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok`。
- `ecat_cm_slaveinfo`：进 OP 后 33 000 个周期（`s0_slaveinfo_listen.txt`）：WKC 3/3，`err 0 noframe 0 overrun 0`，`lat 0..1945 ns`，`exec 38.6..42.3 µs`，`per −1.80..+1.78 µs`。进 OP 开始时 err 是 0；hw/run3 是 75。这证实 run3 的那些错误来自旧的 2 Hz 回显（回显第一次写 SM1 之前读输入不计 WKC）。
- 站 2 传播延时 640 ns（run3 也是 640 ns）。
- `ecat_cm_slaveinfo_only`：结束时两行 `summary:` 全为 0（recoveries 0、deferred 0、“replies not matching their request 0”）。

## s1：`ecat_cm_master`（身份策略 2、回显检查、DC）+ 轮询 CPU1 回显（`s1_master.txt`、`s1_master_full.log`、`s1_master_listen.txt`、`s1_master_run2.json`）
s1 用同样两个镜像跑了两次：第一次是 `s1_master.txt` → `s1_master_listen.txt` → `s1_master_full.log`（最后 4 个窗口之后就是第二次的开机），第二次是 `s1_master_run2.json`，它的尾巴在 s2 日志开头。
- s1 的采集里 DC 启动段被截掉了（c2k 只留最后 1500 字符，只剩站 2 SYNC0 那一行的结尾 `cycle 1000000 ns shift 0 ns`）；下面三项取自 s2 日志里同一个 CM 镜像 `ecat_cm_master` 的启动段：参考时钟 0x01cc，64 位 DC；静态漂移补偿 15 000 个 FRMW 0x0910，615 ms，0 个没有应答；两个从站的 0x0981 都读回 0x03（SYNC0 周期 1 000 000 ns，shift 0）。
- 站 2 的传播延时在 s1 第一次运行读到 620 ns（s0、s2 是 640 ns）。
- 主站 PI 约 3 s 后锁定（这是 `s2` 日志里看到的：`lock 1` 首次出现在进 OP 后 3 s；s1 的采集里这一段没有）；iterm 7 ns/周期（s1 采集到的锁定窗口里有一个是 8），也就是两块晶振差约 7 ppm（推断：iterm 是每周期补偿的 ns 数）。
- DC 误差（s1 第一次运行采集到的 8 个锁定窗口）：每秒窗口的 min/max 约 −4.6..+1.6 µs；0x092C 站 2 相对参考时钟的差 −2..+2 ns。第一个窗口里 DC 粗调还在进行：该窗口 dc err 极值 −347 µs，同一窗口 `per` 的最大值 329 µs，是启动瞬态（推断：DC 粗调的一步）。
- 第一次运行 61 000 个周期（`s1_master_full.log` 最后一个 `cyc` 行 61 001）：WKC 3/3，`err 0`，回显检查 `mism 0 stale 0 stall 0`。
- 轮询回显的步进：计数器 +1 的有 60 260 次（约 98.8 %），+0 的 740 次（约 1.2 %）；回显滞后 1 个周期的 59 935 次（约 98.3 %），2 个周期的 1 065 次（约 1.7 %）。和 run3 Zynq 主站复测的现象一致（CPU1 的 ~1 ms 主循环和主站周期不同步）。第二次运行到 157 000 周期（s2 日志开头）比例相同：+1 155 095 / 156 999（约 98.8 %），滞后 1 154 309（约 98.3 %），`err 0`、`mism 0`。

## s2：同一 CM + 新的中断驱动 CPU1 回显，早期构建 `a7efbb62…`（SYNC0 模式）（`s2_master_irqecho.log`、`s2_run.json`）
CPU1 烧的是早期构建 `a7efbb62…`（见“镜像”一节），不是 SHA256SUMS 里的最终构建 `9d40c4c1…`。日志开头 16 行（第 17 行是空行）是 s1 第二次运行（`s1_master_run2.json`）的尾巴（157 000 周期处），之后才是 s2 本身。
- 66 000 个周期（日志最后一行 `cyc 66000`；前 36 000 周期时性质已经相同）：WKC 3/3，`err 0`，回显检查 `mism 0`（s2 自己的 66 行 `echo s2` 统计都是 0）。
- 计数器每个周期 +1，`=0`（+0）一次都没有；回显滞后恒为 1：`lag 1:65999`（66 000 周期里 65 999 个检查点）。
- CPU1 最后一条统计行（在 `cyc 58000` 之后）：
  `C1: echo w 58821 irq 58111 resc 0 free 710 | pdi 2/0 s0 58112 live 1 mchg 3 | max 1315 t`
  - `irq 58111` 次回显在中断里做；`s0 58112` 次 SYNC0 中断；`pdi 2/0`：INT_ECAT 只进了 2 次，`/0` 是其中 ESCSS INTR_MIS 里没有 IRQ 位的次数（`irq_pdi_noirq`，为 0）。
  - 710 次 free-run 回显发生在启动阶段，SYNC0 开始之前（开机那条统计行是 0，从下一条起一直是 710）；`resc 0`。
  - `mchg 3` = 开机时 2 次（开机那条统计行已是 `mchg 2`，这就是早期构建的外观问题，见“镜像”一节）+ SYNC0 开始时 1 次。
  - 回显中断最长 1315 个 IPC 计数 = 6.6 µs（IPC 计数器 = SYSCLK 200 MHz）。
- DC：进 OP 后约 3 s 锁定，之后一直 `lock 1`（64 个窗口，cyc 3000..66 000），iterm 7；锁定后每秒窗口 dc err −4.7..+1.6 µs，0x092C 差在 −4..+5 ns 范围。

## s3：`ecat_cm_pd` + `ecat_cpu1_esc_pd`（CPU1 定时器触发，轮询周期）（`s3_pd_steady.log`、`s3_pd.c2k.json`）
只有稳态一段，启动阶段的采集丢失了。
- CM 侧：owner cpu1，`out new 1000`/s、`reuse 0 skip 0 torn 0`；`age 751..753 µs`（CPU1 写完到发送）；`cost 7970/4870 ns`（输出/输入处理）；`exec 48.7..53.0 µs`；WKC 3/3、err 0。
- CPU1 侧：`in new 1000 miss 0 busy 0`；`pub->read 191..197 µs`，`send->read 239..241 µs`；frame lag 恒为 1，echo lag 恒为 2。
- 这些延时是 CPU1 定时器相对 CM 周期的相位决定的（README §15.7），每次启动随机。

## s4：`ecat_cm_isr`（周期在 CPU timer 中断里）+ `ecat_cpu1_esc_scope`（最终构建的新回显，无 DC，所以是 SM 事件模式）（`s4_isr.log`）
日志开头 20 行（第 21 行是空行）是 s3 的尾巴（cyc 42 000..45 000；除了输入处理 `cost` 是 4905 ns，其余数字和 s3 相同）。
- CPU timer 0 实测 125 006 623 Hz（日志里的 measured 值），NVIC 优先级 1，BASEPRI 0x20。
- 周期误差 `per` −0.425..+0.430 µs（轮询周期是约 ±1.8 µs）。
- `start`/`lat` 2.2..2.65 µs、`entry` 2.2..2.75 µs（50 个窗口里有一个 `entry` 最大 5.7 µs）：几乎是常数偏移。推断：主要是等待结束之后做 64 位 `now_ns()` 换算用掉的约 2 µs；没有用示波器核对。
- 中断总时长 `isr` 多数窗口 76..81.4 µs（含提前 20 µs 进中断后的等待；`entry` 5.7 µs 的那个窗口最小 73.6 µs），`exec` 40.7..44.9 µs，CPU 负载 8.0..8.1 %；`late 0 early 0`；WKC 3/3、err 0。
- CM 回显滞后恒为 1（`lag 1:50000`，计数器 +1 每周期）。
- CPU1 回显：`echo w 49169 irq 49057 resc 0 free 112 | pdi 49060/0 s0 0 live 0 mchg 0 | max 1307 t`。free-run 112 次（开机那条统计行是 0，从下一条起不再增长）；`mchg 0`。回显中断最长 1307 计数 = 6.5 µs。

## s5：`ecat_cm_isr_dc` + `ecat_cpu1_esc_scope`（最终构建，SYNC0 模式），稳态（`s5_isr_dc_steady.log`）
日志只有稳态（运行约 198..242 s，共 45 个一秒窗口）；启动阶段没有采集。`s6_pd_isr.log` 开头还有 s5 的 4 个窗口（255..258 s，到 cyc 245 000），结果和下面一样（`per` 在 −0.28..+0.415 µs 之内）。
- 229 000 个周期：WKC 3/3，`err 0`，`overrun 0`；回显滞后 1 的有 229 000 个，计数器每周期 +1（SYNC0 模式）。
- DC：`lock 1`，iterm 6..7；dc err 每秒窗口 min −4.2..−3.4 µs、max +0.6..+1.4 µs；0x092C 差 −3..+2 ns。
- 中断周期误差 `per`（每个一秒窗口）：各窗口的最小值在 −0.22..−0.96 µs 之间，最大值在 +0.24..+1.02 µs 之间。45 个窗口里 43 个在 −0.435..+0.44 µs 之内，1 个是 −0.515..+0.54 µs（215 s），1 个是 −0.96..+1.02 µs（236 s）；最后一个窗口 −0.23..+0.24 µs。
- `isr` 时长 40 个窗口在 81.5..88.9 µs，另外 5 个窗口最大到 94.1 µs（这 5 个窗口最小 77.9..78.6 µs）；负载 8.7 %；`late 0 early 0`。
- 累计的 `cyc` 行里 `per` 的最小值是 −376 µs，来自采集窗口之前（本日志没有覆盖，原因没有查）；窗口内没有再出现。
- CPU1：`echo w 221574 irq 220889 resc 0 free 685 | pdi 0/0 s0 220892 live 1 mchg 1 | max 1315 t`（`mchg 1`：只在 SYNC0 开始时切了一次掩码；回显中断最长 1315 计数 = 6.6 µs）。

## s6：`ecat_cm_isr` + `ecat_cpu1_esc_pd`（CPU1 定时器触发）（`s6_pd_isr.log`）
日志开头 24 行（第 25 行是空行）是 s5 的尾巴（见 s5）。
- owner cpu1，`torn 0`，`age 967 µs` 恒定（第一个窗口最大 973 µs）；CPU1 侧 `pub->read 975..980 µs`、`send->read 1025..1026 µs`；frame lag 恒为 2，echo lag 恒为 3。
- 这是 CPU1 定时器相位刚好落在 CM 周期附近的情况；README §15.7 解释了定时器模式下它每次启动随机，所以这个数字是这一次的，不是常数。
- 周期本身（34 000 周期）：WKC 3/3、err 0，`per` −0.435..+0.425 µs，`isr` 多数窗口 75..80.3 µs（一个窗口最小 73.4 µs），负载 7.9..8.0 %。

## s7：`ecat_cm_isr` + `ecat_cpu1_esc_pd_trig_pause`（同步触发，第 25 000 个 tick 起暂停 CPU1 控制环 300 个 tick）（`s7_pd_trig_pause.log`）
日志开头 29 行是 s6 的尾巴；s7 自己的尾巴（cyc 48 000..51 000）在 `s8_handback.log` 开头。
- 稳态：frame lag 恒为 1；`pub->read 4..5 µs`、`send->read 50..55 µs`（启动第一秒是 4..36 / 50..85 µs）；echo lag 2。
- 暂停时：CM 在 10 ms 超时之后把输出拿了回来（`lost 1`，age 最大 10 938 µs）；CM 自己的回显检查恢复，`ok 289 mism 0 warm 2`；CPU1 看到 `foreign 1`；CPU1 之后重新拥有输出：`owner cpu1 (chg 3 lost 1)`，`torn 0`。之后 age 回到 937..942 µs（暂停之前是 937..943 µs），frame lag 仍为 1。

## s8：留在板子上的状态：`ecat_cpu1_esc_irq`（最终构建 `9d40c4c1…`）+ `ecat_cm_slaveinfo`（`s8_handback.log`）
日志开头 27 行（第 28 行是空行）是 s7 的尾巴。
- SM 事件模式（没有 DC）：18 090 次中断回显（统计行 `echo w 18157 irq 18090 resc 0 free 67 | pdi 18093/0 s0 0 live 0 mchg 0 | max 1279 t`），rescue 0，掩码切换 0，最长 1279 计数 = 6.4 µs。
- `cyc 19000 wkc 3/3 err 0`，`lat 0..1945 ns`，`per −1.76..+1.70 µs`（轮询周期）。
- CM flash 里现在是 `ecat_cm_slaveinfo`：上电自动先听 10 s，然后进 OP 跑 1 kHz。J4 永远不要接局域网。

## 对比
**周期：轮询 vs 定时器中断**

| | 轮询（s0，33 000 周期） | 中断（s4，无 DC，50 000 周期） | 中断 + DC（s5，稳态窗口） |
|---|---|---|---|
| 周期误差 per | −1.80..+1.78 µs | −0.425..+0.430 µs | 45 个窗口里 43 个在 −0.435..+0.44 µs 内；1 个 −0.515..+0.54 µs；1 个 −0.96..+1.02 µs |
| 发送起点相对截止时间 | lat 0..1.95 µs | 2.2..2.65 µs（常数偏移，见 s4） | 多数窗口 2.1..2.59 µs（一个窗口最小 1.81 µs，一个最大 3.28 µs） |
| 发送 + 接收 exec | 38.6..42.3 µs | 40.7..44.9 µs | 多数窗口 40.3..44.7 µs（11 个窗口最大到 45.6 或 50.9 µs） |
| 中断总时长 / 负载 | — | 多数窗口 76..81.4 µs（一个窗口最小 73.6 µs）/ 8.0..8.1 % | 40 个窗口 81.5..88.9 µs（5 个窗口到 94.1 µs）/ 8.7 % |

**回显：轮询 vs 中断**

| | 轮询（s1，61 000 周期） | SYNC0 中断（s2 早期构建 a7efbb62…，66 000 周期；s5 最终构建，229 000 周期） | SM 事件中断（最终构建：s4，50 000 周期；s8） |
|---|---|---|---|
| 计数器 +1 的周期 | 约 98.8 %（+0 约 1.2 %） | 100 %（s2、s5） | 100 %（s4） |
| 回显滞后 1 个周期 | 约 98.3 %（滞后 2：约 1.7 %） | 100 %（s2、s5） | 100 %（s4） |
| 回显中断最长 | — | 6.6 µs（s2、s5 都是 1315 计数） | 6.5 µs（s4）、6.4 µs（s8） |

## 没测的
- J2 测试点上的示波器测量（cm/README.md §16.4）：周期起点、中断时长都只有应用自己的统计。
- `APP_ISR_SPIN_US=0` 的对比。
- SDO/CoE：两个从站都没有邮箱（`mailbox proto 0x00`）。
- 新回显和 Zynq 主站的复测：等链头线接回 Zynq PS 口。
- s3 的启动阶段（采集丢失）和 s5 的启动阶段（没有采集）。
- s2 的组合（`ecat_cm_master` + 中断回显）没有用最终构建重跑。`SHA256SUMS.txt` 里的 `ecat_cpu1_esc_irq` 文件 `9d40c4c1…` 只在 s8 上运行过（SM 事件模式）；最终构建的 SYNC0 模式是在 s5 用 `ecat_cpu1_esc_scope`（CM 为 `ecat_cm_isr_dc`）跑的。

## 待办
1. 用示波器核对 s4/s5 里恒定约 2.2 µs 的 `lat` 偏移是不是 `now_ns()` 的 64 位换算（推断），以及 `per` 的 ±0.4 µs 是不是线上实际的抖动。
2. 新的中断回显用 Zynq 主站复测，然后和 hw/run3 补充一节里的数字（计数器 +1 约 98.8 % 等）对比。
3. （可选）用最终构建（`SHA256SUMS.txt` 里的 `9d40c4c1…`）和 `ecat_cm_master` 把 s2 的组合重跑一次；最终构建的 SYNC0 模式已经在 s5 跑过。
