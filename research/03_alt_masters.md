# 03 — 可在 F28388D CM 上运行的 EtherCAT 主站（MainDevice）协议栈调研与推荐

日期：2026-12-09。本文是第三版：
- 第一版在 PC 蓝屏时中断；第二版（04:01 写完）是蓝屏后的重做，重跑了 `soem_footprint/`、`cherryecat_compile_probe/` 两个编译探针。
- 本版（04:0x–04:2x）逐条核对了第二版的说法，改正了几处错误（第 12 节列出），补上了用户追加的要求：**SOEM 移植到 CM 时，移植层要和上游原版代码分开，方便以后从上游更新**。为此新做了一个编译探针 `research/03_upstream_split_probe/`（第 5.3 节和第 6 节）。

目标平台：TMDSCNCD28388D 的 CM 核（Cortex-M4，125 MHz，裸机；C2000Ware 的 CM 工程用 `-mv7M4 -me --float_support=none` 编译），工具链为 TI armcl 20.2.7.LTS 或 tiarmclang 5.1.1.LTS。

证据标记：
- **[实测]**：本次在本机或 LubanCat 上实际运行并看到的结果，附命令或文件。所有实测都只是编译，没有碰任何板子或探针，LubanCat 上只做了只读的 `git describe`。
- **[源码]**：直接读本地源码得到的事实，附 file:line。
- **[网页]**：本次用 WebFetch、GitHub API（curl/gh）或内置浏览器查到的事实，附 URL（第 11 节）。
- **[摘要]**：只来自搜索引擎的摘要，没有读到原文。
- **[推断]**：我的推理，没有经过验证。

关于 E2E：本版用内置浏览器读到了帖子 1393914 的全文。打开第二个帖子（1451659）时，e2e.ti.com 返回 HTTP 403 和"按住以确认您是人类"的人机验证页。规则不允许代过验证，所以其余 E2E 帖子仍然只有搜索摘要。acontis.com 在第二版时返回 429，本版可以访问（`acontis.com/de/os.html`）。

---

## 0. 结论速览

1. **F28388D 能做 EtherCAT 主站，但只能通过 CM 的普通以太网 EMAC，而且 TI 不提供也不支持。**
   - 片上 ESC（P0/P1）是从站控制器，不能发起帧。
   - TI 在 E2E 1393914 的答复 [网页，全文]："We do not have any examples or guides for developing EtherCAT master software"。答复建议找 Acontis 这样的第三方，并提到听说有客户这样做，或者改开源代码跑在 F28388D 上。
   - ETG FAQ（落款 2008-12-18）说主站不需要特殊硬件，任何以太网 MAC 都可以 [网页，`research/04_work/etg_faq.txt:161`]。
   - 技术上可行，但只能自己移植。
2. **学习/bring-up 首选 SOEM v2.0.1，裸机跑在 CM 上。**
   - LubanCat 上的 `/root/ecat/soem` 也是 `v2.0.1` [实测]，可以逐帧对照。
   - 移植面很小。
   - 缩减配置（8 从站）下 `ecx_contextt` 是 31,464 B，能放进 CM 约 94 KB 的 RAM；默认配置是 191,768 B，放不下 [实测]。
3. **移植层可以和上游完全分开（用户要求），本版已用编译探针证明** [实测，第 5.3 节]：
   - 上游 `src/*.c`、`include/`、`osal/osal.h`，连同 `oshw/rtk/{nicdrv.c,nicdrv.h,oshw.h}`，都可以**一个字不改**地用 armcl 和 tiarmclang 编译。
   - 我们只需另外提供以下几样，放在上游目录之外：一个由上游模板生成的 `ec_options.h`；一个约 30 行的 `kern/kern.h` shim；`osal_defs.h`；两个 glue 文件（约 90 行）。
   - 合并之后剩下的未定义符号只有 `cm_nic_init/send/recv`（NIC 驱动）、`cm_port_time_us`（时间基准）和 C 运行库。
   - 好处：以后升级 SOEM 时，连 `nicdrv.c` 的安全修复也能直接拿到。v2.0.0→v2.0.1 就修了 `oshw/rtk/nicdrv.c` 里的 CVE-2026-82947（commit `a1e924d`）[源码]。
4. **次选 CherryECAT v3.0.0（Apache-2.0）。** 它本来就为 MCU+RTOS 设计，API 接近 IgH，tiarmclang 编译 0 warning [实测]。代价有三条：
   - 必须跑 RTOS。C2000Ware 26.02 自带 FreeRTOS V11.3.0 的 CM4 port。
   - CM 达不到它 README 写的硬件门槛。
   - 开源版里 `ec_foe.c` 和 `ec_eoe.c` 是 0 字节文件 [源码]。
5. **其他开源栈**：
   - **EtherCrab 0.7.1**（Rust，MIT/Apache-2.0，`no_std`，需要 async executor）只建议放在 LubanCat 上做第三个参照。
   - **IgH 1.6.14** 是 Linux 内核模块，不可移植。
   - **KickCAT** 的主站不支持 MCU。
6. **商业栈**（acontis EC-Master、KPA、IBV icECAT、CODESYS）**都没有列出 C2000/F2838x** [网页]。
   - acontis 的 OS 页列出了多款 Cortex-M MCU（STM32F769/H743/H747、i.MX RT1064、XMC4800），也支持 "CMSIS (Keil) 5.x" 和 TI-RTOS [网页]。所以 CM 上的商业方案只能找厂商定制移植。
   - IBV icECAT 在 TI 商店标为 royalty-free，但只支持 Sitara/Jacinto 的 R5F/A53，页面写明 TI 不对它提供直接设计支持 [网页]。
7. **产品层面**：
   - 主站必须放在 F28388D 上：选 SOEM + rt-labs 商业许可（代码与学习路线一致），或者 acontis/KPA 定制移植。
   - 可以改架构：按 TI 的路线，主站放 Sitara（或 Linux SBC），F28388D 只做从站。这样更稳妥。
   - 另一种选择是用 Hilscher netX 一类带主站固件的通信协处理器（部分核实，第 2.6 节）。

---

## 1. 前提：F28388D 上"主站"能做在哪里

