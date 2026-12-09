# 02 — SOEM v2.0.1 移植到 F28388D CM（裸机 Cortex-M4）的分析

日期：2026-12-09（PC 蓝屏后的重做）。
对象：`E:\C2000\ecat_master\third_party\SOEM`，`git describe` = `v2.0.1`，HEAD `49fc34923b97`（author date 2026-10-09，committer date 2026-10-14）[实测]。只读，没有改动这棵树。
目标：F28388D 的 CM 核（Cortex-M4，125 MHz，裸机），C2000Ware 26.02.00.00，TI armcl 20.2.7.LTS（`-mv7M4 -me --float_support=none`）。

证据标记：
- **[实测]**：本次实际运行并看到的结果，附命令或产物路径。
- **[源码]**：直接读本地源码得到，附 `file:line`（SOEM 路径相对 `third_party/SOEM/`；C2000Ware 路径相对 `C:\ti\C2000Ware_26_02_00_00\`）。
- **[网页]**：本次 WebSearch/WebFetch/`gh api` 查到，附 URL（第 13 节）。
- **[推断]**：我的推理，没有验证。

本次运行过的东西（全部只在 `research/02_soem_probe/` 下读写；没有碰任何板子、探针、CCS workspace、c2k.py；armcl 全程串行调用）：
- `research/02_soem_probe/probe3.sh`：5 套 `ec_options.h` 配置 × 编译 SOEM 全部 9 个核心源文件 + 裸机 port + 探针 main，并分别链接 3 个变体，输出到 `out3/`。上一轮的 `probe2.sh` 能编译，但链接失败：库路径以 MSYS 形式 `/c/ti/...` 传给 armlnk，导致找不到 `libc.a`，而且多个 `main_*.obj` 被同时链进一个程序。`probe3.sh` 改成 Windows 路径，每个变体单独链接。链接命令文件是 `link/probe_cm3.cmd`：从 C2000Ware 的 `2838x_FLASH_combined_sxram_lnk_cm.cmd` 复制后修改。改动只有一处：`.text` 从 SECTOR1 开始放，好让 `.cinit` 能放进 SECTOR0。
- `research/02_soem_probe/probe4_rtkshim.sh`：**上游 `oshw/rtk/nicdrv.c`、`oshw/rtk/oshw.c` 一行不改**，配 3 个很小的替身头文件编译、链接，输出到 `out4/`（见第 3.3 节、第 10 节）。
- `out3/lang_check/`：C89/C99/C11 × relaxed/strict 的语言模式矩阵，以及 armcl 默认语言标准的探测。
- 上一轮留下的 `port_bm/`（裸机 osal/oshw/nicdrv，约 450 行）、`link/`、`sizes.c` 已逐行复核，判断可用，直接沿用。`out2/` 保留未动（链接部分无效）。

> 以上全部是 **编译/链接级** 的证据，没有任何代码在 CM 上运行过。

---

## 0. 结论速览

1. **能移植，移植面小。** SOEM 核心（`src/*.c`，9 个文件，约 9 000 行）对平台的要求只有三个头文件加四类实现：`osal_defs.h`（类型和宏）、`osal.c`（15 个函数，裸机下真正要写的是时间和忙等）、`nicdrv.h/.c`（`ecx_portt` 结构和 9 个函数）、`oshw.h/.c`（字节序和网卡枚举）。核心本身**不调用 `malloc`**，**不需要线程**（`EC_MAX_MAPT=1` 时），**不需要 `<sys/time.h>`** [源码]。
2. **最接近的现成 port 是 `rtk`（rt-labs 的 rt-kernel）。** 它的 `nicdrv.c` 不走 socket，只通过 3 个拷贝式、非阻塞、轮询的函数 `oshw_mac_init/send/recv`（`oshw/rtk/oshw.h:23-25`）和驱动交互，而且是单网卡。它的 `osal` 依赖 rt-kernel，时间分辨率只有 ms（`osal/rtk/osal.c:13`），也没实现 `osal_monotonic_sleep`，所以 osal 部分要按 linux 版的语义自己写 [源码]。
3. **关键验证：上游 `oshw/rtk/nicdrv.c` + `oshw.c` 可以原样编译、链接到 CM。** 只需 3 个替身头文件（`kern/kern.h`、`drivers/ioctl.h`、`lwip/inet.h`，合计约 40 行）加一个约 50 行的 `rtkshim.c`（实现 `mtx_*` 和 `oshw_mac_*`）。编译 0 个新增 warning，链接成功 [实测 `out4/`]。这意味着 **整个 SOEM（核心 + nicdrv）都可以保持上游原样**，CM 相关代码全部放在我们自己的目录里，正好满足"移植层和上游分开、以后能跟上游"的要求（第 10 节）。
4. **默认配置放不下，缩减到 ≤8 从站后放得下。**
   - 默认 `ecx_contextt` = **191 648 B**，链接时 `.bss` 需要 0x2f4ad = 193 709 B，而 SxRAM 只有 63 480 B，**链接失败** [实测]。
   - 推荐的 cm8 配置下 `ecx_contextt` = **31 752 B**；带 8 个帧缓冲/8 个邮箱的版本 = 50 000 B [实测]。
   - CM 实际可用 RAM 约 **94 KB**（C0 8K + C1 8K + S0–S3 62K + E0 16K），**不是**任务描述里说的"几百 KB" [源码 cmd 文件]。
5. **链接后的实际占用（cm8，-O2，C11）：**
   - Flash：代码 31.2 KB。其中 SOEM 核心加 port 约 23.2 KB，TI RTS 7.6 KB；RTS 这部分主要来自 `ec_config.c:403` 的 `snprintf`，以及它带进来的软件 double 运算。
   - RAM：37.9 KB，含 4 KB 栈。
   - 静态调用图得到的最坏栈深为 1 444–1 508 B（不含用户 hook 和中断）。
   - 链入 `ec_print` 会再多 20.5 KB 只读字符串表 [实测]。
6. **编译器：** armcl 20.2.7 的**默认语言模式是 C89**（`__STDC_VERSION__`=199409），`ec_main.c:290,359` 在 C89 下编不过。`--c99` 或 `--c11`（默认 relaxed 模式）可以 0 error 编过，只有 4 条无害 warning。`--strict_ansi` 两种都不行。C2000Ware 的 CM 工程没有传语言选项，**所以 SOEM 文件必须额外加 `--c11`** [实测]。
7. **线程：** v2 的设计默认有 RT 线程（过程数据加 `ecx_mbxhandler`）、检查线程和应用线程（SDO），三者之间用 mutex 保护 [源码 `samples/ec_sample`]。裸机分两阶段：
   - **A 阶段**：单一主循环。所有 SOEM 调用都在同一上下文里，mutex 做成空实现，`EC_MAX_MAPT=1`，OP 状态下不做阻塞的 SDO。
   - **B 阶段**：定时器 ISR 承担原来 RT 线程的工作，主循环做检查和 SDO（走 v2 的 cyclic mailbox）。此时 "mutex" 实现为"屏蔽该定时器中断"，同时把 `EC_TIMEOUTRET` 调小（第 7 节）。
8. **许可：** v2.x 是 **GPL-3.0-only 或 rt-labs 商业许可**（`soem.spdx:17`）。研发内部使用不对外分发时，GPLv3 不附加条件。**发出去的固件**只要静态链接了 SOEM，就要么整体按 GPLv3 提供源码，要么购买商业许可。rt-labs 页面写的价格是"From €490 / year and a €3 000 sign-up fee"，免费版"not intended for production use"[网页]。以上不构成法律意见。
9. **MCU 先例：**
   - NXP 在 MCUXpresso SDK 里提供了 SOEM **裸机** 示例（i.MX RT10xx/RT11xx 的 ENET，RT1180 的 NETC）。
   - Espressif 发布了基于 SOEM v2.0.0 的组件 `espressif/soem` 0.1.0，但只验证过一个 IO 从站。
   - D-Robotics 有 FreeRTOS 上的 v2 风格移植；STM32F407、F767 等有若干基于 v1.x 的裸机移植。
   - SOEM 作者 Arthur Ketels 在 issue 里说过：写网卡驱动是主要工作量；他在 144 MHz 的单核 Cortex-M4 上跑到过 25 kHz [网页]。
   - **没有找到任何公开的 C2000/F2838x SOEM 移植。**

---

## 1. 版本与代码结构

| 项 | 事实 | 证据 |
|---|---|---|
| 版本 | tag `v2.0.1` = `49fc349 fix(config): mailbox status length for overlapped mode`；v2.0.0..v2.0.1 共 44 个提交，大多是 `fix(...)` 类的安全/健壮性修复 | [实测] `git log` |
| 核心 | `src/ec_{base,coe,config,dc,eoe,foe,main,print,soe}.c` + `include/soem/*.h`，共 10 666 行（含头文件） | [实测] `wc -l` |
| 维护中的 port | `osal/{linux,win32,rtk}`、`oshw/{linux,win32,rtk}` | [源码] 目录 |
| 不再维护的 port | `contrib/{osal,oshw}/{erika,intime,macosx,rtems,vxworks}`，提交 `5d87e8d`"Move unmaintained ports and samples to contrib folder" | [实测] `git show` |
| 构建 | CMake ≥ 3.28；平台层由 `include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/${CMAKE_SYSTEM_NAME}.cmake)` 选出 | [源码] `CMakeLists.txt:5,184` |
| 可配置项 | 全部是 CMake `CACHE STRING`，通过 `configure_file` 生成 `${SOEM_BINARY_DIR}/include/soem/ec_options.h` | [源码] `CMakeLists.txt:13-47,117-120` |
| 公共头 | 应用只需要 `#include "soem/soem.h"` | [源码] `include/soem/soem.h:15-26` |

**对移植的含义：**
- SOEM 的 CMake 只能从**自己树内**的 `cmake/<System>.cmake` 选平台，新增平台就得往上游树里加文件。所以 CM 侧**不用** SOEM 的 CMake，改用我们自己的 armcl 脚本或 CCS 工程，按路径引用上游源文件。
- LubanCat 侧照常使用上游 CMake，只通过 `-D` 覆盖缓存变量，不需要改源码。

---

## 2. 移植层契约：新 port 必须提供什么（任务第 1 问）

### 2.1 包含关系

- 核心 `.c` 依次包含 `"soem/soem.h"`、`<string.h>`、`"osal.h"`、`"oshw.h"`（例：`src/ec_main.c:16-19`），只有 `ec_config.c:16` 和 `ec_print.c:17` 还包含 `<stdio.h>`。**没有任何核心文件包含 `<sys/time.h>`、`<pthread.h>` 或网络头文件** [源码 `grep #include src/*.c`]。
- `osal/osal.h:14` 先包含 `"osal_defs.h"`，`:15-16` 才包含 `<stdint.h>`、`<stddef.h>`。因此 **`osal_defs.h` 如果用到 `int32_t` 之类的类型，必须自己先包含 `<stdint.h>`** [源码]。
- `include/soem/soem.h:17` 在 `ec_type.h` 之后、`ec_base.h` 之前包含 `"nicdrv.h"`。所以 `nicdrv.h` 里可以直接使用 `ec_bufT`、`EC_MAXBUF`、`uint8` 等，并且必须定义 `ecx_portt`、`ecx_redportt`（`ec_base.h`、`ec_main.h` 要用）[源码]。
- `soem/ec_options.h` 由 `include/soem/ec_options.h.in` 生成，模板里共有 31 个不同的 `@NAME@` 占位符 [实测 `grep -o`]。

### 2.2 `osal_defs.h` 必须提供的类型和宏

| 名称 | 形式 / 要求 | 核心中的使用位置 | CM 裸机做法 |
|---|---|---|---|
| `ec_timet` | 宏或 typedef，**成员名必须是 `tv_sec`、`tv_nsec`**（单位：秒、纳秒） | `osal.h:39`（`osal_timert`）；`osal.h:174-216` 的 timespec 宏；`ec_type.h:483`（`ec_errort.Time`）；`ec_dc.c:269-271`；`ec_print.c:312`；样例程序 | armcl 20.2.7 **没有 `<sys/time.h>`** [实测 `ls include/sys`]，它的 `struct timespec`（`include/sys/_timespec.h`）在 armcl 下 `time_t` 是 **uint32**（`include/machine/_types.h:114-118`，除非定义 `__TI_TIME_USES_64`）。`osal_timespecsub` 会产生负的中间值，所以自定义 `typedef struct { int32_t tv_sec; int32_t tv_nsec; }` [源码 + `port_bm/osal_defs.h`] |
| `OSAL_PACKED_BEGIN` / `OSAL_PACKED` / `OSAL_PACKED_END` | 让 `typedef struct OSAL_PACKED {...}` 按 1 字节对齐；外部预定义了 `OSAL_PACKED` 时可跳过 | `ec_type.h:65-99`；`ec_main.h:30-63,436-507`；`ec_coe.c:20-57`；`ec_foe.c:30-49`；`ec_soe.h`；`ec_eoe.h` | `__attribute__((__packed__))`。armcl 在默认 relaxed 模式下接受，打包后的尺寸已核对：`ec_comt` 12、`ec_etherheadert` 14、`ec_mbxheadert` 6、`ec_fmmut` 16、`ec_smt` 8 [实测 `out3/*/sizes.asm`] |
| `EC_PRINT(...)` | 可变参数宏（C99） | `ec_config.c` 多处；`ec_main.c:314,332,366,1624`；`ec_eoe.c:363` | 不定义 `EC_DEBUG` 时为空宏；需要时指向 UART printf |
| `OSAL_THREAD_HANDLE`、`OSAL_THREAD_FUNC`、`OSAL_THREAD_FUNC_RT` | 类型宏 | 核心只在 `EC_MAX_MAPT > 1` 时用到（`ec_config.c:30-32,682-689`）；另外用于样例程序 | `void *` / `void` |
| `osal_mutext` | 类型名；核心只把它当 `osal_mutext *` 存储 | `ec_main.h:74,91`；`ec_main.c:358,380` | 任意类型（`port_bm` 用的是 `uint8_t`） |
| `osal_timespec_from_usec`、`osal_timespeccmp`、`osal_timespecadd`、`osal_timespecsub` | 可选覆盖，`#ifndef` 有默认实现 | `osal.h:174-216` | 用默认实现即可 |
| `EC_LITTLE_ENDIAN` / `EC_BIG_ENDIAN` | 两个都没定义时默认小端 | `ec_type.h:32-34` | 不用管（Cortex-M4 是小端） |

