# SOEM 上游跟踪说明（port `f2838x_cm`）

日期：2026-12-09。本文说明 F28388D CM 上的 SOEM 移植层和上游 SOEM 是怎么分开的、编译了上游哪些文件、移植层要满足的接口契约、patch 列表，以及以后升级 SOEM 的步骤。

**用户要求**：移植层和原版用到的部分分开，以后还能从上游维护。落实方式：
- `third_party/SOEM` 是上游 git checkout，钉在 v2.0.1，**一个字节都不改**，也不往里面放文件；
- 我们写的移植代码全部在 `cm/soem_port/`，目录结构和上游 port 一样（`osal/<port>/`、`oshw/<port>/`）；
- 上游源文件按路径**原地编译**；配置只走 SOEM v2 自己的机制（CMake cache 变量 → `ec_options.h.in` → `configure_file`）；
- **patch 数量为 0**。

---

## 1. 钉住的上游版本

| 项 | 值 |
|---|---|
| 仓库 | https://github.com/OpenEtherCATsociety/SOEM |
| tag / commit | `v2.0.1` / `49fc34923b973c17700592319159af22157350c9` |
| 本地路径 | `E:\C2000\ecat_master\third_party\SOEM`（LubanCat 上对照用的是 `/root/ecat/soem`，同一 commit） |
| 钉住的位置 | `config/upstream.pin` |
| 强制检查 | `tools/gen_ec_options.py --pin` 每次构建都会运行（build.py 的 gen 步骤设了 `always`）：checkout 不在 pin 的 commit，或者 `git status --porcelain` 不为空（有人改了上游），构建直接失败 |
| 许可 | GPL-3.0-only 或 rt-labs 商业许可（`soem.spdx`、`LICENSE.md`）。移植层的 nicdrv.c 派生自上游 nicdrv.c，文件头沿用上游的双许可声明 |

---

## 2. 分层和目录

```
third_party/SOEM/                      上游，只读，原地编译
  src/ec_*.c  include/soem/*.h  osal/osal.h  include/soem/ec_options.h.in

cm/soem_port/                          移植层（本目录）
  osal/f2838x_cm/osal_defs.h           ec_timet、OSAL_PACKED、EC_PRINT、线程宏、osal_mutext
  osal/f2838x_cm/osal.c                osal.h 的 15 个函数（IPC 计数器时基、忙等、无线程、空 mutex）
  oshw/f2838x_cm/oshw.h, oshw.c        htons/ntohs、网卡列表（一个固定的 "emac0"）、编译期检查
  oshw/f2838x_cm/nicdrv.h, nicdrv.c    ecx_portt 和 9 个 nicdrv 函数（缓冲/下标状态机与上游 linux 版相同）
  oshw/f2838x_cm/oshw_mac.h            ← 内部小接口：nicdrv.c 只通过这 4 个函数碰 MAC
  oshw/f2838x_cm/oshw_mac_f2838x_emac.c/.h  ← C2000Ware EMAC 胶水（唯一知道 EMAC 的文件，不 include 任何 SOEM 头）
  config/f2838x_cm_options.cmake       选项（CMake initial-cache 格式，cmake -C 能直接用）
  config/upstream.pin                  钉住的 commit
  tools/gen_ec_options.py              从上游模板生成 ec_options.h（等价于 configure_file）
  tools/check_packed_codegen.py        检查 armcl 对 packed 结构的代码生成
  tools/map_budget.py                  从 .map 打印 RAM/flash 预算
  tools/test_upstream_candidate.py     用上游自己的 CMake 把移植层当作“已合入上游”来构建
  upstream_candidates/cmake/           可直接提交上游的 cmake/f2838x_cm.cmake + 工具链示例
  patches/                             对上游的 patch（目前为空，见 §7）
  test/                                主机测试（LubanCat 上跑）和代码生成探针

cm/nic/nic_cm.c, .h                    板级 NIC 驱动（C2000Ware driverlib_cm 以太网驱动 + DP83822），探针和 SOEM 共用
cm/cm_slaveinfo/                       应用（ecat_app.c 与平台无关，main_cm.c 是 CM 入口）
```

调用关系：

```
ecat_app.c ──ecx_* API──> 上游 src/ec_*.c ──osal.h──> osal/f2838x_cm/osal.c ──> driverlib_cm (IPC 计数器)
                                         └─nicdrv.h─> oshw/f2838x_cm/nicdrv.c ──oshw_mac.h──> oshw_mac_f2838x_emac.c ──> cm/nic/nic_cm.c ──> driverlib_cm ethernet
```

`nicdrv.c`、`oshw.c`、`oshw.h`、`nicdrv.h`、`oshw_mac.h` 不依赖任何 C2000Ware 头文件，这一点在 LubanCat 上用 gcc 直接编译它们得到了验证（§9 的 T2–T4）。

---

## 3. 编译了上游哪些文件

### 3.1 编译（按路径原地编译，列表写死在 `cm/build/targets.py` 的 `SOEM_UPSTREAM_SOURCES`）

和上游 `CMakeLists.txt:76` 的 `add_library(soem ...)` 完全相同的 9 个文件：

`src/ec_base.c  src/ec_coe.c  src/ec_config.c  src/ec_dc.c  src/ec_eoe.c  src/ec_foe.c  src/ec_main.c  src/ec_print.c  src/ec_soe.c`