| 事实 | 证据 |
|---|---|
| ESC（P0/P1）是 EtherCAT **从站**控制器，帧在 ESC 硬件中 on-the-fly 处理并转发，不能作为主站发起帧。 | ESC 数据手册 sec1（`research/esc_datasheet/sec1.txt`）；TI E2E 多帖说 F28388D 只有从站控制器 [摘要] |
| 主站只能走 CM 的以太网外设（EMAC + 外部 PHY）。 | [推断]，与 ETG FAQ"任何以太网 MAC 都可以"一致 [网页] |
| CM EMAC 的寄存器布局属于 Synopsys DesignWare Ethernet QoS 一类：`MAC_CONFIGURATION` 0x0，`MAC_VERSION` 0x110（字段 `SNPSVER`），`DMA_MODE` 0x1000。 | [源码] `C:\ti\C2000Ware_26_02_00_00\driverlib\f2838x\driverlib_cm\inc\hw_emac.h:51,77,243,684` |
| 与 STM32H7 ETH、RK3588 stmmac 同一 IP 家族，因此 CherryECAT 的 `netdev_stm32h7.c` 和 Linux stmmac 可以作为参考。 | [推断] 未逐寄存器核对 |
| CM EMAC 有 IEEE 1588 时间戳（`Ethernet_setConfigTimestampPTP`）。 | [源码] `driverlib_cm/ethernet.h:2199,2340,2410` |
| CM RAM 情况：C1 8 KB、C0 8 KB、S0–S3 共 64 KB（S0 前 2 KB 是 `BOOT_RSVD`）、E0 16 KB，合计 96 KB，可用约 94 KB。combined 链接脚本把 S0–S3 合并成 `SxRAM`（0x20000808 起，0xF7F8 = 63,480 B）。Flash 512 KB。 | [源码] `device_support/f2838x/common/cmd/2838x_FLASH_lnk_cm.cmd:4-28`；`2838x_FLASH_combined_sxram_lnk_cm.cmd:30-31` |
| 默认 CM 链接脚本把 `.bss`/`.data` 都放在 **S3RAM（只有 16 KB）**，`.stack` 放在 C1RAM。31 KB 的 SOEM 上下文要用 combined 脚本，或者自己写链接脚本。 | [源码] `2838x_FLASH_lnk_cm.cmd:51-56`；`2838x_FLASH_combined_sxram_lnk_cm.cmd:54-59` |
| EMAC DMA 能访问哪些 RAM：TI 的 `ethernet_ex1` 把收发缓冲作为普通全局数组（`pData`、`Ethernet_rxBuffer`），没有用任何 section pragma，所以缓冲会落在 `.bss`，也就是 S3RAM 或 SxRAM。由此推断 **S RAM 可以被 DMA 访问**；C0/C1/E0 能否访问未核实，需要查 TRM。 | [源码] `driverlib/f2838x/examples/cm/ethernet/ethernet_ex1_basic_tx_rx_loopback.c:84,88`；[推断] |
| driverlib 默认 TX/RX 描述符各 16 个（每通道 8 个）；发包用 `Ethernet_sendPacket`；MDIO 分频用 `Ethernet_configureMDIO`。clock audit 指出默认 MDC 约 31 MHz，必须显式设置分频。 | [源码] `driverlib_cm/ethernet.h:462-466,2033,3103`；`E:\C2000\docs\clock_audit_f2838x_c2000ware_26.02.json` |
| controlCARD 的 PHY 是 DP83822（`DP83822IRHBR`），普通以太网口和 EtherCAT 口都用它。 | [文档] `scratchpad/txt/spruil8.txt:217`；原理图文本 `scratchpad/txt/sch002.txt:1406,1534`（分别在 J5、J6 附近） |
| **接口编号**：SPRUIL8B Table 2 写的是 J4 = USB micro-AB，**J5 = Ethernet RJ45**，J6 = EtherCAT P0/P1。任务描述里的 "J4" 可能是笔误，或者板子版本不同。 | [文档] `scratchpad/txt/spruil8.txt:381-384`，本版重新核对过 |
| C2000Ware 26.02 里没有任何 EtherCAT 主站代码，只有从站。 | [实测] 第二版做过 grep（PDF 内容没有搜到，这一点有局限） |
| C2000Ware 26.02 自带 FreeRTOS **V11.3.0**，包括 `portable/CCS/ARM_CM4`。 | [源码] `kernel/FreeRTOS/Source/include/task.h:57` |

---

## 2. 候选逐项

### 2.1 SOEM（Simple Open EtherCAT Master）— OpenEtherCATsociety / rt-labs

- **版本与活跃度** [网页，GitHub API]：
  - v2.0.1 发布于 2026-10-15（说明是"修复若干 cybersecurity 问题并改进稳定性"）。之前是 v2.0.0（2025-07-11，改为双许可、删除旧 API、加入 ENI 解析和 CMake 配置）和 1.4.0（2019-07-02）。
  - 仓库 2,162 star，最近推送 2026-10-15，未归档。
  - 本地克隆是 `49fc34923b97`（tag `v2.0.1`，2026-10-14）[实测]；LubanCat 的 `/root/ecat/soem` 也是 `v2.0.1` [实测，ssh 只读]。
  - v2.0.1 里有一条 commit `a1e924d`"fix(nicdrv): validate wkc offset … Refs CVE-2026-82947"，同时修改了 linux、rtk、win32 三份 `nicdrv.c` [源码 git log]。**这说明 `nicdrv.c` 不只是胶水代码，里面也有要跟着上游走的安全修复**（见第 6 节）。
- **许可**：v2.x 为 **GPLv3 或 rt-labs 商业许可** [源码] `third_party/SOEM/LICENSE.md:9-25`。rt-labs 产品页 [网页] 写着：免费版"not intended for production use"，商业版"From: €490 / year and a €3 000 sign-up fee"，部署许可另售。旧版 1.4.0 是 GPLv2 加链接例外，但已停更，也没有 v2.0.1 的安全修复。
- **结构** [源码]：
  - 核心：`src/` 9 个 .c，`include/soem/`。
  - 平台层：`osal/<os>/`、`oshw/<os>/`。v2 中维护的平台只有 linux、win32、rtk（rt-labs rt-kernel）。
  - CMake 在 `CMakeLists.txt:184` 用 `include(cmake/${CMAKE_SYSTEM_NAME}.cmake)` 选平台，平台文件在源码树内（`cmake/rt-kernel.cmake:8-25`）。
  - 配置靠 `configure_file(include/soem/ec_options.h.in …)`（`CMakeLists.txt:117-120`）。
- **移植面** [源码]：
  - 核心实际用到的 osal 函数有：`osal_current_time`、`osal_timer_start`、`osal_timer_is_expired`、`osal_usleep`、`osal_mutex_create/destroy/lock/unlock`，以及 `osal_thread_create`（只在 `ec_config.c:745`，`EC_MAX_MAPT>1` 时才用）。核心**不调用 `osal_malloc`**，上下文可以静态分配。
  - oshw 层要提供 `oshw_mac_init/send/recv`、`oshw_htons/ntohs`、`oshw_find_adapters/free_adapters`。其中 `oshw_mac_*` 由 `oshw/rtk/nicdrv.c:95,263,325` 调用。