### 2.3 `osal.c` 的 15 个函数（声明在 `osal/osal.h:52-172`）

| 函数 | 要求的语义 | 核心是否调用 | 裸机实现建议 |
|---|---|---|---|
| `void osal_get_monotonic_time(ec_timet *ts)` | 单调、严格递增，用于时间间隔（`osal.h:42-52`） | 间接调用：`osal_timer_*` 用它；样例直接调用 | CM 有 3 个 CPUTimer（`driverlib_cm/inc/hw_memmap.h:84-86`），`cputimer.h:278-351` 提供 `setPreScaler/setPeriod/getTimerCount`。用一个 32 位递减计数器预分频到 1 MHz，再在软件里扩展成 64 位 µs（32 位约 71.6 min 回绕一次）。也可以考虑 EMAC 的 PTP 时钟 [推断] |
| `ec_timet osal_current_time(void)` | "当前时间"，用作 DC 初始系统时间和错误时间戳 | 是：`ec_dc.c:269`；`ec_main.c:158,209,234`；`ec_coe.c:72`；`ec_soe.c:53` | **返回"上电时间 + 946 684 800 s"**。原因是 `ec_dc.c:270` 会先减去 946 684 800（换算到 2000-01-01 纪元）；如果只返回上电时间，`tv_sec` 会变成负数，DC 起始时间就是垃圾值 [源码 + 推断]。`port_bm/osal.c` 已按这个方式实现 |
| `void osal_time_diff(start, end, diff)` | `end - start` | 否，只在样例中用（`simple_ng.c:48`） | 用 `osal_timespecsub` |
| `void osal_timer_start(osal_timert *, uint32 us)` | 记录到期时刻 | 是，所有超时都靠它（`ec_main.c:1113,1235,1603,...`） | 照抄 linux 版 |
| `boolean osal_timer_is_expired(osal_timert *)` | 是否已到期 | 是，在忙等循环里反复调用 | 要足够便宜（一次计时器读取加比较） |
| `int osal_usleep(uint32 us)` | 睡眠 | 是：`ec_main.c:1134`（statecheck 每轮 1 ms）；`EC_LOCALDELAY` = 200 µs（`ec_main.c:22`）用在邮箱轮询；`ec_config.c:739,759,1709`（5 ms） | 忙等加 idle hook。B 阶段这段时间正好让给 ISR |
| `int osal_monotonic_sleep(ec_timet *abs)` | 睡到绝对时刻 | 否，只在样例中用（`ec_sample.c:81`）。**rtk port 没有实现它**（`osal/rtk/osal.c` 里只有其余 14 个函数） | 忙等；最好不要用它来做周期调度，改用定时器中断 |
| `void *osal_malloc(size_t)` / `void osal_free(void *)` | 堆 | **否**：v2.0.1 核心里没有 `malloc`/`osal_malloc` 调用（`grep` 无结果），只有 linux 的 `osal_mutex_create` 用到 | 可以写成桩函数，`--heap_size=0` |
| `int osal_thread_create(void *h, int stack, void *func, void *param)` / `_rt` | 成功返回 1 | 只在 `EC_MAX_MAPT > 1` 时调用（`ec_config.c:735-746`） | 返回 0。**`EC_MAX_MAPT` 必须保持 1**：大于 1 而建线程失败时，`ecx_mapt[].running` 会一直是 1，`ec_config.c:737-761` 的等待循环永远退不出来 [源码 + 推断] |
| `void *osal_mutex_create(void)` | 返回非 NULL | 是：`ec_main.c:358`（邮箱池）、`:380`（每组发送队列）；`ecx_close` 只在非 NULL 时才 destroy（`ec_main.c:293-297`） | 返回一个静态哑对象的地址 |
| `osal_mutex_destroy/lock/unlock(void *)` | 互斥 | 是：邮箱池和队列操作（`ec_main.c:306-550`） | A 阶段为空操作；B 阶段见第 7.3 节 |

### 2.4 `nicdrv.h`：类型和函数

核心直接访问 `ecx_portt` 的以下字段 [实测 `grep -o "port->..."`]：
- `txbuf[EC_MAXBUF]`（`ec_bufT`，即 `uint8[EC_BUFSIZE]`）：`ec_base.c` 共 16 处；`ec_main.c:2584,2622,2663`
- `txbuflength[EC_MAXBUF]`（`int`）：`ec_base.c:86,112,139`
- `rxbuf[EC_MAXBUF]`：`ec_base.c`（读回数据）；`ec_main.c:2714-2751`
- `txbuf2`、`txbuflength2`、`redport`：只在 `ecx_init_redundant` 里用（`ec_main.c:271-279`）
- 类型 `ecx_redportt`：`ec_main.h:585` 的原型要用。单网卡时可以是一个空壳

全局变量：`const uint16 priMAC[3]`、`secMAC[3]`，取值来自 `EC_PRIMARY_MAC_ARRAY` 和 `EC_SECONDARY_MAC_ARRAY`；`ec_main.c:276` 用到了 `secMAC`。

函数如下（原型见 `oshw/linux/nicdrv.h:94-102`）：

| 函数 | 核心调用点 | 语义 |
|---|---|---|
| `int ecx_setupnic(ecx_portt *port, const char *ifname, int secondary)` | `ec_main.c:255`（`ecx_init`）、`:272-273` | 初始化网卡，清空 `rxbufstat[]`，**给所有 `txbuf[i]` 和 `txbuf2` 预先写好以太网头**（DA=ff:ff:ff:ff:ff:ff，SA=priMAC，EtherType 0x88A4）。成功返回 >0。裸机下 `ifname` 可以忽略 |
| `int ecx_closenic(ecx_portt *)` | `ec_main.c:298` | 关闭网卡 |
| `uint8 ecx_getindex(ecx_portt *)` | `ec_base.c:162` 等；`ec_main.c:927,2580,2618,2659` | 从 `lastidx+1` 开始轮询找 `EC_BUF_EMPTY`，标记为 `ALLOC`，返回下标。这个下标同时写进数据报头的 `index` 字节（`ec_base.c:77`），收发靠它配对。**找满 `EC_MAXBUF` 个都不空时会默默复用一个忙的下标**（`oshw/linux/nicdrv.c:236-247`），所以 `EC_MAXBUF` 必须不小于同时在途的帧数 |
| `void ecx_setbufstat(ecx_portt *, uint8 idx, int state)` | `ec_base.c:168` 等；`ec_main.c:950,2762` | 调用方用完缓冲后置回 `EC_BUF_EMPTY`。**如果漏掉这一步，缓冲就泄漏了** |
| `int ecx_outframe_red(ecx_portt *, uint8 idx)` | `ec_main.c:2594,2632,2673`（过程数据） | 把 SA 的第二个字改写为 `priMAC[1]`，然后 `ecx_outframe(port, idx, 0)`。冗余模式下另外在副口发送 `txbuf2` |
| `int ecx_waitinframe(ecx_portt *, uint8 idx, int timeout_us)` | `ec_main.c:2721` | 反复调用 `ecx_inframe`，直到拿到这个 idx 的帧（返回 WKC）或超时（返回 `EC_NOFRAME` = -1） |
| `int ecx_srconfirm(ecx_portt *, uint8 idx, int timeout_us)` | 所有阻塞原语（BRD/APRD/FPRD/LRW…，`ec_base.c:166` 等） | 循环执行：发送，再等 `min(timeout, EC_TIMEOUTRET)`；没收到就**用同一个 idx 重发**，直到总时长达到 `timeout`（`oshw/linux/nicdrv.c:614-639`） |
| port 内部函数：`ec_setupheader`、`ecx_outframe`、`ecx_inframe`、`ecx_recvpkt`、`ecx_waitinframe_red` | 核心不直接调用 | 见第 2.5 节 |