链接时用 `--gen_func_subsections=on`，没被引用的函数会被丢掉。当前镜像里 `ec_eoe`、`ec_foe` 的代码一个字节都没进来；`ec_soe` 进来了 898 B，因为 `ecx_config_init` 会对 SoE 从站调 `ecx_readIDNmap`（`src/ec_config.c:561`）；`ec_print` 进来了 709 B 代码 + 20 474 B 只读字符串表，因为应用用了 `ec_ALstatuscode2string` 和 `ecx_elist2string`（表是 const，放在 flash）。

### 3.2 用到的上游头文件和模板

- `include/soem/*.h`（应用和核心都 `#include "soem/soem.h"`）
- `osal/osal.h`（上游的 osal 接口声明；我们的 `osal_defs.h` 由它 include）
- `include/soem/ec_options.h.in`（模板，由 §5 的生成器读取）
- `CMakeLists.txt`：只**读取**里面的选项默认值（`set(EC_* ... CACHE ...)`，第 10–47 行）和 `convert_mac` 宏是否还在；不运行

### 3.3 不用的部分

| 上游部分 | 为什么不用 |
|---|---|
| `osal/linux`、`osal/win32`、`osal/rtk`、`oshw/linux`、`oshw/win32`、`oshw/rtk` | 别的平台。**include 路径里一个都没有**（`python build.py --list` 可以看到实际顺序） |
| `contrib/` | 不再维护的 port |
| `samples/` | 不编进 CM 镜像。主机测试里把 `samples/slaveinfo/slaveinfo.c` 原样编译，用来对比帧 |
| `cmake/`、`scripts/`、`doc` | CM 侧不用上游 CMake 构建（§8 说明原因），ENI 转换没用到 |

### 3.4 include 顺序（每个 SOEM / 移植层 / 应用文件都一样）

```
{GEN}                              soem/ec_options.h（构建时生成，在 out/<target>/<config>/gen/）
third_party/SOEM/include           soem/*.h
third_party/SOEM/osal              osal.h
cm/soem_port/osal/f2838x_cm        osal_defs.h
cm/soem_port/oshw/f2838x_cm        oshw.h nicdrv.h oshw_mac*.h
cm/common cm/cm_common cm/nic cm/cm_slaveinfo
C2000Ware device_support + driverlib_cm，最后是编译器自己的 include
```

---

## 4. 移植层接口契约

### 4.1 `osal_defs.h`（被上游 `osal/osal.h:14` include，在 `<stdint.h>` 之前）

| 名字 | 本 port 的定义 | 上游用在哪 |
|---|---|---|
| `ec_timet` | `struct { int32_t tv_sec; int32_t tv_nsec; }`。TI RTS 没有 `<sys/time.h>`，它的 `time_t` 是无符号 32 位，而 SOEM 会做时间相减，还会减 2000 年纪元（`src/ec_dc.c:270`），所以用有符号类型 | `osal.h` 的 timespec 宏、`ec_errort.Time`、`ec_dc.c:269-271` |
| `OSAL_PACKED_BEGIN/OSAL_PACKED/OSAL_PACKED_END` | `__attribute__((__packed__))`（armcl relaxed 模式和 tiarmclang 都接受） | `ec_type.h`、`ec_main.h`、`ec_coe.c` 等 |
| `EC_PRINT` | 定义了 `EC_DEBUG` 时指向 `osal_f2838x_cm_debug_printf()`（由应用实现，CM 上写日志环）；否则为空宏 | 核心各处 |
| `OSAL_THREAD_HANDLE/FUNC/FUNC_RT` | `void *` / `void` / `void` | 只有 `EC_MAX_MAPT > 1` 时用到 |
| `osal_mutext` | `struct { volatile uint32_t depth; }` | `ec_main.h` 的邮箱池、发送队列 |
| port 扩展 | `osal_f2838x_cm_set_counter_hz()`、`_counter_hz()`、`_ticks()`、`_time_ns()`、`_set_idle_hook()`；宏 `OSAL_F2838X_CM_COUNTER_HZ`（默认 200 MHz）、`OSAL_F2838X_CM_EPOCH_OFFSET_S`（946684800） | 应用 |
| port 选项 `OSAL_F2838X_CM_LOCK_BASEPRI` | 默认 0：单上下文，mutex 是空操作（代码和以前完全相同）。非 0（B 阶段，`cm/README.md` §16，target `ecat_cm_isr*` 用 0x20）：SOEM 的 mutex 用 BASEPRI 屏蔽周期中断，另外声明 `osal_f2838x_cm_irq_lock()` / `_irq_unlock()` 给 MAC 胶水和应用用。值必须是周期中断的优先级字节（3 个优先级位：0x20…0xE0），编译期检查 | `osal.c`、`oshw_mac_f2838x_emac.c`、应用 |

### 4.2 `osal.c`（`osal/osal.h:52-172` 声明的 15 个函数）