- **功能** [源码]：
  - 通信与配置：CoE/SDO（`src/ec_coe.c:121`）、自动配置和 PDO 映射（`src/ec_config.c:175,1604`）。
  - 邮箱协议：FoE（`src/ec_foe.c:78,235`）、EoE（`src/ec_eoe.c:340`）、SoE（`src/ec_soe.c:79`）。
  - DC：`ecx_configdc`/`ecx_dcsync0`（`src/ec_dc.c:250,33`）。
  - 冗余：需要第二个网口（`src/ec_main.c:265`），**CM 只有一个 EMAC，做不了**。
  - ENI：v2 新增解析器。
- **MCU 先例** [网页]：

  | 平台 | 说明 |
  |---|---|
  | NXP MCUXpresso `soem_servo_motor` | MIMXRT1180-EVK、FRDM-MIMXRT1186、i.MX943-EVK，页面写 "runs bare metal (no RTOS)"，网口是 NETC |
  | Espressif `espressif/soem` v0.1.0 | 基于 SOEM v2.0.0，只在 ESP32-P4 内部 EMAC 上验证过，而且只测了一个数字 IO 从站；默认配置下上下文约 124 KB（堆）；wrapper 是 Apache-2.0，SOEM 和改过的 OSAL/OSHW 是 GPLv3/商业。**它的源码组织方式就是"上游原样、移植层分开"**（见第 6 节） |
  | rt-labs `mtb-mw-soem` | Infineon XMC7200（创建 2025-08，最近推送 2026-09） |
  | GitHub 上的 STM32 个人移植 | `float-dr-eam/Porting-SOEM-on-STM32h743`（2026-07）、`Zterch/STM32F407_SOEM_Master`（2026-04）、`egerobotics/SOEM_STM32F4`（2026-03，F407 裸机 + DP83848）、`VictorJiaxinWang/STM32_EtherCAT_Master`（H743）、`String666/…STM32F407`；另有 `wpw0704/soem_renesas_e2s`。都是小项目，0–8 star |
  | D-Robotics RDK 的 MCU 侧 | SOEM + FreeRTOS |

  **没有找到任何 TI MCU（C2000/F2838x CM、TM4C/Tiva、MSP432E4）上的公开 SOEM 移植。** GitHub 仓库搜索 "soem tm4c"、"ethercat master c2000/f2838x/f28388d/tms320/tiva" 都是 0 条；代码搜索同时含 SOEM 标识符和 TI 驱动函数（`Ethernet_sendPacket`、`EMACTransmit`）的文件也是 0 条 [网页，gh search，2026-12-09]。GitHub 代码搜索只覆盖已索引的默认分支，所以这只是较弱的"没有找到"。E2E 1393914 里 TI 说"听说有客户改开源代码用在 F28388D 上"，但没有给出细节。
- **在 CM 上的移植工作量** [推断，部分有探针依据]：
  - osal：约 60 行，基于一个 64 位 µs 时间基准（CPUTimer 或 SysTick 扩展）。探针里的版本是 372 B 代码。
  - oshw：约 20 行胶水，把调用转给 NIC 驱动。
  - NIC 驱动：约 200–400 行，基于 driverlib。RX 回调把帧放进环形缓冲，`cm_nic_recv` 非阻塞地取一帧；同时要设置 MDIO 分频和 DP83822。
  - `nicdrv.c` 直接用上游 rtk 版（第 6 节）。
  - 另外还有：CPU1 侧的 pinmux、时钟、外设归属；链接脚本和 RAM 预算。
  - 不需要 RTOS。

### 2.2 CherryECAT — cherry-embedded（sakumisu）

- **版本与活跃度** [网页，GitHub API 原始 JSON]：
  - 仓库创建于 2025-09-14，最近推送 2026-12-06，179 star / 48 fork，未归档，有 issue 区但 open issues 为 0。
  - 发布历史：v1.0.0（2025-10-22）→ v1.1.0（2025-11-17：多端口 PHY、RA8P1 port、PDO 回调）→ v1.1.1（2025-12-17）→ v2.0.0（2026-01-27：`ec_htimer_update` 用于对齐 DC 参考时钟、single/multi domain）→ v2.0.1（2026-04-03）→ **v3.0.0（2026-11-10：断线后自动恢复）**。
  - 最新 commit 是 `7cd8915413`（2026-12-06），与本地快照一致，快照的 `VERSION` 是 3.0.0 [实测]。
  - 注意：WebFetch 的小模型把 v3.0.0 的日期读成了 2025-11-10，用 curl 取原始 JSON 核对后确认是 2026-11-10。
- **许可**：Apache-2.0。README 说"统一邮箱管理""基于它的 CoE/FoE/EoE + lwIP 代码""备份冗余"三类属于商业版，按 royalty-free 授权，其余功能可免费商用 [源码 `README.md:129-135`]。快照中 `src/ec_eoe.c` 和 `src/ec_foe.c` 是 **0 字节**，`src/ec_coe.c` 有 17,567 B [实测 ls]。
- **依赖**：README 写"RTOS only"（`README.md:16`）。osal 只有 FreeRTOS、RT-Thread、ThreadX 三种（`osal/`）。主站会创建 nonperiod、scan 两个线程和一个 linkdetect 定时器（`src/ec_master.c:438-448`），周期由 `ec_htimer_*` 硬件定时器驱动（`include/ec_port.h:13-31`）。
- **README 硬件门槛**（`README.md:36-50`）：
  - PDO 周期 ≥ 125 µs，DC 抖动约 3 µs。
  - CPU：CoreMark/MHz > 5.0，cache > 16K，memcpy > 100 MB/s。
  - ENET：要有描述符 DMA，lwIP iperf > 90 Mbps。
  - 高精度定时器：抖动 < 1 µs。
  - CM 不满足 CPU 这一条 [推断]。1 ms 级周期应该可行 [推断]。