### 2.5 缓冲/下标状态机（`ec_type.h:151-162`：`EC_BUF_EMPTY=0, ALLOC=1, TX=2, RCVD=3, COMPLETE=4`）

```
            ecx_getindex()                 ecx_outframe(): 先置 TX 再发送
 EMPTY ───────────────────► ALLOC ─────────────────────────────────────► TX
   ▲                                                                       │
   │ ecx_setbufstat(EMPTY)                    发送失败（linux 版才会回退）  │
   │ 由调用方执行：                         TX ──► EMPTY（linux nicdrv.c:291-294）
   │ ec_base.c:168、ec_main.c:2762                                         │
   │                                                                       ▼
   │      ecx_inframe(idx)：读到的帧 index == idx   ───────────────────► COMPLETE
   └──────────────  COMPLETE / RCVD                                        ▲
                                                                           │ ecx_inframe(idx)
          ecx_inframe(other)：读到的帧 index == idx，且 idx 处于 TX ──► RCVD ┘
```

规则如下（依据 `oshw/linux/nicdrv.c:378-471`，rtk 版 `oshw/rtk/nicdrv.c:347-440` 逻辑相同）：
1. `ecx_outframe` **先**把状态置为 `TX` **再**发送（`linux/nicdrv.c:289-290`），这样即使应答回来得很快也不会被丢掉。
2. `ecx_inframe(idx)` 每次最多从网卡**非阻塞**地读 1 帧到 `tempinbuf`（`ecx_recvpkt`；linux 用 `MSG_DONTWAIT`，`:356`）：
   - EtherType 不是 0x88A4：返回 `EC_OTHERFRAME`（-2），帧丢弃；
   - 帧的 index 等于 idx：把**去掉 14 字节以太网头**后的 `txbuflength[idx]-14` 字节拷进 `rxbuf[idx]`，置 `COMPLETE`，返回 WKC；
   - index 是另一个处于 `TX` 状态的 idxf：拷进 `rxbuf[idxf]`，置 `RCVD`，留给它的所有者；
   - 其他情况：丢弃。
   - WKC 取的是最后一个数据报尾部的 2 字节：`rxbuf[l], rxbuf[l+1]`，其中 `l = elength & 0x0fff`。v2.0.1 的安全修复 `a1e924d` 加了 `l <= EC_BUFSIZE-2` 的边界检查（`linux/nicdrv.c:431`）。
3. 这套"按下标归位"的机制，正是**多个执行上下文共用一个网卡**的基础：A 读到了 B 的帧，会替 B 存进 B 的缓冲。
4. 拷贝长度用的是**发送长度**而不是接收长度（`:438,453`）。EtherCAT 从站不会改变帧长，所以正常帧没问题；畸形的短帧会让缓冲里留下旧字节。`port_bm/nicdrv.c:187-188` 额外检查了"接收长度 ≥ 发送长度"，这是 port 层的加固，上游没有。
5. 过程数据会把一个 idx 从发送（`send_processdata`）一直保持到接收（`receive_processdata`）。在 `ec_sample` 的"本周期末发送、下周期初接收"模式下，**这个缓冲会长期处于 `TX` 状态**，计算 `EC_MAXBUF` 时要算进去。

### 2.6 `oshw.h/.c`，以及 rtk 风格的驱动钩子

- 核心要求：`uint16 oshw_htons(uint16)`、`uint16 oshw_ntohs(uint16)`（以太网头是大端，`ec_main.c:276` 用到）；`ec_adaptert *oshw_find_adapters(void)`、`void oshw_free_adapters(ec_adaptert *)`（`ec_main.c:69,80`，裸机下返回 NULL 即可）。EtherCAT 负载是小端，由 `htoes/etohs` 等宏处理（`ec_type.h:531-565`），在小端机上是恒等变换。
- rtk 的 nicdrv 另外要求 3 个驱动钩子，由 BSP 实现，SOEM 树里没有实现（`oshw/rtk/oshw.h:23-25`，`grep` 只找到声明和调用 `nicdrv.c:95,263,299,325`）：
  - `int oshw_mac_init(const uint8_t *mac)`：成功返回 **0**（`nicdrv.c:95-97` 判断 `rVal != 0` 即失败）。传进来的是 `(uint8_t *)priMAC`。网卡必须**收广播**：返回帧的 DA 仍是 ff:ff:ff:ff:ff:ff，SA 的 bit1 被每个 ESC 置位，也就是"locally administered"（`research/esc_datasheet/sec1.txt:1848-1850`）。**不要按 SA 过滤，也不要让 MAC 自动插入或替换 SA。**
  - `int oshw_mac_send(const void *frame, size_t len)`：非阻塞；**必须把数据拷走**，因为 `txbuf[idx]` 会在重发时原样再用；MAC 负责补齐到 60 字节并加上 FCS。返回值核心并不检查（rtk 版）。
  - `int oshw_mac_recv(void *buf, size_t maxlen)`：非阻塞；拷出 1 帧并返回长度，没有帧时返回 0（`nicdrv.c:325-328` 用 `bytesrx > 0` 判断）。

### 2.7 `ec_options.h`

由 `include/soem/ec_options.h.in` 填充 31 个占位符生成，默认值见 `CMakeLists.txt:13-47`。CM 侧用脚本生成，`probe3.sh` 里的 `gen_options()` 会在留下未替换的 `@` 时报错。**同一个程序里，库、port、应用三方必须使用同一份 `ec_options.h`**，因为 `ecx_contextt` 的布局取决于它。

---

## 3. 现有 port 对比，以及最接近的模型（任务第 2 问）

### 3.1 对比

| port | 收发方式 | 锁 | 时间 | 状态 | 对 CM 的参考价值 |
|---|---|---|---|---|---|
| `linux` | `PF_PACKET` raw socket；`recv(MSG_DONTWAIT)` + `ppoll` 50 µs（`oshw/linux/nicdrv.c:147,356,516`）；设置 `IFF_PROMISC`（`:166`） | 3 个 pthread mutex，PRIO_INHERIT（`:128-132`） | `CLOCK_MONOTONIC`，ns 级（`osal/linux/osal.c:18,61,68`） | 维护中，安全修复最先落在这里 | **语义参考**：发送失败回退为 EMPTY（`:291-294`）；超时结构 |
| `win32` | WinPcap/Npcap | CriticalSection | QPC | 维护中 | 低 |
| **`rtk`** | **3 个钩子 `oshw_mac_init/send/recv`，拷贝式、非阻塞、轮询**；单网卡，冗余路径里是 `ASSERT(0)`（`oshw/rtk/nicdrv.c:297`） | rt-kernel 的 `mtx_t`（`nicdrv.h:82-84`） | `tick_get()` 换算成 **ms**（`osal/rtk/osal.c:13`）；`usleep` 用 `task_delay`（`:54-58`） | 维护中，v2.0.1 的 nicdrv 修复同样合入了（`git show --stat a1e924d`） | **最接近** |
| `contrib/erika` | x86 上的 Intel i210，轮询函数 `eth_send_packet/eth_receive_packet`（`contrib/oshw/erika/nicdrv.c:230,285`），没有锁 | 无 | TSC | **停在 v1 API**：`ec_timet.sec/.usec`、`osal_gettimeofday`（`contrib/osal/erika/osal.c:29-44`），`#include "ethercat.h"`，`extern int ec_slavecount`（`contrib/oshw/erika/oshw.c:14,82`），和 v2 的 `osal.h` 不兼容 | 只有思路上的参考 |
| `contrib/{intime,macosx,rtems,vxworks}` | OS 专用 | — | — | 不维护 | 无 |

### 3.2 为什么选 rtk 作模型

1. 它是唯一一个**不依赖 socket 的维护中 port**。nicdrv 和驱动之间只有 3 个拷贝式、非阻塞的函数，和 CM 上"driverlib Ethernet 加 DMA 描述符轮询"的形态一致。
2. 它本来就是单网卡；冗余路径永远不会进入（`redstate` 保持 `ECT_RED_NONE`）。
3. v2.0.1 的 nicdrv 安全修复（`a1e924d` "validate wkc offset"）在 linux、rtk、win32 三份 nicdrv 里同步修改，可见上游在**持续维护 rtk/nicdrv.c**。

rtk 不能照搬的部分，以及它自身的小毛病 [源码]：
- `osal/rtk/*` 依赖 rt-kernel（`kern/kern.h`、`task_spawn`、`mtx_create`），ms 级时间对 `EC_TIMEOUTRET` = 2000 µs 来说太粗，而且没有 `osal_monotonic_sleep`。**osal 必须自己写**，语义照 linux 版。
- `oshw/rtk/oshw.c:9` 为了 `htons` 包含了 `<lwip/inet.h>`；`nicdrv.c:34-35` 包含 `<kern/kern.h>`、`<drivers/ioctl.h>`。
- `ecx_setupnic` 把 3 个 mutex 创建了两遍（`nicdrv.c:91-93` 和 `:125-127`）；`ecx_outframe` 发送失败时**不会**把状态回退为 EMPTY（`:262-263`，linux 版会）；`ecx_waitinframe_red` 的 timer 是按值传递的（`:454`），这是旧签名，但不影响功能。

### 3.3 已验证：上游 rtk nicdrv 原样复用 [实测]

做法：`port_rtkshim/` 提供以下文件：
- `kern/kern.h`：`mtx_t`、`mtx_create/lock/unlock/destroy`、`ASSERT`，以及把 `close()` 定义为空宏
- `drivers/ioctl.h`：空文件
- `lwip/inet.h`：`htons/ntohs` 的字节交换宏
- `rtkshim.c`：实现 `mtx_*`，并把 `oshw_mac_*` 转接到板级函数

包含路径顺序为 `-Iport_rtkshim -ISOEM/oshw/rtk -ISOEM/include -ISOEM/osal -I<cfg> -Iport_bm`。