| 函数 | 本 port 的实现 |
|---|---|
| `osal_get_monotonic_time` | F2838x 的 64 位 IPC 自由计数器（SYSCLK，200 MHz），经 driverlib `IPC_getCounter(IPC_CM_L_CPU1_R)` 读取。读低 32 位会锁存高 32 位，所以每次读都在 PRIMASK 关中断下进行。换算成 (s, ns) 时，每过一秒做一次 64 位除法，其余时候只做一次 Q32 乘法。严格单调递增 |
| `osal_current_time` | 单调时间 + 946 684 800 s，也就是“2000-01-01 + 上电时间”。这样 `ecx_configdc` 算出的 DC 系统时间从 0 附近开始（`src/ec_dc.c:269-271`） |
| `osal_time_diff`、`osal_timer_start`、`osal_timer_is_expired` | 和 `osal/linux/osal.c` 的写法完全一样 |
| `osal_usleep`、`osal_monotonic_sleep` | 在计数器上忙等，可以挂一个 idle hook |
| `osal_malloc`、`osal_free` | TI RTS 的 `malloc`/`free`。v2.0.1 核心不调用它们；镜像的 heap 设为 0 |
| `osal_thread_create(_rt)` | 返回 0（失败）。`EC_MAX_MAPT` 必须为 1，`oshw.c` 里有静态断言 |
| `osal_mutex_*` | 16 个静态对象组成的池，lock/unlock 只增减计数（单上下文，不需要真正的互斥）；`NULL` 也能安全处理。误用只计数、不阻止：在异常/中断上下文里加锁（SCB ICSR.VECTACTIVE ≠ 0），或对已持有的 mutex 再加锁，`osal_f2838x_cm_mutex_misuse()` 加 1（port 扩展函数，声明在 `osal_defs.h`）。`OSAL_F2838X_CM_LOCK_BASEPRI` ≠ 0 时（`#if` 分支，默认构建不编译）：线程模式加锁把 BASEPRI 抬到该值（TI 内建 `_set_interrupt_priority()`，反汇编确认是 `MRS`/`MSR BASEPRI`），对所有 mutex 计嵌套数，最外层解锁恢复原值；中断里加锁什么也不做；误用 = 线程模式重复加锁，或中断里发现 mutex 被持有（锁没屏蔽住中断） |

`osal_f2838x_cm_set_counter_hz()` 切换速率时，会把当前这一秒里已经走过的部分换算到新速率（向上取整再加 1 个 tick），保证时间不会倒退（T1 测过）。

### 4.3 `oshw.h` / `oshw.c`

`oshw_htons`、`oshw_ntohs`（小端机上交换字节；定义了 `EC_BIG_ENDIAN` 时原样返回），`oshw_find_adapters` 返回一个静态的 `"emac0" / "F2838x CM EMAC"`，`oshw_free_adapters` 什么也不做。

`oshw.c` 还包含编译期检查（`EC_STATIC_ASSERT`）。如果编译器忽略了 packed，或者选项不合适，编译直接失败：
`ec_etherheadert`=14、`ec_comt`=12（加 5 个成员偏移）、`ec_mbxheadert`=6、`ec_fmmut`=16（加 2 个偏移）、`ec_smt`=8、`ec_state_status`/`ec_alstatust`=6、`ec_SMcommtypet`、`ec_PDOassignt`、`ec_PDOdesct`、`ec_SoEnamet`、`ec_SoElistt`=12、`ec_SoEmappingt`、`ec_SoEattributet`=4、`eoe_ethaddr_t`=6；`EC_MAX_MAPT == 1`、`2 <= EC_MAXBUF <= 256`、`EC_BUFSIZE >= EC_MAXECATFRAME`。

### 4.4 `nicdrv.h` / `nicdrv.c`

- 类型：`ec_stackT`、`ecx_redportt`、`ecx_portt`，字段和顺序同 `oshw/linux/nicdrv.h`，区别是：去掉了 socket 句柄；3 个锁改成 `void *`（OSAL mutex）；末尾多了 4 个 port 统计（`tx_errors`、`rx_short`、`rx_other`、`rx_stale`）。核心直接访问的字段（`txbuf`、`txbuflength`、`rxbuf`、`txbuf2`、`txbuflength2`、`redport`）一个不少。
- 函数：`ec_setupheader`、`ecx_setupnic`、`ecx_closenic`、`ecx_getindex`、`ecx_setbufstat`、`ecx_outframe`、`ecx_outframe_red`、`ecx_inframe`、`ecx_waitinframe`、`ecx_srconfirm`。函数体逐个对照 `oshw/linux/nicdrv.c` 改写：缓冲状态机（EMPTY→ALLOC→TX→RCVD/COMPLETE）、下标分配、乱序帧按下标归位、WKC 偏移的边界检查（v2.0.1 修复 `a1e924d`）、发送失败时回退为 EMPTY、`srconfirm` 的重发逻辑，全部和上游一样。
- 和上游 linux nicdrv 的差异（**升级时要逐条重新核对**）：
  1. socket 调用换成 `oshw_mac.h` 的 4 个函数（模型同 `oshw/rtk`）；
  2. `ppoll` 去掉了：`ecx_waitinframe_red` 直接轮询 MAC，直到收到帧或者超时；
  3. 不支持冗余：`ecx_setupnic(..., secondary=1)` 返回 0（rtk 版这里是 `ASSERT(0)`）；
  4. 加固：只有当返回帧不短于请求帧时，才把它当作应答（上游按**请求长度**拷贝，短帧会留下旧字节）。从站不会把帧变短，所以正常帧不受影响；
  5. `oshw_mac_init()` 收到的是按线上字节序排好的主 MAC（rtk 版直接把 `uint16[3]` 强转成字节，小端机上字节序会乱）。
  6. 加固（第二阶段评审修复，`cm/README.md` §17.1；port 选项 `OSHW_F2838X_CM_RX_MATCH`，在 `nicdrv.h` 里定义，默认 1）：返回帧只有在“答的是同下标发送缓冲里的那个请求”时才收下——EtherCAT 长度相同，第一个数据报的命令、ADO、长度字段（去掉 circulating 位 0x4000 和保留位）相同（`ecx_rx_matches()`）；两条路径都查：下标等于正在等的下标，以及别的下标处于 `EC_BUF_TX` 时归位存为 `EC_BUF_RCVD`。不比较 ADP（APxx、BRD/BWR 每过一个从站加 1）。上游只按 8 位下标配对（`oshw/linux/nicdrv.c:435`），请求超时之后才回来的应答会被下一个复用这个下标的请求收下（`EC_MAXBUF` = 4）；主机上模拟器冻结之后，旧的 LRW 应答曾被当成 AL 状态读到，状态检查于是把在 OP 的从站送回 INIT。从站不会改这些字段，正常应答不受影响（T2 的逐帧比较仍然相同）。挡不住的：同类型的旧应答（旧 LRW 配给同一组的新 LRW、旧的 AL 状态读配给新的），它们带的是旧但真实的数据。被拒的帧不结束等待（返回 `EC_OTHERFRAME`，继续收），计数在 `port->rx_stale`（新增字段，在 `rx_other` 之后）和 port 扩展函数 `ecx_f2838x_cm_rx_stale()`（`nicdrv.h`）。升级时要核对：上游是否自己加了类似检查、`ec_comt`/数据报头布局是否变了。