- **时间戳**：默认直接读 `DWT_CYCCNT`（`src/ec_timestamp.c:50-84`）。C2000Ware 里找不到任何 DWT 引用 [实测 grep]，F2838x CM 是否实现了 DWT 未核实；可以用 `CONFIG_EC_TIMESTAMP_CUSTOM`（`ec_timestamp.c:8`）换成 CPUTimer。
- **PHY**：内置表有 DP83848、DP83825、DP83847、JL1111、KSZ8081、LAN8720、RTL8201、RTL8211、YT8522、LAN8742（`src/phy/chry_phy.c:22-33`），**没有 DP83822**。（第二版写成只有前三种，本版已改正。）
- **现成 port**：`port/netdev_{hpmicro,renesas,stm32h7}.c`。HPMicro 官方的 EtherCAT 主站 app 就是基于 CherryECAT 做的 [网页]。
- **TI 工具链** [实测，第二版探针，本版复核了日志]：
  - armcl：0 error、217 warning；需要 7 行 pre-include，因为 `include/ec_util.h:9,28,47` 只认 `__CC_ARM`、`__GNUC__`、IAR。
  - tiarmclang：0/0。
- **在 CM 上**：要跑 FreeRTOS，写约 450 行的 netdev（参照 stm32h7），htimer 用 CPUTimer ISR，自定义 timestamp，补 DP83822 驱动。移植层同样可以放在上游目录之外：它的 port 和 osal 本来就是按文件选的，配置走 `cherryecat_config.h`。

### 2.3 EtherCrab — ethercrab-rs（Rust）

- **状态** [网页]：crates.io 最新 **0.7.1**（2026-03-23），总下载约 11.8 万；GitHub 476 star，最近推送 2026-12-08。许可 MIT OR Apache-2.0。
- **no_std**：README 写着"Usable in `no_std` contexts with no allocator required, as long as an `async` executor is available"；Embassy 已勾选为测试过，RTIC 未勾选。
- **功能**：SII 自动配置、CoE 配置和 SDO、DC（延时测量、静态漂移补偿、OP 中周期同步）、基础 CiA402。README 清单里**没有 FoE/EoE/SoE/冗余**的条目；"从 ESI XML 加载配置"未勾选。
- **在 CM 上**：要用 Rust 的 thumbv7em 目标，不能用 TI 编译器。没有 F2838x 的 HAL，EMAC 驱动要自己写或者经 FFI 调 driverlib，还需要一个 executor。**不建议用在 CM 上** [推断]，可以在 LubanCat 上做交叉验证。

### 2.4 IgH EtherCAT Master（EtherLab）

- LubanCat 上是 **1.6.14**（`git describe` = `1.6.14`，2026-12-08）[实测，ssh 只读]。
- 许可：主站 GPLv2，用户库 LGPL。
- 功能：CoE（含 SDO info）、EoE、VoE、FoE（`FEATURES.md:50-66`，LubanCat 树），以及 SoE、DC；冗余要用 `--with-devices=2`（`configure.ac:1324`）。
- 它是 Linux 内核模块，`master/*.c` 大量依赖 `linux/` 头文件 [实测，第二版统计]。**不可移植到 CM**，只适合留在 LubanCat 一侧做参照。
- E2E 摘要提到 IgH 默认的 PDO 配置会让 TI ESC 每站延时增加约 400 ns（AM2432 帖）[摘要，未验证]。

### 2.5 KickCAT（leducp）

- C++，CeCILL-C。最近推送 2026-12-08 [网页 GitHub API]。
- 主站平台只有 Linux、PikeOS、Windows；NuttX 等只做从站 [网页，第二版查的 features 页]。
- 不适合 CM。

### 2.6 商业栈和协处理器

| 方案 | 与 MCU/TI 的关系（本版核实） | C2000/F2838x |
|---|---|---|
| **acontis EC-Master** | `acontis.com/de/os.html` [网页] 列出：Windows、Linux、Xenomai、VxWorks、QNX、**FreeRTOS**、RTX64、INtime、SylixOS、**Zephyr**、**CMSIS (Keil) 5.x**、On Time RTOS-32、**TI-RTOS**、INTEGRITY、uC/OS、MQX。MCU 有 STM32F769、STM32H743、STM32H747、i.MX RT1064、Infineon XMC4800；TI 只有 Sitara AM335x/AM437x/AM57xx/AM654x/AM64x、TDA4VM，以及 AM243x（ICSSG 驱动）。页面说"Easy portable to other platforms" | **未列出**。TI 在 E2E 1393914 建议找 Acontis 一类第三方 [网页] |
| **KPA EtherCAT Master**（koenig-pa GmbH，即任务里的 "Koenig/KPA"） | [网页] 支持 Windows、INtime、RTX64、Linux、Xenomai、QNX、VxWorks、FreeRTOS、ITRON，并有"OS-less solution tailored for embedded systems"；架构写的是 Intel、Arm、Zynq、Sitara；有 DC、cable/master redundancy、hot connect；可按平台提供源码许可 | 未列出 |
| **IBV icECAT** | TI 商店 `IBV-3P-ICECAT` [网页]：AM64x/AM243x（R5F FreeRTOS 或 A53 Linux）、TDA4 R5F、AM263P R5F、AM68/AM69 A53；"royalty-free"；ETG.1500 Class A/B；CoE/SoE/EoE/FoE/VoE、DC、部分 cable redundancy、hot connect；发布日期 2026-03-16；页面写"TI does not offer ongoing direct design support"。E2E FAQ 1424139 讲 AM64x EVM 做主站、LP-AM243 做从站 [摘要] | 未列出 |
| **CODESYS EtherCAT Master SL** | 依赖 CODESYS Control 运行时，按设备授权 [摘要]；TI 文档 SPRADH0 附录讲的是在 AM62/AM64/AM69 上用 CODESYS [摘要] | 未列出；CM 的 96 KB RAM 跑不了运行时 [推断] |
| **Hilscher netX 协处理器（comX/cifX）** | 主站固件跑在 netX 上，主机 MCU 通过 DPM（8/16 位并口）或 SPI（≤ 50 MHz）交换过程数据。comX 100 系列可通过加载固件并加主站许可切到主站协议；comX 52 只做从站；netX 90 是否有 EtherCAT 主站固件没有查清 [摘要] | 与 CPU 无关，F28388D 只需要一个 DPM/SPI 主机驱动 [推断]；要多一块模块 |

这些商业方案要用在 CM 上，都意味着找厂商做定制移植，费用和周期需要询价。协处理器方案不用移植，但要增加 BOM，主机侧还要写驱动。

### 2.7 TI 自己的说法和产品

- **TI 没有自己的 EtherCAT MainDevice 栈。**
  - E2E FAQ 1424136 列出 CODESYS、IBV icECAT、IgH、Acontis 四条第三方路线 [摘要]。
  - 同一组摘要里，TI 有一句大意是"客户可以免费用 IgH 或 SOEM，但 TI 不直接支持，需要客户自己投入"[摘要]。
  - TI 的工业通信 SDK 只做 SubDevice 侧（AM243x/AM263Px 的 `ETHERCAT_SUBDEVICE_*` 文档）[摘要]。