结果（`research/02_soem_probe/out4/`）：
- 上游 `oshw/rtk/nicdrv.c` 和 `oshw/rtk/oshw.c` **零修改**编译通过，没有新增 warning（`out4/diag.txt` 里只有核心原有的 4 条）。
- 与核心、`port_bm/osal.c` 一起**链接成功**（`out4/link_sdo.txt`：`rc=0`）。
- `ecx_contextt` = 31 824 B，比自写 nicdrv 多 72 B（上游布局多了 `rxsa[]`、`ec_stackT`、3 个 mutex 指针）。nicdrv 代码 1 636 B，比自写版多 772 B。最坏栈深 1 468 B，与自写版相同。

结论：**整个 nicdrv 可以不 fork**。CM 相关代码只剩 osal、3 个替身头文件，以及驱动钩子（`oshw_mac_*` 对接 `research/01_cm_emac_sketch/nic_cm_sketch.c` 的 `nic_init/nic_send/nic_poll_recv`）。如果以后确实需要上游 rtk nicdrv 没有的行为，比如零拷贝、发送失败回退、"接收长度 ≥ 发送长度"检查，再退回"自写 nicdrv"（`port_bm/nicdrv.c`，约 250 行，派生自 rtk），代价是每次升级都要手工比对上游 nicdrv 的改动（见第 10 节）。

---

## 4. 内存占用（任务第 3 问）

### 4.1 CM 实际可用的 RAM

依据 `device_support/f2838x/common/cmd/`：

| 区域 | 地址 / 长度 | 备注 |
|---|---|---|
| C1RAM | 0x1FFFC000，8 KB | `.stack`、`.ebss`、`.esysmem` 放这里（`2838x_FLASH_lnk_cm.cmd:20,51-54`） |
| C0RAM | 0x1FFFE000，8 KB | 放 `.TI.ramfunc`（`:21,64-72`） |
| S0RAM | 0x20000800，14 KB（前 2 KB 是 `BOOT_RSVD`） | `:23-24` |
| S1–S3RAM | 各 16 KB | `:25-27` |
| E0RAM | 0x20010000，16 KB | `:28`。默认 cmd 文件没有把任何段放进来 |
| **合计** | **约 94 KB** | 任务描述里"几百 KB"的说法不对 |
| Flash | 0x200000–0x27FFFF，512 KB | `:4-18` |

**注意：**
- 默认的 `2838x_FLASH_lnk_cm.cmd` 把 `.bss/.data` 只放进 **S3RAM（16 KB）**（`:55-56`），31.7 KB 的 `ecx_contextt` 放不下。
- 要么改用 `2838x_FLASH_combined_sxram_lnk_cm.cmd`，它把 S0–S3 合并成 `SxRAM`，长度 0xF7F8 = 63 480 B（`:30,58-59`）；要么用 `#pragma DATA_SECTION` 自己安排。
- EMAC DMA 能访问哪些 RAM，请看 01 号笔记（草稿 `nic_cm_sketch.c` 的假设是"S0..S3 或 E0，不能是 C0/C1"）。**这一点我没有独立验证。**

### 4.2 各配置下的结构尺寸 [实测 `out3/*/sizes.asm`，armcl，C11，`port_bm` 版 `ecx_portt`]

| 配置 | 主要选项 | `ecx_contextt` | 其中 `port` | `slavelist` | `grouplist` | `mbxpool` | esibuf + esimap | elist |
|---|---|---|---|---|---|---|---|---|
| default（CMake 默认） | SLAVE 200, GROUP 2, BUF 16, POOL 32, MBX 1486, IOSEG 64, ELIST 64, EEPDO 0x200 | **191 648** | 51 768 | 81 600 | 2 600 | 47 728 | 4 096 + 512 | 1 564 |
| **cm8**（推荐起步） | SLAVE 9, GROUP 1, BUF 4, POOL 4, MBX 1486, IOSEG 4, ELIST 16, EEPDO 0x40, EEPBITMAP 128 | **31 752** | 15 240 | 3 672 | 172 | 5 980 | 4 096 + 512 | 412 |
| **cm8_buf8**（B 阶段推荐） | 同 cm8，但 BUF 8, POOL 8 | **50 000** | 27 416 | 3 672 | 244 | 11 944 | 4 096 + 512 | 412 |
| cm8_min（激进） | BUF 3, POOL 3, **MBX 512**, IOSEG 2, ELIST 8, **EEPBITMAP 64**, NAME 16 | 21 552 | 12 200 | 3 456 | 148 | 1 568 | 2 048 + 256 | 220 |

上游 rtk 版 `ecx_portt`（第 3.3 节）在 cm8 下是 15 312 B，`ecx_contextt` 是 31 824 B [实测 `out4/sizes.asm`]。

### 4.3 每个选项的成本和约束（≤8 从站）

| 选项 | 每单位成本 | 约束（源码依据） | ≤8 从站建议 |
|---|---|---|---|
| `EC_MAXSLAVE` | 每个 `ec_slavet` 408 B（`EC_MAXNAME`=40、`EC_MAXSM`=8、`EC_MAXFMMU`=4 时），每组另加 2 B | **含第 0 号虚拟从站**：要求 `wkc < EC_MAXSLAVE`（`ec_config.c:76`），所以 8 个从站至少要 9 | **9** |
| `EC_MAXBUF` | 每个约 3 044 B（tx 和 rx 各 1518 B，加状态位）；`idxstack` 每个 10 B | ≥ 同时在途帧数（第 2.5 节，`nicdrv.c:236-247` 满了会默默复用）。`idxstack` 最多压 `EC_MAXBUF` 个（`ec_main.c:2458`）。帧 index 字节取值为 0..EC_MAXBUF-1，必须 ≤ 256 | A 阶段 **4**；B 阶段 **8** |
| `EC_BUFSIZE` | — | = `EC_MAXECATFRAME` 1518（`ec_type.h:52`）。邮箱和 LRW 帧可能接近满长度 | **不要缩** |
| `EC_MBXPOOLSIZE` × `EC_MAXMBX` | 每个 `EC_MAXMBX`+1+4 B（默认 1 491 B） | 每次阻塞 SDO 占 1 出 1 入。v2 的 cyclic 邮箱处理会给每个"in 邮箱满"的从站占 1 个，直到被取走（`ec_main.c:1384-1388`）。池耗尽时 v2.0.1 会返回错误（`cfb8110 fix(mbx): handle exhausted mailbox pool`） | A 阶段 4；B 阶段 8 |
| `EC_MAXMBX` | 见上一行 | **必须 ≥ 每个从站 SII 里写的邮箱长度，否则该从站的邮箱会被整个禁用**（`ec_config.c:349-358`，连 CoE 都用不了） | 保持 **1486**，除非所有从站的 SII 都已确认 |
| `EC_MAXEEPBITMAP`（`EC_MAXEEPBUF` = 它 ×32） | SII 缓存为 `EC_MAXEEPBUF` B，加位图 4×`EC_MAXEEPBITMAP` B | **地址 ≥ `EC_MAXEEPBUF` 的 SII 字节直接返回 0xFF**（`ec_main.c:575`、`ecx_siigetbyte`），也就是那部分 SII 类别根本看不见，不只是变慢。伺服的 SII 常超过 2 KB [推断] | 保持 **128**（4 KB） |
| `EC_MAXEEPDO` | 局部变量 `ec_eepromPDOt eepPDO` 位于 `ec_config.c:576`，**占栈**：0x200 时 3 094 B，0x40 时 406 B | 超出后停止读取（`ec_main.c:902`） | 0x40（若从站 PDO 条目多，就调大并相应加栈） |
| `EC_MAXGROUP` | 每组：0x40/4 段时 `ec_groupt` 172 B | — | 1 |
| `EC_MAXIOSEGMENTS` | 每段 4 B | 每段对应一个 LRW 帧，单帧最多 `EC_MAXLRWDATA` = 1486 B（`ec_type.h:59`） | 4 |
| `EC_MAXELIST` | 每项 24 B（`ec_errort`） | 错误环 | 16 |
| `EC_MAX_MAPT` | 每个线程 1 550 B（`SMcommtype` + `PDOassign` + `PDOdesc`） | **必须为 1**（第 2.3 节） | 1 |
| `EC_MAXODLIST` / `EC_MAXOELIST` | 只影响应用自己分配的 `ec_ODlistt`（默认 48 132 B）和 `ec_OElistt`（12 290 B） | 不在 context 里；只有 slaveinfo 那类"浏览 OD"功能才需要 | 64/64；不用就别分配 |
| `EC_MAXNAME` | 每个从站 41 B | — | 40 |
| `EC_MAXLEN_ADAPTERNAME` | 只用于 `ec_adaptert` | — | 8 |

**context 之外的 RAM：**
- **IOmap**：由应用分配。非重叠模式下大小 = Obytes + Ibytes + **每个带邮箱的从站 1 字节 mbxstatus**。v2 会自动把 SM1 状态通过一个 FMMU 映射进过程数据（`ec_config.c:1040-1075`），这还会影响期望 WKC（`:1072-1073`）。≤8 从站一般在几百字节量级；样例程序统一用 4096 B。
- **ENI**：`scripts/eniconv.py` 生成的是 `static`、**非 const** 的数组（`eniconv.py:131,153,177,192`），因此占 `.data`（RAM）并在 `.cinit` 里有一份初值。
- **EMAC 驱动**：描述符和 RX/TX 包缓冲另算，例如 8 RX + 4 TX × 1536 ≈ 18 KB，取决于 01 号笔记的设计 [推断]。
- **栈**：见第 4.4 节。

### 4.4 链接结果 [实测 `out3/*/*.map`、`*.stack.txt`]

C11，-O2，`--gen_func_subsections=on`，库为 `libc.a` → `rtsv7M4_T_le_eabi.lib`，4 KB 栈放在 C1RAM。

| 链接 | 代码 B | 只读 B | 读写 B（含 4 KB 栈） | SOEM+port 代码 | RTS 代码 | 最坏栈深 |
|---|---|---|---|---|---|---|
| cm8 base（类似 simple_ng：init/config/map/DC/OP 循环/恢复） | 31 213 | 306 | 37 929 | 23 176 | 7 633 | 1 444 |
| cm8 + `ecx_SDOread/write` | 31 305 | 306 | 37 933 | 23 176 | 7 633 | 1 468 |
| cm8 + SDO + `ec_print` 字符串 | 32 152 | **20 780** | 38 065 | 23 983 | 7 633 | 1 508 |
| cm8，`--opt_for_speed=0` | 31 113 | 306 | 37 933 | 22 984 | 7 633 | 1 468 |
| cm8_buf8 + SDO | 31 281 | 306 | **56 181** | 23 152 | 7 633 | 1 468 |
| cm8_min + SDO | 31 189 | 306 | 27 733 | 23 060 | 7 633 | 1 468 |
| 上游 rtk nicdrv（`out4`）+ SDO | 32 143 | 312 | 38 045 | 24 016 | 7 633 | 1 468 |
| default（任一变体） | — | — | **链接失败**：`.bss` 0x2f4ad > SxRAM 0xf7f8 | — | — | — |