### 4.5 `oshw_mac.h`：nicdrv.c 和 MAC 之间的内部小接口

| 函数 | 语义 |
|---|---|
| `int oshw_mac_init(const uint8_t *mac)` | 让 MAC 能收发原始帧，成功返回 0。必须收广播，不能按源地址过滤，也不能插入或改写源地址 |
| `int oshw_mac_send(const void *frame, size_t len)` | 拷贝一整帧（DA..payload，不含 FCS；MAC 负责补齐到 60 字节并加 FCS），不能保留指针。返回 >0 或 <0。允许有限时间地等一个空闲 TX 槽 |
| `int oshw_mac_recv(void *buf, size_t maxlen)` | 非阻塞，最多拷 1 帧（不含 FCS），返回长度；没有帧时返回 0，出错返回 <0 |
| `void oshw_mac_close(void)` | 停止使用 MAC |

实现有两份：
- CM 上的 `oshw_mac_f2838x_emac.c`：基于 `cm/nic/nic_cm.c`。`init` 依次做 `nic_open`，等待 100M 全双工链路，再做“先听后发”检查（默认 3 s 内收到任何帧就拒绝发送）；运行中只要收到一个非 EtherCAT 帧，就停止发送（`g_oshw_mac_emac` 记录原因）。`OSAL_F2838X_CM_LOCK_BASEPRI` ≠ 0 时，`nic_send()`、`nic_recv()`、`nic_service()` 前后屏蔽周期中断：上游的 `ecx_outframe()` 不加锁就调 `oshw_mac_send()`（linux 版靠 socket 自己线程安全），而 NIC 层不可重入。等 TX 空槽和 MDIO 读不屏蔽。
- 主机测试的 `test/host/oshw_mac_linux_rawsock.c`：AF_PACKET，绑定 0x88A4，拒绝 `end0` 和任何物理网卡。

---

## 5. 配置（只走 SOEM v2 自己的机制）

- 选项文件：`config/f2838x_cm_options.cmake`，格式是 CMake initial cache，只允许 `set(EC_xxx <值> CACHE <类型> "<说明>")`。
  - Linux 上可以直接用：`cmake -C f2838x_cm_options.cmake -S SOEM -B build`；
  - CM 构建用 `tools/gen_ec_options.py`，读同一个文件。
- 生成器做的事：
  1. 从上游 `CMakeLists.txt` 读默认值（不抄写默认值，升级时自然带上新的默认值）；
  2. 叠加选项文件，优先级和 `cmake -C` 相同；
  3. 按 `convert_mac` 的规则转换 MAC；
  4. 按 `configure_file` 的规则替换 `@VAR@` 和 `${VAR}`；
  5. 输出到 `out/<target>/<config>/gen/soem/ec_options.h`，内容不变时不改动文件，避免触发重编；
  6. 另写一份 `soem_options.json`，build.py 会把它记进 `build_manifest.json`。

  CMake 遇到以下情况会静默地生成空值或坏值，生成器在这些情况下直接报错：选项名拼错、模板里出现未知变量、出现 `#cmakedefine`、MAC 格式错误。
- 当前值（cm8，最多 8 个从站）：`EC_MAXSLAVE 9`（含虚拟的 0 号从站）、`EC_MAXGROUP 1`、`EC_MAXBUF 4`、`EC_MBXPOOLSIZE 4`、`EC_MAXIOSEGMENTS 3`（评审修复前是 4：有 BlockLRW 从站时一个周期要 nsegments+1 帧，必须 ≤ EC_MAXBUF；应用在映射后还会按实际段数检查）、`EC_MAXELIST 16`、`EC_MAXEEPDO 0x40`、`EC_MAXLEN_ADAPTERNAME 16`。其余保持上游默认，`EC_BUFSIZE`、`EC_MAXMBX 1486`、`EC_MAXEEPBITMAP 128`、超时、MAC 都没动，理由写在选项文件里。`EC_DEBUG` 是上游的 `option()`，属于编译宏，不在 `ec_options.h` 里：targets.py 用同一个解析器读出它，只加给 SOEM 和 port 两组源文件（相当于上游的 PRIVATE）。
- 已验证：在 LubanCat 上，生成器的输出和真正的 CMake `configure_file` 输出**逐字节相同**，默认值和 cm8 两套都比过；在 PC 上用 CMake 4.3.1 + armcl 构建上游候选（§8），得到的 `ec_options.h` 也和项目构建的那份相同。