- **关于 F28388D**：
  - 1393914（2024，"Making this control card as EtherCAT Master"）[网页，全文]：TI 答复没有任何主站示例或指南，建议咨询 Acontis 这样的第三方开发商，并提到听说过有客户这样做，或者改开源代码在 F28388D 上用。
  - 1451659："TMS320F28388D cannot be used as an EtherCAT master, only a slave device"，建议用 Sitara [摘要，原帖遇到人机验证]。
  - 920344：主站栈请找第三方 [摘要]。
  - TI 技术文章 sszt442（C2000 实时控制 × 工业通信 Part 4）只讲 F28388D 从站，验证时主站用 TwinCAT 或 acontis EC-Engineer，没有提 C2000 做主站 [网页，PDF 全文]。
- **TM4C129/Tiva**：只找到一个提问帖（1570494，EK-TM4C129EXL 能否做主站），没有看到答复内容 [摘要]。

---

## 3. 对比表（面向 F28388D CM）

| | SOEM v2.0.1 | CherryECAT v3.0.0 | EtherCrab 0.7.1 | IgH 1.6.14 | KickCAT | acontis / KPA / IBV |
|---|---|---|---|---|---|---|
| 许可 | GPLv3 / 商业（rt-labs） | Apache-2.0，部分功能为免版税商业版 | MIT/Apache-2.0 | GPLv2 + LGPL lib | CeCILL-C | 商业（IBV 标 royalty-free，仅 Sitara） |
| 语言 | C | C | Rust | C（内核模块） | C++ | C/C++ |
| OS 依赖 | 无（裸机可用） | 必须 RTOS | async executor | Linux 内核 | Linux/PikeOS/Win | FreeRTOS/CMSIS/OS-less 等 |
| MCU 先例 | NXP RT1180 裸机、ESP32-P4、XMC7200、多个 STM32 | HPM、RA8P1、RZ/N2L、STM32H7 | STM32F4（embassy） | 无 | 主站无 | STM32F7/H7、i.MX RT1064、XMC4800 |
| CoE / DC | 有 / 有 | 有 / 有（PI） | SDO / 有 | 有 / 有 | 有 / 实验性 | 有 / 有 |
| FoE/EoE/SoE | 有/有/有 | 开源版无（空文件） | 无 | 有/有/有 | FoE 实验性 | 有 |
| 冗余 | 软件支持，但 CM 只有 1 个 EMAC | 商业版 | 无 | 需双网卡 | 有 | 有（同样受单 EMAC 限制） |
| TI 工具链 | armcl/tiarmclang 都能编过，上游文件不用改 [实测] | armcl 需 pre-include，tiarmclang 干净 [实测] | 不适用 | 不适用 | 未测 | 需厂商移植 |
| 移植层能否与上游分开 | **能，已实测**（第 5.3 节） | 能（port/osal 按文件选）[推断] | — | — | — | — |
| CM 移植量 | 小 | 中 | 大 | 不可行 | 大 | 厂商 |
| 与 LubanCat 对照 | **同版本，逐帧对比** | LubanCat 不支持（RTOS only） | 可 | 已在跑 | 可 | — |

---

## 4. 移植约束（与栈无关，CM 硬件本身）

- **单个 EMAC**：做不了 cable redundancy。同一网口上不能再跑 IP 栈，除非按 EtherType 0x88A4 分流 [推断；Espressif 组件页也写了"不要在同一端口跑 IP 栈"]。
- **RAM 约 94 KB**：SOEM 必须裁剪 `EC_MAXSLAVE`、`EC_MAXBUF`、`EC_MBXPOOLSIZE`、`EC_MAXODLIST` 等参数；默认链接脚本的 `.bss` 只有 16 KB（S3RAM），要改用 combined 脚本或自定义。
- **DMA 可访问的 RAM**：S RAM 按 TI 示例推断可以；C0/C1/E0 未核实。
- **周期定时**：SOEM 裸机时，bring-up 阶段建议**所有 SOEM 调用放在同一个执行上下文**（主循环，用定时器标志触发周期），原因见第 6.4 节。
- **MDIO 分频必须显式设置**（clock audit）。
- CPU1 要先完成以太网 GPIO/时钟和外设归属的配置，参考 `ethernet_c28x_config.projectspec`。

---

## 5. 本地编译探针（compile-only，没有生成固件，没有碰板子）

### 5.1 SOEM v2.0.1 footprint（`research/soem_footprint/`，第二版产物，本版复核了日志 `research/03_probe_rerun_2026-12-09.log`）[实测]

- armcl `-mv7M4 -me --float_support=none -O2 --opt_for_speed=2 --c99`：4 条 warning，0 error。
  - `ec_base.c:81,134`：enum 混用。
  - `ec_eoe.c:55`、`ec_foe.c:63`：`void*` 赋值给函数指针。
- tiarmclang（small 配置）：0 条诊断。

| `.text`（链接前） | armcl default | armcl small | tiarmclang small |
|---|---|---|---|
| 核心（base/coe/config/dc/eoe/foe/main/soe） | 32,662 B | 32,344 B | 44,024 B |
| `ec_print.c`（错误字符串表，可不链接） | 21,246 B | 21,246 B | 23,823 B |

| `sizeof` | default（EC_MAXSLAVE=200、EC_MAXBUF=16、EC_MBXPOOLSIZE=32 …，`CMakeLists.txt:13-33`） | small（EC_MAXSLAVE=8、EC_MAXBUF=4、EC_MAXGROUP=1、EC_MBXPOOLSIZE=4、EC_MAXODLIST=64、EC_MAXOELIST=64、EC_MAXELIST=16、EC_MAXIOSEGMENTS=16） |
|---|---|---|
| `ecx_contextt` | **191,768 B（超过 CM 全部 RAM）** | **31,464 B** |
| 其中 `ecx_portt` | 51,888 B | 15,312 B |
| `ec_mbxpoolt` | 47,728 B | 5,980 B |
| `ec_ODlistt` / `ec_OElistt`（只有 SDO info 用，由应用分配） | 48,132 / 12,290 B | 3,012 / 3,074 B |

### 5.2 CherryECAT `7cd8915413`（`research/cherryecat_compile_probe/`，第二版产物）[实测]