读表要点：
- SDO 代码本来就会被链进来，因为 `ecx_config_init` 读 PDO 映射时要用 CoE。
- FoE、EoE、SoE、`ec_print` 没被引用时**不会**被链进来：base 变体的 module summary 里没有 `ec_eoe/ec_foe/ec_print`。
- RTS 的 7.6 KB 主要是 `_printfi.c` 4 835 B 加上软件 double 运算。来源是 `ec_config.c:403` 的 `snprintf`：SII 里没有名字时会拼一个名字。只要用 `ecx_config_init`，这部分就躲不开。用 `--printf_support=nofloat` 可能会小一些，**没有测**。
- 最坏栈深的路径是 `main → ecx_config_init → snprintf → __TI_printfi(632 B) → _pconv_f(544 B) → …`。这个数**不含**用户 hook（`PO2SOconfig`、`EOEhook`、`FOEhook` 是间接调用，分析器无法跟踪）和中断嵌套。帧最大的几个函数是：`ecx_readstate` 576 B（`ec_main.c:962-963` 的局部数组）、`ecx_map_sii` 448 B。建议栈至少 **4 KB**，C1RAM 一共 8 KB。

### 4.5 RAM 布局建议 [推断]

- **SxRAM（63 KB）**：放 `ecx_contextt`（cm8 是 31.8 KB，buf8 是 50 KB）、IOmap、应用数据。
- **E0RAM（16 KB）**：放 EMAC 描述符和包缓冲（前提是 DMA 能访问，见 01 号笔记）。
- **C1（8 KB）**：栈 4 KB 加 `.ebss`。
- **C0（8 KB）**：放 ramfunc。

cm8_buf8 加 IOmap 之后 SxRAM 还剩约 12 KB，比较紧，但放得下。

---

## 5. TI armcl 20.2.7 的可移植性（任务第 4 问）

| 主题 | 结论 | 证据 |
|---|---|---|
| **默认语言标准** | **C89**（`__STDC_VERSION__` = 0x30AF1 = 199409L）。C2000Ware 的 CM Ethernet 工程不传 `--c99/--c11`（`driverlib/f2838x/examples/cm/ethernet/CCS/*.projectspec:11-12`） | [实测] `out3/lang_check/default/stdc_default.asm` |
| C89 | `ec_main.c:290`（`for (int lp...)`）和 `:359`（`for (int item...)`）报错 #20/#29；其他文件能过 | [实测] `out3/lang_check/log.txt` |
| **`--c99` / `--c11`（relaxed，默认）** | **0 error**。全部 9 个核心文件只有 4 条 warning：`ec_base.c:81,134` #190-D（`uint8` 传给 `ec_cmdtype` 枚举参数），`ec_eoe.c:55`、`ec_foe.c:63` #515-D（`void *` 赋给函数指针 `EOEhook/FOEhook`）。都是无害的 | [实测] `out3/*/diag.txt`，5 套配置共 17 个文件全部 `rc=0` |
| `--c99 --strict_ansi` | 失败：**匿名 struct/union** 是 C11 特性（`ec_type.h:494-507` 的 `ec_errort`、`ec_eoe.h:166-170`、`ec_soe.h:52-57`），由此连带出 `EC_STATIC_ASSERT` 的负数组错误（`ec_eoe.h:178`、`ec_coe.c:38`） | [实测] |
| `--c11 --strict_ansi` | 失败：`ec_eoe.c:55`、`ec_foe.c:63` 的 #515 变成了 error | [实测]（`out3/lang_check` 和上一轮 `out2/lang_c11strict_ansi` 一致） |
| **结论** | SOEM 文件用 **`--c11`**（或 `--c99`），保持 relaxed，**不要**加 `--strict_ansi` | — |
| 打包结构体 | `__attribute__((__packed__))` 可用，尺寸正确；C11 下 `EC_STATIC_ASSERT` 走 `_Static_assert`（`ec_type.h:322-331`），全部通过 | [实测] |
| 非对齐访问 | 对 `-mv7M4`，armcl 实际默认是 `--unaligned_access=on`：没传选项时 `.compiler_opts` 里就是 on（`out3/cm8_O2/sizes.asm`）。`--help` 里写的泛默认值是 off，那是对所有架构而言的。Cortex-M4 允许非对齐的 LDR/LDRH/STR/STRH，但不允许 LDRD/STRD/LDM。核心里显式的宽指针转换只有两处：`ecx_esidump` 的 `*(uint64 *)p16 = edat`（`ec_main.c:1955-1968`，只在 eepromtool 里用，要求缓冲 4 字节对齐；注意它还会多写 4 字节）；`ec_soe.c:174,305` 的 `*(uint16 *)mp`（可能是奇地址，CCR.UNALIGN_TRP=0 时没问题） | [实测 + 源码] |
| GNU 扩展 | `get_unaligned` 用了语句表达式加 `__typeof__`（`ec_type.h:528-529`），但 v2.0.1 里**没有任何地方使用它**（`grep`） | [源码] |
| 可变参数宏 | `EC_PRINT(...)` 是 C99 写法，可用 | [源码] |
| 头文件 | 核心只依赖 `<string.h>`、`<stdio.h>`、`<stdint.h>`、`<stddef.h>`。**没有 `<sys/time.h>`**；它只出现在 linux/rtk 的 `osal_defs.h`（`osal/rtk/osal_defs.h:14`）里，而 armcl 根本没有这个头 | [源码 + 实测] |
| printf | 核心里 `ec_config.c:403` 有 `snprintf`，无论如何都会被链入。`ec_print.c` 用 `%f`（`:312`）并依赖一个**静态的** `estring` 缓冲，不可重入。默认 `--printf_support=full` | [源码 + 实测] |
| stdbool | 没用；`boolean` 是 `uint8_t`（`osal.h:25`） | [源码] |
| 枚举大小 | armcl 默认 `--enum_type=packed`，实测 `sizeof(ec_err_type)` = 1。同一工具链内没问题，**不要把 armcl 和 tiarmclang 的目标文件混着链接** | [实测] `armcl --help`、`sizes.asm` |
| 浮点 | `--float_support=none`。核心只有 `ec_print.c:312` 用 double，DC 运算全是 `int64`；样例 `ec_sample.c` 的 PI 控制用 float，会走软件浮点 | [源码] |
| 优化 | -O2 与 `--opt_for_speed=0` 的代码量只差约 200 B（见第 4.4 节表） | [实测] |

---

## 6. v2 相对 1.4 的 API 变化（任务第 5 问）

| 变化 | 提交（`git show`） | 对样例和移植的影响 |
|---|---|---|
| **删除 legacy `ec_*` 全局 API**，只保留带显式 context 的 `ecx_*` | `195a3c9 Remove legacy API` | 网上大量 1.x 教程和移植里的 `ec_init()`、`ec_config_init(FALSE)`、`ec_slave[]`、`ec_slavecount`、`ec_send_processdata()` 等都不能用了，统一改成 `ecx_init(&ctx, ...)`、`ctx.slavelist[]`、`ctx.slavecount` |
| 目录重构：`soem/ethercat*.c` 改为 `src/ec_*.c`，`ethercat.h` 改为 `soem/soem.h` | `78b757b`、`9582886` | 包含路径和文件名都变了 |
| **`ecx_contextt` 内联化**：1.4 的 context 里放的是指针（`ecx_portt *port`、`ec_slavet *slavelist` 等，`v1.4.0:soem/ethercatmain.h:384-389`），v2 直接内含全部数组（`ec_main.h:510-574`） | `5827f10 Inline ecx_contextt` | 应用只需一个 `static ecx_contextt ctx;`，但它是一个由 `ec_options.h` 决定大小的大块对象，**绝不能放在栈上**（`simple_ng.c` 把它放在 `main` 的局部 `Fieldbus` 里，CM 上必须改成 static） |
| `ecx_config_init(context)` 去掉了 `usetable` 参数 | `3377d1d` | — |
| 重叠/对齐模式改为 context 字段 `overlappedMode`、`packedMode`（`ec_main.h:567-573`）；删除了 `ecx_config_overlap_map_group`、`ecx_config_map_group_aligned`、`ecx_send_overlap_processdata*` | `3188367` | `overlappedMode` 注释写着 "Use this mode for TI ESC:s"，指的是 PRU-ICSS 实现的 ESC。F2838x 用的是片上 Beckhoff ESC IP，是否需要这个模式要实测 [推断] |
| `ec_options.h` 由 CMake 生成 | `7b71cf8` | CM 侧要自己生成（第 2.7 节） |
| 时间改为 `ec_timet` 带 `tv_sec/tv_nsec`（ns），新增 `osal_get_monotonic_time`、`osal_monotonic_sleep` | `7c2da72` | 1.x 的 port（`sec/usec`、`osal_gettimeofday`）全部不兼容 |
| `PACKED` 改名 `OSAL_PACKED` | `ed3ce75` | — |
| **新邮箱机制**：邮箱池（`ecx_getmbx/dropmbx`）、每组发送队列、cyclic 邮箱处理 `ecx_mbxhandler()`、SM1 状态映射进过程数据、Robust Mailbox Protocol、`ecx_slavembxcyclic()`、`ecx_mbxreceive` 归还池缓冲 | `6833022 Improved mailbox handling` | 1.4 的 SDO 函数在**栈上**放两个 `ec_mbxbuft`（各 1 487 B，`v1.4.0:soem/ethercatcoe.c:129`），v2 改用池，所以栈小了。代价是多了 mutex 需求，而且 IOmap 和 WKC 多出 mbxstatus 那部分 |
| ENI 支持：`context->ENI`、`scripts/eniconv.py`、`ecx_mbxENIinitcmds` | `2eec217` | 可以用 ENI 生成的 C 文件来固定 PDO 配置 |
| 许可从 GPLv2 + 链接例外改为 GPLv3/商业 | `29a4f00` | 见第 8 节 |
| 不维护的 port 移进 contrib | `5d87e8d` | 见第 3 节 |
| v2.0.1 的修复（44 个提交）：WKC 偏移校验（nicdrv）、邮箱长度校验、SII 缓存越界、FMMU 数组越界等 | 例：`a1e924d`、`aade08e`、`93062cc`、`5b7c18f` | **其中 nicdrv 的修复落在 `oshw/*/nicdrv.c`**：如果自写 nicdrv，就得自己跟进（第 10 节） |