---

## 6. TI armcl 20.2.7 的适配（全部靠编译选项，没有改代码）

| 问题 | 处理 |
|---|---|
| armcl 默认按 C89 编译，SOEM v2 需要 C99/C11（`ec_main.c` 的 for 循环里声明变量、匿名 union、`_Static_assert`） | SOEM、port、应用这三组加 `--c11`，保持 relaxed 模式。`--strict_ansi` 会拒绝 SOEM 用到的写法（research/02_soem.md §5） |
| packed 结构 | 用 `__attribute__((__packed__))`；尺寸和偏移有静态断言（§4.3）。代码生成用 `tools/check_packed_codegen.py` 检查：它用真实构建的同一条编译命令编译 `test/codegen/packed_access.c`（16 个函数，覆盖 `ec_fmmut`、`ec_smt`、`ec_comt`、`ec_PDOdesct`（成员偏移 2 的 uint32）、`ec_SoElistt` 的 uint64 等），在 -O2 和 -O off 下都只出现 LDR/LDRH/STR/STRH/STRB 和 `memcpy`，没有对非 SP 地址的 LDRD/STRD/LDM/STM。Cortex-M4 允许不对齐的单字/半字访问，C2000Ware 也没有设置 `CCR.UNALIGN_TRP` |
| 上游代码里 4 处已知的无害 warning | `ec_base.c:81,134` 的 #190（把 uint8 当 `ec_cmdtype` 传）、`ec_eoe.c:55` 和 `ec_foe.c:63` 的 #515（`void *` 赋给函数指针）。**只对上游这一组**加 `--diag_suppress=190 --diag_suppress=515`，其他类型的新 warning 照样会报出来。去掉这两个选项重新编译，出现的正好是这 4 条（本次实测）；用上游 CMake 构建候选时没有压制，也正好是这 4 条 |
| 默认 `--enum_type=packed` | 整个镜像都用 armcl 编译，没有和 tiarmclang 的目标文件混链 |

---

## 7. patch 列表

**当前为空：0 个 patch。** `patches/` 目录里只有一份 README。

如果以后确实需要改上游，按以下顺序考虑（越靠前越优先）：编译选项 → 预定义宏 → 在 soem_port 里加 forced-include 兼容头 → patch。patch 的规则：
1. 文件名 `patches/NNNN-简短描述.patch`，用 `git format-patch` 格式，正文写明原因，并且写成可以提交上游的样子；
2. **只打在构建时的副本上**：`git -C third_party/SOEM archive HEAD` 导出到 `out/...`，再 `git apply`，SOEM 这一组的 root 指向这份副本。checkout 本身永远不改；
3. 升级时先 `git apply --check`，打不上的要重新评估：上游可能已经修了。

（build.py 目前还没有实现“打 patch 的副本”这条路径，因为一直用不到；需要时按上述步骤加进 targets.py。）

**应用功能（身份检查、过程数据回显、DC，`cm/README.md` §14）之后仍然是 0 个 patch。** 应用 `cm_slaveinfo/ecat_app.c` 新用到的上游接口全部是公开 API，升级时要核对它们有没有变：

| 用到的上游东西 | 位置（v2.0.1） | 用途 |
|---|---|---|
| `ecx_contextt.manualstatechange` | `include/soem/ec_main.h:564`；作用于 `src/ec_config.c:1336-1345` | DC 版在映射后不自动请求 SAFE-OP，先做静态漂移补偿和 SYNC0 |
| `ecx_FRMW` / `ecx_FPRD` / `ecx_FPWR` | `include/soem/ec_base.h:25-32` | 15000 帧 FRMW 0x0910；读写 0x0930；读 0x092C、0x0008、0x0981/0x0990/0x09A0 |
| `ecx_dcsync0` | `src/ec_dc.c:33-78`（首个 SYNC0 在 100 ms 之后，`:22`、`:59-62`） | 开/关 SYNC0 |
| `ctx.DCtime`、`grouplist[0].hasdc`、`slavelist[0].DCnext` | `include/soem/ec_main.h:526` 等；过程数据帧里的 FRMW 在 `src/ec_main.c:2664-2670` | 主站 PI 的输入、参考时钟 |
| `ECT_REG_DCSYSDIFF`、`ECT_REG_DCSPEEDCNT`、`ECT_REG_ESCSUP` 等寄存器名 | `include/soem/ec_type.h:397-448` | 寄存器地址 |
| `ec_slavet.name/eep_man/eep_id/eep_rev/Obits/Ibits/Ostartbit/Istartbit/outputs/inputs` | `include/soem/ec_main.h` | 身份检查、回显从站识别 |

**CPU1 ↔ CM 过程数据接口（`cm/README.md` §15，`APP_PD=1`，target `ecat_cm_pd`）之后也仍然是 0 个 patch。** 它只读 SOEM 的公开数据结构，导出映射：`ec_groupt.outputs/Obytes/inputs/Ibytes/docheckstate`（`include/soem/ec_main.h:304-310、330`）、`ec_slavet.outputs/inputs/Obits/Ibits/Ostartbit/Istartbit/state/configadr/name/eep_*`。它依赖非重叠映射的布局：组的输出映像从 IOmap 开始、输入映像紧跟在 `Obytes` 之后（`src/ec_config.c:1195、1279`），从站偏移 = `slave->outputs - grp->outputs`。升级时要核对这一点（主机测试 T9 会检查导出的偏移）。