| | armcl -O2（加 pre-include） | tiarmclang -O2 |
|---|---|---|
| 诊断 | 0 error / 217 warning | 0 / 0 |
| `.text` 合计 | 35,748 B（shell `ec_cmd` 占 9,544 B） | 46,129 B（`ec_cmd` 占 12,342 B） |

结构体大小：`ec_master_t` 2,720 B，`ec_slave_t` 344 B。源码放在 session scratch：`<scratch>\dl_cherryecat\CherryECAT-7cd8915413`。

### 5.3 新增：上游原样 + 外置移植层（`research/03_upstream_split_probe/`）[实测]

命令：`sh research/03_upstream_split_probe/build_probe.sh`（2026-12-09 04:05，顺序执行，没有 `-j`），输出在 `build_probe.log`。

| 输入 | 来源 |
|---|---|
| `SOEM/src/*.c`（9 个）、`SOEM/include/soem/*.h`、`SOEM/osal/osal.h`、**`SOEM/oshw/rtk/nicdrv.c`、`nicdrv.h`、`oshw.h`** | 上游 v2.0.1，**只读，没改一个字** |
| `gen/soem/ec_options.h` | `tools/gen_ec_options.py` 从上游 `ec_options.h.in` 生成（做的是 CMake `configure_file` 同样的 `@VAR@` 替换；遇到未知模板变量会报错退出）。生成结果与第二版 small 配置逐字节相同 |
| `shim/kern/kern.h`（约 30 行）、`shim/drivers/ioctl.h`（空） | 我们的。上游 `oshw/rtk/nicdrv.c` 只用了 rt-kernel 的 `mtx_t/mtx_create/lock/unlock`（`nicdrv.c:91-93,125-127,197,223,286,300,378,435`）、`close()`（`:161,165`，只有 `sockhandle>=0` 时才调用，而 rtk 版始终是 -1）、`ASSERT()`（`:297`，只在冗余路径里）、`ntohs()`（`:413,425`） |
| `port/osal_defs.h`、`port/osal_cm.c`、`port/oshw_cm.c` | 我们的，CM 专用 |

结果：
- armcl 20.2.7：**0 error / 5 warning**，全部在上游文件里。4 条与 5.1 相同；另 1 条是 `nicdrv.c:298` "statement is unreachable"，即 shim 里的 `ASSERT(0)` 在冗余路径中会陷入死循环，这是故意的。
- tiarmclang 5.1.1 `-Wall`：**0 warning / 0 error**。
- `nicdrv.obj` 1,472 B，`osal_cm.obj` 372 B，`oshw_cm.obj` 56 B（armcl，`.text`）。
- 用 armnm 合并所有目标文件后，剩下的未定义符号只有：`cm_nic_init`、`cm_nic_send`、`cm_nic_recv`、`cm_port_time_us`，加上运行库的 `malloc/free`（只来自 port 的 `osal_malloc`）、`memcpy/memset/strlen/snprintf`，以及 `__aeabi_*`（其中 double 运算只来自 `ec_print.c`）。
- 构建结束时检查 `git -C third_party/SOEM status --porcelain`：输出为空，上游树没有被改动。

### 5.4 没有做的事

- 没有把以上任何代码链接成可运行镜像，也没有上板。周期性能、抖动、DC 都没测。
- 第 2 节里所有"周期可达 x"的说法都来自厂商资料或我的推断。

---

## 6. SOEM 移植层与上游分离方案（回应用户要求）

### 6.1 目标

升级 SOEM 时只需要"换上游版本 → 重新生成配置 → 重新编译"，不需要把我们的改动重新合到上游文件里。

### 6.2 建议目录（供 `cm/` 阶段使用）

```
ecat_master/
  third_party/SOEM/          上游原样，固定 commit（现为 v2.0.1 / 49fc34923b97；以后可改为 git submodule）
  third_party/patches/       万一必须改上游：每个改动一个 .patch，附上游 issue/PR；构建时检查能否干净应用
  cm/soem_port/              CM 移植层（只放我们自己的文件）
    ec_options.cfg + gen_ec_options.py  -> build/gen/soem/ec_options.h
    shim/kern/kern.h, shim/drivers/ioctl.h   让上游 oshw/rtk/nicdrv.c 原样编译
    osal_defs.h, osal_cm.c                   时间基准、延时、空 mutex
    oshw_cm.c                                oshw_mac_* -> cm_nic_*
  cm/nic/                    EMAC + DP83822 驱动：只有这一层用 driverlib，与 SOEM 无关，可以单独测试
  cm/app/                    主站应用（slaveinfo / simple_ng 风格），只调 SOEM 的公开 API
```

- include 顺序：`shim` → `soem_port` → `gen` → `SOEM/include` → `SOEM/osal` → `SOEM/oshw/rtk`。
- 编译列表：`SOEM/src/*.c`（`ec_print.c` 可选）、`SOEM/oshw/rtk/nicdrv.c`、`cm/soem_port/*.c`、`cm/nic/*.c`、`cm/app/*.c`。
- 探针 `research/03_upstream_split_probe/` 就是这个结构的最小版本，可以直接拿去用。

### 6.3 规则

1. 上游树不改任何文件。构建脚本最后跑一次 `git -C third_party/SOEM status --porcelain`，有输出就报错。
2. 配置只通过生成 `ec_options.h` 来改，不手改上游头文件。
3. 上游文件里的 warning 用编译选项按文件屏蔽（armcl `--diag_suppress`），不去改源码。
4. LubanCat 和 CM 用同一个上游 commit，这样逐帧对比才有意义。两边的源 MAC 都来自 `EC_PRIMARY_MAC_ARRAY`（linux `nicdrv.c:68,213-215`；rtk `nicdrv.c:61`）。
5. 升级流程：
   1. 切到新 tag；
   2. `git diff <旧> <新> -- osal/osal.h oshw/rtk include/soem/ec_options.h.in include/soem/soem.h`，看接口有没有变；
   3. 重新生成 `ec_options.h`，模板增加变量时脚本会报错；
   4. 用两个编译器重编；
   5. 核对未定义符号清单是否和第 5.3 节一致；
   6. LubanCat 也换到同一 tag，重做对照。

### 6.4 两种 `nicdrv.c` 方案的取舍