rt-labs 的发布文章也概括了这些变化：删除 legacy API、模式改为 context 设置、头文件改为 `soem/soem.h`、新增 cyclic 邮箱 API、新增 ENI 解析，以及不能构建测试的 port 移进 contrib 并标为 "not actively maintained" [网页]。

对样例的改造：
- **`simple_ng`**：没有线程，最适合作 A 阶段模板。需要改的地方：context 改为 static；`map[4096]` 按实际大小改；printf 换成 UART 或删掉；去掉 `ec_find_adapters` 分支。
- **`ec_sample`**：3 个线程加 `osal_monotonic_sleep` 加 `PRId64`，要改写成"定时器 ISR + 主循环"，即 B 阶段。
- **`slaveinfo`**：默认 `static ec_ODlistt` 就有 48 KB，先不移植。
- **`eepromtool`、`firm_update`**：依赖 `fopen`，不移植。

---

## 7. 线程假设，以及单线程下怎么满足（任务第 6 问）

### 7.1 SOEM 里的锁和共享状态 [源码]

| 共享对象 | 保护方式 | 谁会并发访问它 |
|---|---|---|
| `ecx_getindex` 的 `lastidx/rxbufstat` | `getindex_mutex`（`linux/nicdrv.c:228,252`） | 所有发帧的上下文 |
| `ecx_inframe` 的 `tempinbuf` 和下标归位 | `rx_mutex`（`:409,466`）；先无锁检查 RCVD，进锁后再查一次 | 所有收帧的上下文 |
| 冗余口的 `txbuf2` | `tx_mutex`（`:317,331`） | 只在冗余模式下 |
| 邮箱池 | `mbxpool.mbxmutex`（`ec_main.c:310-319,335-339`） | SDO 调用方，以及 `ecx_mbxhandler` |
| 每组邮箱发送队列 | `mbxtxqueue.mbxmutex`（`ec_main.c:401-548`） | 同上 |
| 错误环 `elist` | **无锁**（`ec_main.c:88-106`） | 任何上下文（小竞态） |
| `idxstack`（过程数据） | 无锁 | 设计上只有过程数据线程使用 |
| `ec_print` 的静态 `estring` | 无锁 | 不可重入 |
| `ecx_mapt[]`（映射线程） | — | 只在 `EC_MAX_MAPT > 1` 时 |

v2 的预期架构就是 `samples/ec_sample/ec_sample.c`：
- RT 线程（`:61-100`）：`receive_processdata` → DC 同步 → `ecx_mbxhandler(&ctx, 0, 4)` → `send_processdata`，用 `osal_monotonic_sleep` 定周期；
- 检查线程（`:103-182`）：每 10 ms 一次，负责 ACK、重新配置、恢复；
- 主线程（`:257-292`）：在 OP 状态下**从别的线程**做 `ecx_SDOread`。

当从站处于 cyclic 邮箱模式（`ECT_MBXH_CYCLIC`）时，`ecx_mbxsend` 只把请求入队，然后**忙等别的线程**完成它（`ec_main.c:1601-1633`）；`ecx_mbxreceive` 也是等 `coembxinfull` 被别人置位（`:1678-1716`）。**单线程下这会一直等到超时。**

### 7.2 超时常量（默认值见 `CMakeLists.txt:36-43`）

| 常量 | 默认 | 用途 |
|---|---|---|
| `EC_TIMEOUTRET` | 2 000 µs | 单帧往返的等待时间：`srconfirm` 每次尝试的上限（`linux/nicdrv.c:624-632`），以及邮箱处理里的 FPRD/FPWR（`ec_main.c:1318,1326,1346,1535`） |
| `EC_TIMEOUTRET3` | 3 × RET | 关键写操作，最多 3 次尝试（例：`ec_config.c:199`） |
| `EC_TIMEOUTSAFE` | 20 ms | 广播计数从站（`ec_config.c:72`） |
| `EC_TIMEOUTEEP` | 20 ms | SII 读写 |
| `EC_TIMEOUTTXM` / `EC_TIMEOUTRXM` | 20 ms / **700 ms** | 邮箱发 / 收 |
| `EC_TIMEOUTSTATE` | 2 s | 状态切换（`ec_main.c:1103-1140`，每 1 ms 轮询一次） |
| `EC_LOCALDELAY` | 200 µs（写死在 `ec_main.c:22`） | 邮箱轮询的间隔 |

`EC_TIMEOUTRET` 该取多少：100 Mbit/s 下一帧 1518 B 在线路上约 123 µs，加上 ≤8 个 ESC 每个约 1 µs 级的转发延迟，再加两侧 PHY 和 DMA 延迟，正常往返应在 0.2 ms 以内 [推断]。B 阶段 `ecx_mbxhandler` 跑在 ISR 里，一旦丢帧会阻塞到 `EC_TIMEOUTRET`；1 kHz 周期下 2 ms 必然超时，所以**把 `EC_TIMEOUTRET` 降到约 500 µs**（`EC_TIMEOUTRET3` 跟着变）。A 阶段可以先保持默认。

### 7.3 裸机方案

**A 阶段（bring-up，和 LubanCat 对帧）：单上下文**
- 所有 SOEM 调用都在主循环里；osal mutex 和 rtk `mtx_*` 都是空操作；`EC_MAX_MAPT` = 1；**不调用** `ecx_slavembxcyclic`。
- 流程按 `simple_ng`：`ecx_init` → `ecx_config_init` → `ecx_config_map_group` → `ecx_configdc` → `statecheck(SAFE_OP)` → 写 OP。
- 周期部分：用 CPUTimer 的标志位定节拍，每拍做 `send` 和 `receive`（小超时），周期性检查状态。
- 限制：**OP 状态下的任何阻塞调用都会停住周期**，最长可达 `EC_TIMEOUTRXM` = 700 ms，SM 看门狗（常见 100 ms）会让从站掉回 SAFEOP+ERR [推断]。所以 SDO 都放在 PREOP/SAFEOP 阶段做完。

**B 阶段（OP 下也要 SDO 或诊断）：定时器 ISR + 主循环，对应 ec_sample 的 3 线程**
- **ISR**（例如 1 kHz CPUTimer）按 `ec_sample` 的模式：先 `wkc = ecx_receive_processdata(&ctx, 小超时)`，因为上周期末发出的帧早已回来；然后 `ecx_mbxhandler(&ctx, 0, 1..2)`；然后应用逻辑；最后 `ecx_send_processdata(&ctx)`。
- **主循环**：负责 bring-up、检查和恢复（即 `ecatcheck`），以及 SDO，并对需要的从站调用 `ecx_slavembxcyclic`。
- **"mutex"的实现**：`osal_mutex_lock/unlock` 和 rtk 的 `mtx_lock/unlock` 在线程模式下改为"把 BASEPRI 抬高到能屏蔽该 ISR，带嵌套计数"；在 handler 模式（IPSR ≠ 0）下什么也不做。这样成立的理由：
  - 主循环持锁的时间都很短：一次 `ecx_inframe` 的拷贝（约 1.5 KB `memcpy`），或一次队列操作；
  - ISR 从不等主循环；
  - 主循环在 `srconfirm` 里忙等期间**不持锁**，只在每次 `ecx_inframe` 内部持锁，所以 ISR 能照常插进来；
  - 双方读到对方的帧，都靠第 2.5 节的下标归位机制处理。
  - 以上是 [推断]，需要在硬件上验证 ISR 的抖动。
- `EC_MAXBUF` 至少要覆盖：过程数据帧（长期占 1 个）+ `mbxhandler`（1 个）+ 主循环（1 个）+ 余量，所以取 **8**。`EC_MBXPOOLSIZE` 也取 8，即第 4.2 节的 cm8_buf8。
- **DC**：按 SOEM 作者在 issue #857 的建议，"Rearm with the cycle time + toff"，用 PI 调整定时器的重装值，跟踪参考时钟（`ec_sample.c:46-58` 的 `ec_sync`）[网页]。后面可以考虑用 EMAC 的 PTP 时间戳做更精确的发送时刻测量（见 03 号笔记）。

### 7.4 和 LubanCat 对帧时要注意的地方 [推断]

- 帧里的 datagram **index** 字节 = SOEM 缓冲下标，取值随 `EC_MAXBUF` 循环。LubanCat 上的 SOEM 应当用**同一组选项**构建（`cmake -DEC_MAXBUF=4 -DEC_MAXSLAVE=9 ...`，都是 CMake 缓存变量，不用改源码），这样帧才能逐字节对上。
- `EC_MAXMBX` 和 `EC_MAXEEPBITMAP` 会影响"是否禁用邮箱"和"SII 读取次数"，两边必须一致。源 MAC 都是默认的 `01:01:01:01:01:01`。
- v2 会在 LRW 帧里附带 mbxstatus 字节，IgH 不会这样做，所以只能 SOEM 对 SOEM 比较。

---

## 8. 许可（任务第 7 问）

| 事实 | 证据 |
|---|---|
| v2.x 双授权："This software is dual-licensed."，可选 GPL version 3 或商业许可；"If you intend to use this stack in a commercial product, you likely need to buy a license." | [源码] `LICENSE.md:9-25` |
| SPDX 写的是 `GPL-3.0-only OR LicenseRef-scancode-commercial-license`，即**仅限 GPLv3，不含"或更高版本"** | [源码] `soem.spdx:17` |
| 每个源文件头都写着 "dual-licensed under GPLv3 and a commercial license" | [源码] 例：`src/ec_main.c:1-5` |
| 贡献代码需要签 CLA | [源码] `README.md:26-29` |
| rt-labs 产品页：免费版 "not intended for production use"；"From €490 / year and a €3 000 sign-up fee"；另外单独收部署许可费 | [网页] |
| v1.4.0 是 GPLv2 加链接例外，并附有"需要从 Beckhoff 取得 EtherCAT Master License"的条款 | [实测] `git show v1.4.0:LICENSE` |
| ETG FAQ（2008 版）："The license for implementing an EtherCAT master is free of charge"，"Master Licenses are free of royalties" | [网页/本地] `research/04_work/etg_faq.txt:111,122` |
| GPLv3 §2："You may make, run and propagate covered works that you do not convey, without conditions" | [网页] gnu.org |

对出货固件的含义 [推断，不构成法律意见]：
1. **只在内部研发、不对外分发**：GPLv3 不附加任何条件。
2. **随产品分发 CM 固件（目标码）**：SOEM 静态链接进 CM 固件后，**整个 CM 程序**都构成 GPLv3 覆盖的作品。需要向接收者提供 Corresponding Source，包括我们的 port、应用代码和构建脚本，并允许其修改和再分发。
   - C2000Ware driverlib 的许可（TI 的 BSD 式许可）与 GPL 兼容 [推断，未逐项核对]。
   - TI 编译器 RTS 库能否算 GPLv3 定义的 "System Libraries"，需要法务确认。