**B 阶段（周期放进定时器中断，`cm/README.md` §16，`APP_ISR=1`，target `ecat_cm_isr` / `ecat_cm_isr_dc`）之后仍然是 0 个 patch。** 用到的仍然只有公开 API：中断里 `ecx_send_processdata` / `ecx_receive_processdata`，主循环里 `ecx_readstate`、`ecx_writestate`、`ecx_reconfig_slave`、`ecx_recover_slave`、`ecx_statecheck`、`ecx_FPRD`，可选的 `ecx_SDOread` 和 `ecx_poperror`（`include/soem/ec_coe.h:56`、`include/soem/ec_main.h:581`）。上游的线程模型就是 `samples/ec_sample`（RT 线程做过程数据，别的线程做检查和 SDO）；本 port 把 RT 线程换成中断，把 mutex 换成 BASEPRI。升级时要重新核对的上游假设：`ecx_outframe()` 不加锁调 MAC（胶水自己屏蔽）；`ecx_inframe()` 在锁外先查一次 RCVD、进锁后再查一次（中断收到主循环的应答时按下标归位）；`ecx_receive_processdata_group()` 结束时把用过的下标都设回 EMPTY（`src/ec_main.c:2761-2762`）；`ecx_mbxhandler()` 里的 FPRD/FPWR 用 `EC_TIMEOUTRET` 阻塞（`src/ec_main.c:1318-1346、1535`，所以没放进中断）；邮箱错误应答在 `ecx_mbxreceive()` 里变成 wkc 0 并走重发请求协议直到超时（`src/ec_main.c:1777-1783、1834-1850`，主机 T10 看到的现象）。

SOEM v2.0.1 自带的 samples 里**没有**静态漂移补偿（`grep -rn FRMW samples/` 为空，`samples/ec_sample/ec_sample.c` 只做主站 PI），本 port 的做法依据 ESC 数据手册 sec. I 9.1.3.3/9.1.3.6（`research/esc_datasheet/sec1.txt:4519-4523、4663-4665`）。

---

## 8. 为什么 CM 侧不用 SOEM 的 CMake，以及上游候选

上游的 `CMakeLists.txt:184` 用 `include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/${CMAKE_SYSTEM_NAME}.cmake)` 选平台文件，平台文件只能放在**上游树内**。所以想原生用 CMake 构建，就得往上游树里加文件，这和“上游原样不动”冲突。决定如下：
- 日常构建用 `cm/build/build.py`：上游文件原地编译，选项由 Python 等价实现的 `configure_file` 生成。好处是不依赖 CMake 和 Ninja，和 CPU1/探针镜像共用同一套 C2000Ware 选项、链接文件和 c2k 描述文件。
- 同时准备好可以直接提交上游的文件：`upstream_candidates/cmake/f2838x_cm.cmake`（写法同上游的 `cmake/rt-kernel.cmake`）、`toolchain-f2838x_cm-armcl.cmake`、`Platform/f2838x_cm.cmake`。
- 这套候选文件**实测能用**：`tools/test_upstream_candidate.py` 用 `git archive` 把 pinned commit 导出到 `out/upstream_candidate/src`，把 port 文件和 `cmake/f2838x_cm.cmake` 叠加进这份副本，再用 CMake 4.3.1 + Ninja（`-j 1`）+ armcl 20.2.7 配置和构建 `soem` 库。结果：配置时 `Building for f2838x_cm`，编译器识别为 `TI 20.2.7`；库构建成功（`libsoem.a`），只有上游那 4 条 warning；生成的 `ec_options.h` 和项目构建的相同；之后 `third_party/SOEM` 仍然是干净的。
- 提交上游时包含的内容：`osal/f2838x_cm/*`、`oshw/f2838x_cm/{oshw.c,oshw.h,nicdrv.c,nicdrv.h,oshw_mac.h}`、`cmake/f2838x_cm.cmake`（放 contrib 还是正式 port 由上游决定）。EMAC 胶水和 `nic_cm.c` 属于 BSP，和 rt-kernel 一样不进库，可以作为示例另行提交。上游要求签 CLA（`README.md`），这需要用户自己决定。

---

## 9. 本次实际运行过的验证（2026-12-09）