- **A（推荐）：用上游 `oshw/rtk/nicdrv.c` 原样加 shim。**
  - 好处：上游对 `nicdrv.c` 的修复会自动进来。v2.0.1 的 CVE-2026-82947 修复（`a1e924d`，"Drop frame if wkc offset is not within buffer bounds"）改的正是 `oshw/{linux,rtk,win32}/nicdrv.c` [源码]。
  - 代价一：rtk 版的结构是单线程轮询，`oshw_mac_recv` 每次非阻塞地返回一帧，没有帧时返回 0（`nicdrv.c:325-328`）。
  - 代价二：shim 把 mutex 做成了空操作。这只在**所有 SOEM 调用都在同一执行上下文**时才安全。如果以后改成"定时器 ISR 里发 process data，主循环里做 SDO"，就必须把 shim 里的 `mtx_lock/unlock` 改成 PRIMASK 关/开中断的临界区。
  - 代价三：冗余路径会 trap，不过 CM 本来也做不了冗余。
- **B：自己写 `nicdrv.c`。**
  - 例子：Espressif 组件是 SOEM v2.0.0 submodule 加回调式重写的 `port/oshw/nicdrv.c`，自带 elength 一致性检查，但没有上游 `a1e924d` 那段代码 [网页 gh]。兄弟目录 `research/02_soem_probe/port_bm/nicdrv.c` 是"Derived from SOEM oshw/rtk/nicdrv.c"的 247 行重写，已经手工加入了 wkc offset 边界检查（`:184-187`）[源码]。
  - 这种方案可以做得更贴合 EMAC（比如零拷贝、中断驱动），但每次升级都要人工比对上游 `nicdrv.c` 的改动。
  - 如果选 B，要在文件头记录"基于上游哪个 commit"，并把"diff 上游 `oshw/rtk/nicdrv.c`"写进升级流程。

### 6.5 许可提醒

移植层文件是我们自己写的，但和 GPLv3 的 SOEM 链接后，整个固件受 GPLv3 约束，除非购买 rt-labs 商业许可。仿照上游 rtk 文件写出来的部分，应保留 SOEM 的许可头。

---

## 7. 先例小结

| 先例 | 核 | 栈 | 来源 |
|---|---|---|---|
| NXP soem_servo_motor | i.MX RT1180 等，裸机 | SOEM | MCUXpresso 文档 [网页] |
| espressif/soem v0.1.0 | ESP32-P4 | SOEM v2.0.0（submodule + 外置 port） | 组件页、GitHub [网页] |
| rt-labs mtb-mw-soem | XMC7200 | SOEM | GitHub [网页] |
| 多个 STM32F407/H743 个人项目 | Cortex-M4/M7 | SOEM | GitHub [网页] |
| HPMicro ethercat_master | HPM6800 等（RISC-V） | CherryECAT | hpm-apps 文档 [网页，第二版] |
| ethercrab embassy-stm32 | STM32F429ZI | EtherCrab | GitHub [网页，第二版] |
| acontis | STM32F769/H743/H747、i.MX RT1064、XMC4800 | EC-Master | acontis OS 页 [网页] |
| **F2838x CM / 任何 TI Cortex-M EMAC** | — | — | **没有公开先例**；只有 TI 在 1393914 里说"听说有客户这样做"，没有细节 |

---

## 8. 推荐

### 8.1 学习 / bring-up（本项目）

1. **SOEM v2.0.1，裸机跑在 CM 上，按第 6 节"上游原样 + 外置移植层"组织（首选）。**
   - 与 LubanCat 同一 commit，可以逐帧对比；移植面最小，不需要 RTOS。
   - 上游文件不用改就能用 TI 两套编译器编过（第 5.3 节）。
   - 用 small 配置时 RAM 宽裕。
   - 建议顺序：
     1. 先单独测 NIC 驱动：只发、只收，然后 `cm_nic_*` 回环；
     2. 加上 SOEM 做 `ecx_config_init` 扫描（对照 LubanCat 上 slaveinfo 的帧）；
     3. 做 PDO 和 OP；
     4. 最后做 DC。
2. **CherryECAT v3.0.0 跑在 FreeRTOS（C2000Ware V11.3.0）上（第二阶段可选）。**
   - 适合想要 IgH 风格的 API、shell 和断线恢复时用。用 tiarmclang 编译。
   - 预期周期从 1 ms 起步 [推断]。开源版没有 FoE/EoE。
3. **EtherCrab**：只放在 LubanCat 上做独立实现的交叉验证。
4. **IgH**：保持在 LubanCat 上作为 Linux 参照（1.6.14 已装好）。
5. **KickCAT**：跳过。

### 8.2 产品

- **A. 主站必须集成在 F28388D 上（单芯片）：**
  1. **SOEM + rt-labs 商业许可。** 与学习路线是同一份代码；第 6 节的分离结构让安全修复可以低成本跟进。价格从每年 €490 起，加 €3,000 签约费 [网页]，具体条款要询价。TI 不提供支持。
  2. **CherryECAT。** 核心是 Apache-2.0；FoE/EoE/冗余要买免版税的商业版。项目年轻（首发 2025-10），而且 CM 低于它的推荐硬件规格。
  3. **acontis 或 KPA 定制移植。** 适合需要 ETG.1500 一致性和正式商业支持的场景；两家都没列出 C2000，费用和周期未知。
- **B. 可以改硬件或架构（更推荐）：**
  - 按 TI 的官方路线，主站放 Sitara（AM243x/AM263P R5F + IBV icECAT 或 acontis；或者 AM64x/AM62x Linux + IgH、acontis、CODESYS），F28388D 做 SubDevice。也可以用 Linux SBC（类似 LubanCat）做主站。
  - 如果确实要让 F28388D 这块板"带主站"，又不想自己维护协议栈，可以考虑 Hilscher comX/netX 这类通信模块，主站固件由厂商维护，F28388D 只写 DPM/SPI 主机驱动。此项只部分核实（第 2.6 节）。
- **无论哪条路**：
  - ETG FAQ 写"The license for implementing an EtherCAT master is free of charge"（2008 年版）。产品化前应向 ETG/Beckhoff 确认是否需要签（免费的）主站许可协议。
  - 以上不构成法律意见。

---

## 9. 风险

- **TI 不支持**：CM 做主站不在 TI 的支持范围内，EMAC/DMA 细节只能靠 TRM 和 driverlib 源码。
- **单 EMAC**：没有冗余，也不能和 TCP/IP 共用端口（除非做分流）。
- **RAM**：默认配置放不下；默认链接脚本的 `.bss` 只有 16 KB；DMA 可访问的范围只有 S RAM 有间接证据。
- **并发**：方案 A 的 shim 用空 mutex，只适用于单执行上下文（第 6.4 节）。
- **GPLv3**：会传染到整个固件，产品必须买商业许可或换栈。
- **CherryECAT**：CM 低于它的硬件门槛；DWT 是否存在未核实。
- **证据强度**：大部分 E2E 内容只有搜索摘要（1393914 除外）；Hilscher 主站固件和 netX 型号的对应关系没有查清；GitHub 上"没有 TI 移植"是弱证据。
- **接口编号**：手册写以太网口是 J5，任务描述写的是 J4。