3. 如果产品属于 GPLv3 定义的 "User Product"（消费品，或用于住宅的产品），还要提供 Installation Information，这会和 DCSM 安全锁或安全启动冲突。工业设备一般不算 User Product，但需要确认。
4. CPU1、CPU2 上的私有固件是独立的可执行程序，彼此通过 IPC 和共享 RAM 通信。它们是否会和 CM 上的 GPLv3 固件构成"组合作品"，在法律上并不确定。
5. 商用时现实的选择：买 rt-labs 商业许可（代码与学习路线相同，迁移成本最低）；或者换许可更宽松的栈（03 号笔记：CherryECAT 是 Apache-2.0）。**不建议为了规避 GPLv3 而退回 1.4.0**：它停更于 2019 年，也没有 v2.0.1 的安全修复。
6. "移植层与上游分离"（第 10 节）并不能改变整个固件的 GPL 属性：派生自 rtk 的 nicdrv 是 GPLv3/商业作品；只有我们原创的 shim 和驱动文件可以单独标注许可，但它们和 SOEM 链接在一起分发时仍受 GPLv3 约束。

---

## 9. 社区移植和可借鉴的经验（任务第 8 问）

| 移植 | 平台和形态 | SOEM 版本和结构 | 要点 | 来源 |
|---|---|---|---|---|
| NXP MCUXpresso SDK `soem_gpio_pulse`（bm） | i.MX RT1050/1060/1064/1170/1020/1040/1160/1152，**裸机**，ENET（"ec_init on enet0 succeeded"） | 页面没写版本 | **主流 MCU 厂商官方提供的裸机单网卡 SOEM 示例** | [网页] mcuxpresso.nxp.com |
| NXP `soem_gpio_pulse_netc`（bm）、`soem_servo_motor(_rt1180)` | i.MX RT1180、FRDM-RT1186、i.MX943，NETC，裸机 | 页面没写 | 示例：EK1100 + EL2008 + EL1018，输出 200 µs 脉冲 | [网页] |
| Espressif `espressif/soem` 0.1.0 | ESP32-P4 内部 EMAC，ESP-IDF ≥ 6.0（FreeRTOS） | **基于 v2.0.0**；"adapted OSAL/OSHW files"；包装层 `esp_soem.c/.h` 是 Apache-2.0，SOEM 部分仍是 GPLv3/商业 | 只验证过一个数字 IO 从站加 LRW；多从站、自动 PDO、CoE/FoE/EoE/SoE、DC、ENI 都"未验证"；`EC_MAX_MAPT` 固定为 1；建议 tick 1000 Hz；默认 context 约 124 KB 放在堆上；`ec_ODlistt`（约 48 KB）不能做局部变量 | [网页] components.espressif.com |
| D-Robotics RDK S100/S600 MCU 侧 | FreeRTOS，厂商 `Eth_*` 驱动 | v2 风格 API（`ecx_mbxhandler`、`osal_monotonic_sleep`）；`ec_options` 用的是 CMake 默认值 | 任务结构照搬 `ec_sample`：ECAT_RT 用最高优先级，check 每 10 ms；"SDO not real-time safe"，所以不放进 RT 线程；建立映射时需要大栈 | [网页] d-robotics.github.io |
| `lipoyang/SOEM4Mbed`、`SOEM4Arduino` | STM32F767、F446+W5500、LPC1768、RX65N、ESP32+W5500 等 | **1.x，整体复制后修改**；mutex 宏被注释掉；底层是很薄的 `hal_ethernet_open/close/send/recv/recv_rel`（零拷贝接收后显式释放） | `EC_MAXBUF`=2、`EC_MAXSLAVE`=64、`EC_MAXODLIST`=64；"just for educational or experimental purposes"；Arduino 版已标注 Unmaintained；Mbed 版最后一次推送是 2021-06 | [网页] `gh api` |
| `egerobotics/SOEM_STM32F4` | STM32F407 + DP83848，裸机 | **1.x 整体复制**；直接轮询 DMA RX 描述符的 OWN 位（`nicdrv_stm32.c:196-230`）；TIM2 作 32 位 µs 时间基准 | **反面教训**：时间基准直接取 32 位 µs 计数器（`osal_stm32.c:8-20`），约 71.6 min 回绕一次，回绕后超时判断会出错 [推断]；仓库创建于 2026-03，5 star | [网页] `gh api` |
| `float-dr-eam/Porting-SOEM-on-STM32h743` | STM32H743 HAL ETH | 1.x 的 `soem/ethercat*.c` 被复制进仓库，而仓库自称 Apache-2.0 | **许可风险的反例** | [网页] `gh api` |
| SOEM issue #956 | NXP MCU，裸机 | — | 有人在裸机上跑通了 SOEM；FoE 的最小传输单位是一个邮箱，两次邮箱传输之间可以隔任意时间，所以可以做成非阻塞的分块传输（作者回复） | [网页] |
| SOEM issue #857 | STM32F7，裸机 DC | — | 作者回复："adapt the OSAL and OSHW … Making a network driver is most of the work"；DC 用硬件定时器加 PI 调整 toff；µs 级分辨率就够了 | [网页] |
| SOEM issue #739 | — | — | 作者："run SOEM on a cortex-m4 single core board at 144mHz, where it achieved 25kHz" | [网页] |
| RT-Thread | — | 没找到官方软件包；只有一篇 CSDN 文章，把 SOEM 1.4.0 移植到 RT-Thread 4.1.0（NUC980），写了 osal.c、oshw.c、nicdrv.c、net_hook.c | — | [网页，搜索摘要] |
| Zephyr | — | 没找到 SOEM port；搜索摘要提到 Zephyr 的 packet socket 在 2021 年加入了 EtherCAT 协议支持（NXP 的提交） | — | [网页，搜索摘要] |
| TI C2000 / Sitara | — | **没找到 F2838x 的 SOEM 移植**；TI 在 E2E 上的回答是 F28388D 只做从站，没有主站示例，建议找 Acontis 等第三方 | — | [网页，E2E 搜索摘要] |

经验总结：
1. **网卡驱动是主要工作量**（作者原话）；osal 只有约 100 行。
2. **大多数社区移植是把 1.x 整个复制进来再改**，结果停留在旧 API，也拿不到 v2.0.1 的安全修复。Espressif 是包装层加改过的 OSAL/OSHW；而本次验证的"上游 rtk nicdrv 原样加 shim"做得更彻底：上游部分零 fork。
3. 时间基准必须是**不会回绕的 64 位**，分辨率达到 µs 级。用 tick（1 ms）实现的 osal 会把 200 µs 的等待拉长到 1 ms 以上（Espressif 的提示；rtk 的 ms 分辨率也有同样问题）。
4. 内存：按从站数缩减选项；context 和 ODlist 绝不能放在栈上。
5. 周期部分和非周期部分要分开：SDO 不放进实时路径（D-Robotics、Espressif 都这么说）。v2 的 cyclic 邮箱是官方提供的分离手段。
6. 把验证范围写清楚。Espressif 只验证了一个 IO 从站，本项目应列出测试矩阵：多从站、CoE、DC、掉线恢复。
7. **接线**：ESC 数据手册明确写了 master 与第一个从站之间不能接非管理型交换机，ESC 接到办公网会造成广播风暴（`research/esc_datasheet/sec1.txt:1831-1837`）。所以 CM 主站将来测试时，Ethernet 口必须**直连**从站链，**不能**接家里的 LAN（这只是对后续测试的提醒，本次没有测试）。

---

## 10. 按用户要求：移植层与上游分离，便于以后跟上游

建议的目录结构（`cm/` 目前是空的；01 号草稿提到的 `cm/soem_port/` 与此一致）：

```
E:\C2000\ecat_master\
  third_party\SOEM\                ← 上游 git 检出，钉在 v2.0.1。只读，不改，不在里面放任何文件
  cm\soem_port\                    ← CM 专用的全部代码（只包含我们自己的文件）
     UPSTREAM.md                   ← 钉住的 tag/commit、使用了哪些上游文件、升级步骤（见下）
     config\soem\ec_options.h      ← 由上游 ec_options.h.in 用脚本生成并提交；脚本在有未替换的 @ 时报错
     config\gen_ec_options.sh      ← 选项值集中放在这里（cm8 / cm8_buf8）；LubanCat 侧用同一组值传 -D
     include\osal_defs.h           ← ec_timet（int32 秒+纳秒）、OSAL_PACKED、EC_PRINT、osal_mutext
     include\kern\kern.h           ← rtk 替身：mtx_t / mtx_* / ASSERT / close（约 20 行）
     include\drivers\ioctl.h       ← 空文件
     include\lwip\inet.h           ← htons/ntohs（约 10 行）
     src\osal_cm.c                 ← 15 个 osal 函数：CPUTimer 64 位 µs、忙等、BASEPRI "mutex"
     src\rtkshim_cm.c              ← mtx_* 和 oshw_mac_init/send/recv，转接到 01 号的 nic_*（EMAC）
     src\nic_cm.c                  ← EMAC/PHY 驱动（01 号笔记的工作）
     build\build_soem_cm.sh        ← 直接调用 armcl --c11 编译上游文件和 port 文件，生成 soem_cm.lib
  cm\app\...                       ← 应用（A 阶段从 simple_ng 改写，B 阶段从 ec_sample 改写），只用公开的 ecx_* API
```

编译时使用的上游文件（全部按路径引用，不复制）：
- `src/ec_*.c`（9 个）
- `oshw/rtk/nicdrv.c`、`oshw/rtk/oshw.c`
- 头文件目录 `include/`、`osal/`、`oshw/rtk/`

**不用**的部分：`osal/rtk`、`osal/linux`、`osal/win32`、`contrib/`、SOEM 的 CMake、样例程序（样例只作参考，需要时复制改写后放进 `cm/app`）。

包含路径顺序必须是：`-Icm/soem_port/include -Icm/soem_port/config -ISOEM/oshw/rtk -ISOEM/include -ISOEM/osal`。**不要**加 `SOEM/osal/rtk`，那里有一个依赖 rt-kernel 的 `osal_defs.h`。`probe4_rtkshim.sh` 用的就是这个顺序 [实测]。

升级流程（写进 `UPSTREAM.md`）：
1. `git -C third_party/SOEM fetch --tags`，然后检出新 tag。
2. 查看接口相关的差异：`git -C third_party/SOEM diff v2.0.1..<new> -- osal/osal.h include/soem/ec_options.h.in include/soem/soem.h oshw/rtk oshw/linux/nicdrv.c src/ec_base.c CMakeLists.txt`
   - `osal.h`：有没有新增必须实现的 osal 函数；
   - `ec_options.h.in`：有没有新增占位符；生成脚本遇到未替换的 `@` 会报错；
   - `oshw/rtk`：里面有没有新的 rt-kernel 符号要补进替身头文件；
   - `ecx_portt` 的字段用法有没有变化。