| 编号 | 在哪里 | 做了什么 | 结果 |
|---|---|---|---|
| B1 | PC | `build.py --strict`，6 个镜像，包括 `ecat_cm_slaveinfo` 和 `ecat_cm_slaveinfo_only`（armcl 20.2.7，-O2） | 全部 OK，0 warning / 0 error；`--opt off` 的调试变体也能链接 |
| B2 | PC | `check_packed_codegen.py`（两个 SOEM 镜像的编译命令） | OK |
| B3 | PC | 用 `--define=EC_DEBUG` 编译 SOEM 和 port 的 13 个文件 | 0 诊断 |
| B4 | PC | `test_upstream_candidate.py` | OK（§8） |
| T0 | LubanCat | 生成器对比 `cmake -C` 的 `configure_file`（默认值 / cm8），以及故意拼错选项名 | 两套都逐字节相同；拼错被拒绝 |
| T1 | LubanCat | `test/host/test_osal.c`：在真实 osal.c 上用假的 IPC 计数器和 PRIMASK 测试换算精度（200 MHz 下逐 ns 精确；125/190 MHz 误差 ±2 ns）、200 万次严格单调、改速率不倒退、定时器跨秒、usleep、mutex 池、线程失败、读计数器时中断必定关闭、调用者原来关中断时不会被打开 | 0 失败 |
| T2 | LubanCat | 上游 `samples/slaveinfo/slaveinfo.c` 原样编译两次：一次链接上游 linux nicdrv，一次链接本 port 的 nicdrv.c/oshw.c（MAC 换成 rawsock），在私有 netns（`cmpm`/`cmps`，veth `cmpm0`↔`cmps0`）里对 esc_sim（2 个从站）各跑一次 `-map`，比较主站发出的帧 | 默认值和 cm8 两套都一致：合并时序相关的重复轮询之后，342 个不同的请求帧完全相同（APRD 4、APWR 4、BRD 2、BWR 17、FPRD 211、FPWR 104），slaveinfo 的文本输出也相同。本次共跑了 4 轮完整测试，合并后的对比每轮都相同。原始序列（包括下标和每次轮询）的 8 次对比中，有 5 次逐帧相同；其余几次帧数不同（例如 353 对 397），差别只在 EEPROM busy / AL 状态的轮询次数：port 的 nicdrv 忙等轮询，上游 linux 版每次 `ppoll` 50 µs，所以同一段 busy 时间里 port 轮询得更多。`test/host/results/` 保存的是最后一轮：默认值一组 353 对 397 帧，合并后相同；cm8 一组 346 帧逐帧相同。和 `lubancat/pcap/soem_slaveinfo_map.pcap`（另一个 agent 早先用上游 Linux SOEM 录的黄金抓包）比较，合并后每轮都相同，其中一轮原始序列也逐帧相同 |
| T3 | LubanCat | `cm_slaveinfo/ecat_app.c` 原样编译（cm8 选项 + port nicdrv）：仅 slaveinfo 模式；完整模式下 OP 后跑 5000 个 1 ms 周期，写输出计数器 | 仅 slaveinfo 模式：前 204 个合并后的请求帧和上游 slaveinfo 相同（之后上游 `-map` 还要读 SII，我们直接关闭）。完整模式：两个从站都到 OP，5000 个周期 WKC 全部等于 6，0 超时、0 overrun，结束时回到 INIT |
| T4 | LubanCat | 同一个应用跑 8000 个周期，中途停掉模拟器、1 s 后重新启动（从站回到 INIT，站地址丢失，相当于从站断电重启） | 两轮分别检测到 510 次和 552 次 WKC 错误；每轮都恢复了 2 次（`ecx_recover_slave` + `ecx_reconfig_slave`）；最后的 WKC 回到 6 |

评审修复后（EC_MAXIOSEGMENTS 改为 3，ecat_app.c 加了映射检查，osal.c 加了误用计数）在新目录 `/root/ecat/cmport_fix` 重跑了 T0–T4，全部 PASS，B1、B4 也重跑过且 OK，摘要在 `test/host/results/logs/summary_review_fix.txt`；详见 `cm/README.md` §12。

T0–T4 的脚本是 `test/host/run_host_tests.sh`，结果拷回到了 `test/host/results/`（`logs/summary.txt`、各次比较的输出，以及 slaveinfo 那几组的 pcap）。所有 EtherCAT 帧都只出现在测试时新建的 netns 之间的 veth 上，没有碰 end0；测试结束时两个 netns 都已删除。

B 阶段（`cm/README.md` §16）新增 T1b（`test_osal.c` 用 `-DOSAL_F2838X_CM_LOCK_BASEPRI=0x20` 再编译一次：BASEPRI 的嵌套、恢复、中断里不动 BASEPRI、两种误用计数、已有的 BASEPRI 值保留）和 T10（应用的 `APP_ISR=1`：一个 SCHED_FIFO 线程扮演中断，和主线程绑在同一个 CPU 上；回显、DC PI、CPU1 过程数据、掉站恢复、主循环里的邮箱流量），结果见 `cm/README.md` §16.6。

**没有验证的**：任何在 CM 硬件上的运行，包括 IPC 计数器的实际速率、EMAC 胶水、先听后发、链路处理、1 ms 周期在 CM 上的抖动、flash 镜像能否启动。主机测试覆盖的是 port 中与 SOEM 打交道的部分（nicdrv/oshw）、应用逻辑和选项生成；osal 只做了单元测试。

---

## 10. 升级 SOEM 的步骤

以从 v2.0.1 升到 `vX.Y.Z` 为例。所有命令都在 `E:\C2000\ecat_master` 下执行。

1. **取新版本，先不切换**
   ```bash
   git -C third_party/SOEM fetch --tags
   git -C third_party/SOEM log --oneline v2.0.1..vX.Y.Z | wc -l
   ```