## 10. 待确认的问题

1. 板上普通以太网 RJ45 到底是 J4 还是 J5？SPRUIL8B 写的是 J5。
2. F2838x CM 的 EMAC DMA 能否访问 C0/C1/E0？要查 TRM。
3. F2838x CM 是否实现了 DWT `CYCCNT`？这关系到 CherryECAT 的默认时间戳，以及高精度计时手段。
4. 产品化时是否需要向 Beckhoff/ETG 签署（免费的）EtherCAT Master License？
5. rt-labs SOEM 商业许可的实际条款：按设备还是按项目？部署许可怎么计价？
6. acontis 和 KPA 是否愿意做 F2838x CM 的定制移植，费用多少？
7. CherryECAT 商业版的价格和获取方式（QQ 群 563650597）。
8. 哪款 Hilscher 模块/固件支持 EtherCAT 主站，SPI 模式下的性能如何？

---

## 11. 来源

本地：
- `E:\C2000\ecat_master\third_party\SOEM`（v2.0.1，`49fc34923b97`；commit `a1e924d`）
- `C:\ti\C2000Ware_26_02_00_00\...`（见正文 file:line）
- `research/03_upstream_split_probe/`（本版新增：`build_probe.sh`、`build_probe.log`、`README.txt`）
- `research/soem_footprint/`、`research/cherryecat_compile_probe/`、`research/03_probe_rerun_2026-12-09.log`
- 兄弟目录 `research/02_soem_probe/port_bm/`（只读参考）
- `research/04_work/etg_faq.txt`（ETG FAQ，落款 18.12.2008）
- scratch：`txt/spruil8.txt`、`txt/sch002.txt`、`dl_cherryecat/CherryECAT-7cd8915413/`、`web03/sszt442.pdf`、`web03/esp_nicdrv.c`（路径前缀 `<scratch>\`）
- LubanCat `/root/ecat/igh`（1.6.14）、`/root/ecat/soem`（v2.0.1）：只读 `git describe`

网页（2026-12-09 访问）：
- SOEM：https://api.github.com/repos/OpenEtherCATsociety/SOEM/releases ；https://github.com/OpenEtherCATsociety/SOEM ；https://rt-labs.com/product/soem/
- SOEM 移植：https://docs.mcuxpresso.nxp.com/mcuxsdk/latest/html/examples/soem_examples/soem_servo_motor/bm/readme.html ；https://components.espressif.com/components/espressif/soem ；https://github.com/espressif/idf-extra-components/tree/master/soem （`CMakeLists.txt`、`port/`、`.gitmodules`）；https://github.com/rtlabs-com/mtb-mw-soem ；https://github.com/egerobotics/SOEM_STM32F4 ；https://github.com/float-dr-eam/Porting-SOEM-on-STM32h743 ；GitHub 仓库/代码搜索（gh api search/repositories、search/code）
- CherryECAT：https://api.github.com/repos/cherry-embedded/CherryECAT （及 /releases、/commits）；https://hpm-apps.readthedocs.io/en/latest/apps/ethercat_master/README_en.html
- EtherCrab：https://crates.io/api/v1/crates/ethercrab ；https://raw.githubusercontent.com/ethercrab-rs/ethercrab/main/README.md
- KickCAT：https://api.github.com/repos/leducp/KickCAT ；https://leducp.github.io/KickCAT/user-guide/features/
- 商业栈：https://acontis.com/de/os.html ；https://koenig-pa.de/products/ethercat/kpa-ethercat-master/ ；https://www.ti.com/tool/IBV-3P-ICECAT ；https://www.st.com/en/partner-products-and-services/ec-master-ethercat-maindevice-stack.html （本版访问超时，未能复核）；Hilscher：https://www.hilscher.com/products/multiprotocol-socs-stacks/multiprotocol-socs/netx-90 、https://hilscher.atlassian.net/wiki/spaces/COMX/overview （搜索摘要）
- TI：
  - https://e2e.ti.com/support/microcontrollers/c2000-microcontrollers-group/c2000/f/c2000-microcontrollers-forum/1393914/tmdscncd28388d-making-this-control-card-as-ethercat-master （内置浏览器读到全文）
  - …/1451659/tms320f28388d-can-tms320f28388d-be-used-as-ethercat-master （人机验证，只有摘要）
  - …/920344/tms320f28388d---ethercat-master-stack-implementation （摘要）
  - https://e2e.ti.com/support/processors-group/processors/f/processors-forum/1424136/faq-how-to-setup-an-ethercat-network-using-ti-processors （摘要）
  - …/1424139/faq-how-to-setup-ibv-icecat-ethercat-master-stack-on-ti-processors （摘要）
  - https://e2e.ti.com/support/microcontrollers/arm-based-microcontrollers-group/arm-based-microcontrollers/f/arm-based-microcontrollers-forum/1168494/faq-mcu-plus-sdk-am243x-ethercat-maindevice-with-ti-sitara-devices-am243x-am263x （标题）
  - …/1570494/ek-tm4c129exl-ek-tm4c129exl---ethercat-master （标题）
  - https://ti.com/lit/pdf/sszt442 （PDF 全文）；SPRADH0（摘要）
- ETG：https://ethercat.org/pdf/english/EtherCAT_FAQs.pdf （本地文本 `research/04_work/etg_faq.txt`）

---

## 12. 本版相对第二版的更正

1. **E2E"一位用户自称在 F28388D CM 上跑了改过的 SOEM，TI 说没听说过"**：这条找不到出处，已删除。能核实到的只有 1393914 原文：TI 答复者说**听说过**有客户这样做，或者改开源代码用在 F28388D 上。
2. **CherryECAT 内置 PHY 表**：不是只有 DP83848/25/47，共 10 种（`src/phy/chry_phy.c:22-33`）。结论不变：没有 DP83822。
3. **CherryECAT 发布历史**：补上 v1.1.0、v1.1.1。
4. **acontis**：由"搜索摘要"升级为直接读 OS 页，补充了 XMC4800、STM32F769/H747、CMSIS (Keil)、TI-RTOS；确认没有 C2000。
5. 新增内容：默认 CM 链接脚本的 `.bss` 只有 16 KB；从 TI 以太网示例推断 S RAM 可被 DMA 访问；SOEM 核心不调用 `osal_malloc`；`nicdrv.c` 里的 CVE 修复。