3. 重新生成 `ec_options.h`，用 armcl 重建，再跑一遍 `probe3/4` 风格的尺寸检查。
4. 在 LubanCat 上用同一 tag、同一组选项构建 SOEM，重做 veth 对帧回归。
5. 只有当上游 rtk nicdrv 无法满足需求时，才改用自写的 nicdrv（以 `port_bm/nicdrv.c` 为起点）。这种情况下在 `UPSTREAM.md` 里记下它是以哪个上游文件、哪个 commit 为基础派生的，并在每次升级时比对 `oshw/rtk/nicdrv.c` 和 `oshw/linux/nicdrv.c` 的差异（v2.0.1 的 `a1e924d` 就是这样一个必须手工跟进的修复）。
6. 如果确实需要改上游代码，只以 `patches/*.patch` 的形式保存，构建时打到**副本**上，永远不改 `third_party/SOEM`。目前的结论是**不需要任何 patch**。

---

## 11. 移植清单

**准备（不碰硬件）**
- [ ] 建 `cm/soem_port/`，按第 10 节布局；`third_party/SOEM` 钉在 `v2.0.1`（`49fc349`），只读。
- [ ] 写 `gen_ec_options.sh`，生成 cm8（A 阶段）和 cm8_buf8（B 阶段，`EC_TIMEOUTRET` = 500）两套选项；未替换的 `@` 要报错。
- [ ] `osal_defs.h`：先包含 `<stdint.h>`；`ec_timet` = `{int32_t tv_sec; int32_t tv_nsec;}`；`OSAL_PACKED` 用 `__attribute__((__packed__))`；`EC_PRINT` 默认为空；线程宏定义为 `void *`/`void`；`osal_mutext` 定义为 `uint8_t`。
- [ ] `osal_cm.c`：15 个函数。CPUTimer 扩展成 64 位 µs、不回绕；`osal_current_time` 返回"上电时间 + 946 684 800 s"；sleep 用忙等加 idle hook；malloc/free/thread 写成桩函数（线程创建返回 0）；mutex 在 A 阶段为空操作并返回非 NULL，B 阶段用 BASEPRI 屏蔽周期 ISR（带嵌套计数，handler 模式下不操作）。
- [ ] 3 个替身头文件和 `rtkshim_cm.c`：`mtx_*` 的语义与 osal mutex 相同；`oshw_mac_init` 成功返回 0；`oshw_mac_send` 拷贝发送、非阻塞；`oshw_mac_recv` 非阻塞、一次 1 帧、无帧返回 0。
- [ ] `build_soem_cm.sh`：`armcl -mv7M4 -me --float_support=none --c11 -O2 --gen_func_subsections=on --gen_data_subsections=on`；**不加 `--strict_ansi`**；按第 10 节的包含路径顺序。可以选择用 `--diag_suppress=190,515` 压掉 4 条已知 warning。
- [ ] 链接命令文件以 `2838x_FLASH_combined_sxram_lnk_cm.cmd` 为基础，`ecx_contextt` 和 IOmap 放 SxRAM，栈 ≥ 4 KB 放 C1，EMAC 缓冲放 E0 或 S RAM（按 01 号笔记）；`--heap_size=0` 即可（核心不用堆）；库用 `libc.a`。
- [ ] 应用 A：从 `simple_ng` 改写；`static ecx_contextt ctx;`；IOmap 按 Obytes + Ibytes + 邮箱从站数 + 余量分配；printf 走 UART 或者去掉。
- [ ] 用 armcl 编译、链接通过；核对 map 文件里的 `.bss`，以及调用图得出的栈深。

**EMAC/PHY（与 01 号笔记衔接）**
- [ ] `Ethernet_configureMDIO` 显式设置分频（clock audit 指出，默认分频在 125 MHz 下 MDC 约 31 MHz，见 `E:\C2000\docs\clock_audit_f2838x_c2000ware_26.02.json`）。
- [ ] 收广播、不按 SA 过滤、禁止 MAC 插入或替换 SA；软件里丢弃非 0x88A4 的帧，以减少 `EC_OTHERFRAME` 轮询；RX 描述符用轮询方式处理；RX 缓冲 ≥ 1518 B。
- [ ] 接线：J4/J5（以板子丝印为准，03 号笔记指出 SPRUIL8B 里 RJ45 是 J5）**直连**从站，不经过家用 LAN 或交换机。

**对帧和联调（需要用户安排硬件和网络）**
- [ ] LubanCat 上用同一 tag，以 `cmake -DEC_MAXBUF=4 -DEC_MAXSLAVE=9 ...`（与 CM 完全相同的选项）构建 SOEM，在 veth/netns 里跑 `simple_ng` 风格的程序录下帧序列，作为 CM 的参照。
- [ ] CM 上按顺序验证：BRD 计数从站 → SII 读取 → 进入 PREOP → 映射 → SAFEOP → OP → 周期 LRW，每一步的 WKC 都和参照比较。
- [ ] 单从站通过后，测多从站、掉线恢复（`ecx_recover_slave/reconfig_slave`）、CoE SDO。
- [ ] B 阶段：定时器 ISR 加 cyclic mailbox；测量 ISR 抖动；`EC_TIMEOUTRET` 设为约 500 µs；`EC_MAXBUF` 和 `EC_MBXPOOLSIZE` 设为 8。
- [ ] DC：`ecx_configdc`，调用 `ecx_dcsync0`，用 PI 调整周期定时器重装值来跟踪 `ctx.DCtime`（按 `ec_sample.c:46-58` 的思路）。

**许可**
- [ ] 确认用途：只做内部研发，还是要出货？出货的话，在 rt-labs 商业许可和换栈之间做决定；和法务确认 GPLv3 对多核固件的影响，以及 ETG/Beckhoff 主站许可是否需要签。

---

## 12. 未决问题和风险

1. **EMAC DMA 能访问哪些 RAM**（C0/C1？E0？）：决定缓冲放在哪里。由 01 号笔记负责，我没有独立核实。
2. 周期 ISR 加 BASEPRI "mutex" 的方案只是推断，需要实测 ISR 抖动，以及主循环做 SDO 时周期是否稳定。
3. `EC_TIMEOUTRET` = 500 µs 是否够用（EMAC 轮询延迟加线缆加从站），需要实测往返时间。
4. 是否需要 `overlappedMode`：注释说是给 "TI ESC" 用的（`ec_main.h:567-570`）。F2838x 的从站是片上 Beckhoff IP；本项目里 CM 是主站，从站是什么类型还不确定，到时候按从站决定。
5. `--printf_support=nofloat` 对代码量的影响没有测；`ec_print` 的 `%f` 在 nofloat 下会失效。
6. GPLv3 对出货固件的具体义务（System Libraries、User Product、多核固件是否构成组合作品），需要法务确认。
7. 所有结论目前都停留在**编译/链接级**，还没有在 CM 上运行过任何一行。

---

## 13. 附录

### 13.1 本次产物（均在 `E:\C2000\ecat_master\research\02_soem_probe\`）

| 路径 | 内容 |
|---|---|
| `probe3.sh`、`out3_run.log`、`out3_link_run.log` | 5 套配置的编译加链接（`LINK_ONLY=1` 表示只重新链接） |
| `out3/cfg/{default,cm8,cm8_buf8,cm8_min}/soem/ec_options.h` | 生成的选项头 |
| `out3/<cfg>/diag.txt`、`link_*.txt`、`*.map`、`*.stack.txt`、`sizes.asm` | 诊断、链接结果、map、栈深、结构尺寸 |
| `out3/lang_check/log.txt`、`out3/lang_check/default/stdc_default.asm` | 语言模式矩阵、默认 `__STDC_VERSION__` |
| `probe4_rtkshim.sh`、`port_rtkshim/`、`out4/` | 上游 rtk nicdrv 原样复用的验证 |
| `port_bm/` | 裸机 osal/oshw/nicdrv（上一轮写的，已复核） |
| `link/probe_cm3.cmd` | 链接命令文件（改自 C2000Ware combined_sxram，见文件头） |
| `out2/`、`probe2.sh` | 上一轮留下的；编译结果和 out3 一致，链接部分无效（原因见本文开头） |

### 13.2 网页来源

- SOEM 仓库与 issue：https://github.com/OpenEtherCATsociety/SOEM ；issue #956、#857、#739（https://github.com/OpenEtherCATsociety/SOEM/issues/956 等）
- rt-labs：https://rt-labs.com/product/soem/ ；https://rt-labs.com/fieldbus_in_software/soem-v2-0-major-release-of-the-open-source-ethercat-master/ （https://docs.rt-labs.com/soem 需要登录，未读）
- GPLv3：https://www.gnu.org/licenses/gpl-3.0.txt
- NXP：https://mcuxpresso.nxp.com/mcuxsdk/latest/html/examples/soem_examples/index.html ；https://mcuxpresso.nxp.com/mcuxsdk/latest/html/examples/soem_examples/soem_gpio_pulse/bm/readme.html ；https://docs.mcuxpresso.nxp.com/mcuxsdk/latest/html/examples/soem_examples/soem_gpio_pulse_netc/bm/readme.html
- Espressif：https://components.espressif.com/components/espressif/soem/versions/0.1.0/readme
- D-Robotics：https://d-robotics.github.io/rdk_s_doc/en/Advanced_development/mcu_development/mcu_ethercat
- 社区移植：https://github.com/lipoyang/SOEM4Mbed ；https://github.com/lipoyang/SOEM4Arduino ；https://github.com/egerobotics/SOEM_STM32F4 （https://hackaday.io/project/205370-soem-simple-open-ethercat-master-on-stm32f407 ）；https://github.com/float-dr-eam/Porting-SOEM-on-STM32h743
- TI E2E（只读了搜索摘要）：https://e2e.ti.com/support/microcontrollers/c2000-microcontrollers-group/c2000/f/c2000-microcontrollers-forum/920344/tms320f28388d---ethercat-master-stack-implementation ；…/1393914/tmdscncd28388d-making-this-control-card-as-ethercat-master ；…/1451659/tms320f28388d-can-tms320f28388d-be-used-as-ethercat-master
- RT-Thread 移植文章（搜索摘要）：https://modelers.csdn.net/69a50b227bbde9200b9acea1.html
- Zephyr packet socket 的 EtherCAT 支持（搜索摘要）：https://pigweed.googlesource.com/third_party/github/zephyrproject-rtos/zephyr/+/2fafd8559f463c9ed7d578f5f1441cf30897881d