2. **看接口相关的差异**（逐项核对，写进本文件的新版本记录）
   ```bash
   git -C third_party/SOEM diff v2.0.1 vX.Y.Z --stat
   git -C third_party/SOEM diff v2.0.1 vX.Y.Z -- osal/osal.h                     # 新的 osal 函数或宏？
   git -C third_party/SOEM diff v2.0.1 vX.Y.Z -- include/soem/ec_options.h.in CMakeLists.txt   # 新选项、默认值变了？
   git -C third_party/SOEM diff v2.0.1 vX.Y.Z -- oshw/linux oshw/rtk             # nicdrv 修复：要同步到本 port（§4.4）
   git -C third_party/SOEM diff v2.0.1 vX.Y.Z -- include/soem/soem.h include/soem/ec_type.h   # ecx_portt 的用法、packed 类型
   git -C third_party/SOEM diff v2.0.1 vX.Y.Z -- cmake/rt-kernel.cmake cmake/Linux.cmake      # 平台文件写法变了？
   git -C third_party/SOEM diff v2.0.1 vX.Y.Z -- samples/slaveinfo samples/simple_ng          # 应用参照的流程
   ```
   - `oshw/linux/nicdrv.c` 或 `oshw/rtk/nicdrv.c` 有改动时，把同样的改动手工移植到 `oshw/f2838x_cm/nicdrv.c`，同时保留 §4.4 列出的 6 处差异；
   - `osal.h` 增加了函数，就在 `osal/f2838x_cm/osal.c` 里实现；
   - 新增了 packed 类型或改了尺寸，就更新 `oshw.c` 的静态断言和 `test/codegen/packed_access.c`。
3. **切换并更新 pin**
   ```bash
   git -C third_party/SOEM checkout vX.Y.Z
   # 编辑 cm/soem_port/config/upstream.pin：写新 commit
   ```
   不更新 pin 的话，构建会直接失败，这是有意设计的：确保你做过第 2 步。
4. **重新生成选项并重编**
   ```bash
   cd cm/build
   C:/Python314/python build.py ecat_cm_slaveinfo ecat_cm_slaveinfo_only ecat_cm_master ecat_cm_pd ecat_cm_isr ecat_cm_isr_dc soem_layout_check --rebuild --strict
   ```
   （`ecat_cm_isr`、`ecat_cm_isr_dc` 是唯一用 `OSAL_F2838X_CM_LOCK_BASEPRI=0x20` 编译 port 的镜像，不能漏；`soem_layout_check` 原样编译上游 `oshw/rtk/nicdrv.c`，顺带看 rtk 方案 A 是否还能编。2026-12-09 补上：原来的列表只有前 4 个。）
   - 生成器如果报“unknown template vars”，说明上游加了新选项，在选项文件里决定取值（不写就是默认值）；
   - 报“not an option of this SOEM version”，说明选项文件里的某个名字在上游被删除或改名了；
   - 上游如果出现新的 warning，先评估，不要直接加进 suppress 列表。
5. **检查二进制层面**
   ```bash
   cd ..   # cm/
   C:/Python314/python -I soem_port/tools/check_packed_codegen.py
   C:/Python314/python -I soem_port/tools/map_budget.py out/ecat_cm_slaveinfo/CM_FLASH/ecat_cm_slaveinfo.map
   C:/Python314/python -I soem_port/tools/test_upstream_candidate.py
   ```
   和 §9 记录的数字对比，尤其是 SxRAM 用量和 `s_ctx` 的大小。
6. **检查 patch**：`patches/` 目前为空。如果有，逐个 `git apply --check`；打不上的，先看上游是不是已经修了。
7. **用新 tag 在 Linux 上重新录黄金抓包并对比帧**（LubanCat 上执行；只用私有 netns + veth，绝不用 end0）：
   ```bash
   git -C /root/ecat/soem fetch --tags && git -C /root/ecat/soem checkout vX.Y.Z
   # 把 cm/soem_port、cm/cm_slaveinfo、cm/common、cm/cpu1 拷到 /root/ecat/cmport/src/（同 §9 的 tar 命令；T8/T9 要用 common/ 和 cpu1/）
   cd /root/ecat/cmport && bash src/soem_port/test/host/run_host_tests.sh
   cat logs/summary.txt
   ```
   脚本会用新 tag 构建上游 slaveinfo（上游 nicdrv，即新的黄金参考）和 port 版，在同一个模拟器上各录一次，再比较帧，同时跑 osal 单元测试、应用的周期测试和掉站恢复测试，以及应用功能测试（T5 身份检查、T6 回显、T7 DC，`cm/README.md` §14.5）和 CPU1 过程数据接口测试（T8 协议、T9 带模拟 CPU1 的主站，§15.8）。T0–T10 必须全部 PASS（T7 的模拟器冻结用例以前偶发失败，原因是旧应答按下标配对 + 状态检查凭一次读就重配置，第二阶段评审已修，`cm/README.md` §17；升级后建议用 `STALL_REPEAT=20` 重复这个用例）。脚本从 `config/upstream.pin` 读 commit，所以 pin 要先更新（第 3 步）。和别的 agent 同时用 LubanCat 时，用环境变量换一个目录和 netns/veth 名字：`BASE=/root/ecat/<名字> NSM=.. NSS=.. IF_M=.. IF_S=..`；只跑部分测试用 `TESTS="T5 T6"`（T0 总会跑）。
8. **上板**：先做 `cm/README.md` §16.7 第 0 步（`ecat_cm_slaveinfo`/`_only` 回归），再按 §14.6、§15.10、§16.7 第 1 步起的顺序重新做硬件测试（§11.6 是第一次上板的旧顺序，接线和故障表仍可参考）。
9. **记录**：更新本文件的 §1（pin）、§9（验证结果）、§4.4（如果 nicdrv 的差异有变化）。
