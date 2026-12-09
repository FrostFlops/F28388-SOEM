# F28388D CM EtherCAT 主站：命令行构建 + CPU1 伴随固件 + CM 原始 EtherCAT 探针

日期：2026-12-09。状态：**两个镜像（CPU1、CM）的 RAM 和 FLASH 配置都已用真实 TI 编译器编译、链接通过，0 warning / 0 error；没有上板，没有任何硬件测试。** 本次没碰任何板卡、调试器、COM 口，没运行 c2k.py / CCS / DSLite，没修改 C2000Ware 和 `third_party/SOEM`。

**更新（同日，SOEM 移植）**：新增 SOEM v2.0.1 的 CM 移植 `soem_port/`（port 名 `f2838x_cm`，和上游严格分开，0 个 patch）和应用 `cm_slaveinfo/`。两个新镜像 `ecat_cm_slaveinfo`、`ecat_cm_slaveinfo_only` 用 armcl 20.2.7 编译、链接通过，`--strict` 下 0 warning。port 中与 SOEM 打交道的部分和应用逻辑，已经在 LubanCat 上和上游 Linux SOEM 逐帧对比过（用软件 ESC 模拟器，在私有 netns 里跑）。**CM 上仍然没有运行过任何一行。** 见第 11 节和 `soem_port/UPSTREAM.md`。

**更新（同日，评审修复）**：按评审结论改了 NIC 层、EMAC 胶水、CPU1 握手、应用、CPU1 伴随固件和 build.py，见第 12 节。之后 `build.py --rebuild --strict` 重编全部 5 个镜像 target（8 个配置），全部 0 warning / 0 error，链接后检查全部通过；LubanCat 主机测试 T0–T4 重跑全部 PASS。修复本身没有上板验证。

**更新（同日，应用功能）**：`cm_slaveinfo/ecat_app.c` 增加 (a) 从站数量/身份检查、(b) 过程数据回显检查、(c) DC（静态漂移补偿、SYNC0、主站对参考时钟的 PI、0x092C 统计），都是编译选项；新 target `ecat_cm_master` 把三项全部打开；已上板验证的 `ecat_cm_slaveinfo` 默认配置下发出的帧序列在主机测试（T3）中不变（“周期行为不变”是由此推断的；镜像本身已经和 hw/run3 上板的版本不同，必须上板回归，见 §16.7 第 0 步）。全部默认 target（9 个配置）`--rebuild --strict` 0 warning；主机测试 T0–T7 全部 PASS（新增 T5–T7）。**新功能没有上板运行过。** 见第 14 节。

**更新（同日，CPU1 ↔ CM 过程数据接口）**：CPU1 上的控制环可以使用 CM 主站的过程数据。共享块和协议在 `common/ecat_pd_ipc.h`：两个 MSGRAM 块，三缓冲 + seqlock，每个方向最多 256 B，带每个从站的偏移表。CM 侧是 `cm_slaveinfo/ecat_pd_cm.c`（`APP_PD=1`），CPU1 侧是 API `cpu1/ecat_pd_cpu1.c` 和 1 kHz 演示 `cpu1/ecat_pd_demo.c`。新 target 是 `ecat_cm_pd` 和 `ecat_cpu1_esc_pd`。`--strict` 0 warning。已上板验证的 CPU1 镜像装载内容不变。主机测试新增 T8、T9；最后一次完整运行 T0–T6、T8、T9 PASS，T7 的模拟器冻结用例偶发 1 项 FAIL（同一个二进制另外两次都通过，§15.8）。**没有上板运行过。** 见第 15 节。

**更新（同日，B 阶段：周期放进定时器中断 + 抖动测量）**：新 target `ecat_cm_isr`、`ecat_cm_isr_dc`（CM）和 `ecat_cpu1_esc_scope`（CPU1）。进 OP 后过程数据交换由 CM CPU timer 0 的中断驱动（提前 20 µs 进中断、等到截止时刻再发），状态检查/恢复、日志、0x092C、邮箱在主循环里，不再停住周期；SOEM 的 mutex 在 port 里用 BASEPRI 实现（port 选项，默认关）；DC 的 PI 在中断里照旧工作；两个测试点在 controlCARD 的 J2（FSI 排针）7 号和 3 号针；`g_ecat.isr_*` 里有周期起点迟到量和中断执行时间的直方图。`--strict` 0 warning；已有的全部镜像装载内容和 B 阶段开工前的构建逐字节相同（比较基准是开工前 `out/` 里的构建，**不是** hw/run3 上板的镜像：`ecat_cm_slaveinfo`/`_only` 从 §14 起就已经和上板版本不同，见 §16.7 第 0 步；`ecat_cpu1_esc`、`ecat_cm_probe` 和 hw/run3 装载内容相同）。主机测试新增 T1b、T10，全部 PASS（T7 那个偶发用例本次又失败 1 项，轮询代码未改）。**没有上板运行过。** 见第 16 节。

**更新（同日，第二阶段评审修复）**：按第二轮评审改了 port 的 nicdrv（应答必须和同下标的请求对得上）、状态检查（破坏性的重配置要连续两次检查确认）、回显检查和 PD 接口（只在所有从站确认 OP 时评估，`ECAT_PD_IF_OP`）、中断周期（接收超时按帧限制、慢的启动工作挪到 OP 之前、日志按余量输出）、PD 的输出保持和 CPU1 挂接判断，以及上板计划里的 `--expect` 顺序和回归步骤。`ecat_cm_slaveinfo`/`_only` 也受影响（nicdrv、状态检查），所以 §16.7 第 0 步的上板回归是**必做**的。T7 冻结用例的偶发失败查清并修掉了。**没有上板运行过。** 见第 17 节。

**更新（2026-12-09，上板）**：上面各段“没有上板”的说法是写那一段时的状态。第二阶段的功能已经在板子上跑过，CPU1 的回显也改成了中断驱动；结果见 `hw/run4/RESULTS.md` 和本文 §18。

## 目录

```
cm/
  build/build.py          构建引擎（只用 Python 标准库，逐个文件顺序编译，不并行）
  build/targets.py        工具链 profile（照抄 C2000Ware 工程选项）+ 各 target 定义
  common/ecat_ipc.h       CPU1 与 CM 共用的 MSGRAM 数据结构（两个核都 include）
  common/ecat_pd_ipc.h    CPU1 ↔ CM 过程数据接口的两个共享块和协议（§15）
  cpu1/                   CPU1 伴随固件：ecat_cpu1.c（可复用函数）+ cpu1_main.c（独立 main）；
                          ecat_pd_cpu1.c（过程数据 API）+ ecat_pd_demo.c（演示控制环）只在 ecat_cpu1_esc_pd 里编译
  cm_common/              CM 公共：cm_log（MSGRAM 日志环 + 迷你 printf）、cm_time（IPC 计数器时基）
  nic/                    nic_cm.c/.h：CM EMAC + DP83822 的轮询网卡层（不依赖 SOEM，将来给 SOEM 端口用）
  cm_probe/               CM 原始 EtherCAT 探针（probe_main.c、probe.h）
  soem_port/              SOEM v2.0.1 的 CM 移植（osal/f2838x_cm、oshw/f2838x_cm、选项、工具、主机测试），见第 11 节和 soem_port/UPSTREAM.md
  cm_slaveinfo/           SOEM 应用：从站列表 → SAFE-OP → OP → 1 ms 周期（ecat_app.c 与平台无关，main_cm.c 是 CM 入口）；
                          ecat_isr_cm.c/.h（B 阶段的周期中断：CM CPU timer 0 + NVIC + 示波器测试点）只在 ecat_cm_isr* 里编译（§16）
  link/                   附加链接命令文件（cm_soem_flash.cmd 是 SOEM 镜像的完整 .cmd，派生自 C2000Ware 的 combined_sxram 版）
  cpu1_esc/               ←不是本任务写的：另一个并行 agent 的 CPU1 ESC 初始化代码，本构建只在非默认 target 里原样编译它
  out/                    构建输出（全部生成，可删）
```

## 1. 构建

Windows 上没有 GNU make（PATH 里没有 make/gmake/mingw32-make；CCS 自带 `D:\ccs21\ccs\utils\bin\gmake.exe`，但没用），所以用 Python 脚本。

```bash
cd E:/C2000/ecat_master/cm/build
C:/Python314/python build.py                       # 默认 target：ecat_cpu1 + ecat_cm_probe，各自 RAM + FLASH 两个配置
C:/Python314/python build.py ecat_cm_probe --config CM_FLASH
C:/Python314/python build.py --list                # 列出 target、源文件、每组的 include 顺序
C:/Python314/python build.py --rebuild             # 忽略增量判断，全部重编
C:/Python314/python build.py --clean               # 删除 out/<target>/<config>
C:/Python314/python build.py ecat_cpu1_esc         # 非默认：伴随固件 + cm/cpu1_esc 的 ESC 初始化
C:/Python314/python build.py soem_layout_check     # 非默认：SOEM 上游原样编译 + 端口层分离的演示（只编译不链接）
```

其他选项：`--opt 2`（覆盖优化级别）、`-D NAME=VAL`、`--driverlib Release`（默认 Debug，与 C2000Ware 工程一致）、`--strict`（自己的源文件有 warning 就失败；C2000Ware/SOEM 组不算。没有重编的对象和链接，用上次编译时存在 `.diag.json` 里的诊断计数，所以增量构建也算数，见 §12 第 5 条）、`--stock-cmd`（不用 target 的 cmd 覆盖，见 §3.3）、`--no-c2k-shim`、`-v`（打印完整命令行）。路径可用环境变量改：`C2000WARE_ROOT`、`CGT_ARM`、`CGT_C2000`。退出码：全部成功（含链接后的符号检查）为 0，否则 1。

每个 target/配置的输出在 `out/<target>/<config>/`：`obj/<组名>/*.obj`（另有 `.d` 依赖文件、`.cmd.json` 命令签名，用于增量构建；`.diag.json` 是这次编译的编译器输出和诊断计数）、`gen/`（生成的头文件）、`<target>.out`、`.map`、`_linkInfo.xml`、`build.log`（编译器完整输出）、`build_manifest.json`（编译器版本、实际用到的 .cmd 文件、所有 C2000Ware 输入文件的 SHA-256、内存占用、符号检查结果、.out 的 SHA-256；`compiled`/`reused`/`object_status`/`link_fresh` 说明这次实际编译了多少、多少是沿用的）。`--config` 只在 target 自己的 `configs` 里选：没指定 target 时跳过没有该配置的 target，指定了 target 却给了它没有的配置就报错退出。

### 1.1 本次实际运行结果（2026-12-09）

`python build.py --rebuild`（摘要，完整输出见各 `build.log`）：

```
ecat_cpu1      CPU1_RAM   OK  warnings=0 errors=0  out/ecat_cpu1/CPU1_RAM/ecat_cpu1.out
ecat_cpu1      CPU1_FLASH OK  warnings=0 errors=0  out/ecat_cpu1/CPU1_FLASH/ecat_cpu1.out
ecat_cm_probe  CM_RAM     OK  warnings=0 errors=0  out/ecat_cm_probe/CM_RAM/ecat_cm_probe.out
ecat_cm_probe  CM_FLASH   OK  warnings=0 errors=0  out/ecat_cm_probe/CM_FLASH/ecat_cm_probe.out
check ecat_c1_to_cm / ecat_cm_log：四个镜像的地址都与预期一致（见 §4.2）
```

另外跑过：`--opt 2 --strict`（4 个配置都 0 warning）；`ecat_cpu1_esc`（RAM/FLASH 都 OK，0 warning，用的是 `cm/cpu1_esc/esc_cpu1.c` 04:53 版本）；`soem_layout_check`（13 个文件编译通过，5 个 warning 全在 SOEM 上游文件里，和 research/03 探针的结果一样：ec_base.c:81,134 #190、ec_eoe.c:55 #515、ec_foe.c:63 #515、nicdrv.c:298 #112；之后 `git -C third_party/SOEM status --porcelain` 为空）。

编译器：TI ARM C/C++ Compiler v20.2.7.LTS（`C:/ti/ti-cgt-arm_20.2.7.LTS/bin/armcl.exe`）；TMS320C2000 C/C++ Compiler v25.11.1.LTS（`D:/ccs21/ccs/tools/compiler/ti-cgt-c2000_25.11.1.LTS/bin/cl2000.exe`）。

## 2. 构建系统设计（给下一个做 SOEM 端口的 agent）

### 2.1 C2000Ware 文件：就地只读引用，不拷贝

全部从 `C:/ti/C2000Ware_26_02_00_00` 直接读取，编译产物写在我们的 `out/` 里；manifest 里记了每个文件的 SHA-256：

| 用途 | 文件 |
|---|---|
| CM 启动/器件 | `device_support/f2838x/common/source/cm.c`、`startup_cm.c`；头文件目录 `device_support/f2838x/common/include`（cm.h、driverlib_cm.h） |
| CPU1 启动/器件 | `device_support/f2838x/common/source/device.c`、`f2838x_codestartbranch.asm`（device.h、driverlib.h） |
| driverlib | `driverlib/f2838x/driverlib_cm/ccs/Debug/driverlib_cm.lib`、`driverlib/f2838x/driverlib/ccs/Debug/driverlib.lib`（与 C2000Ware 工程一样链 Debug 版） |
| 链接命令 | CM_RAM：`2838x_RAM_lnk_cm.cmd`；CM_FLASH：`link/cm_probe_flash.cmd`，即 `2838x_FLASH_lnk_shared_cm.cmd` 的拷贝，只把 `.vftable` 改放 C0RAM（原因见 §3.3、§7）；CPU1：`2838x_RAM_lnk_cpu1.cmd` / `2838x_FLASH_lnk_cpu1.cmd` |

### 2.2 编译/链接选项从哪来

`build/targets.py` 的 `PROFILES` 照抄：
- CM：`driverlib/f2838x/examples/cm/ethernet/CCS/ethernet_ex2_phy_loopback.projectspec` 的 CM_RAM / CM_FLASH（`--opt_level=off --define=DEBUG --float_support=none -mv7M4 -me --diag_warning=225 [--define=_FLASH]`；链接 `--stack_size=1024 --heap_size=1024 --library=libc.a [--define RAM]`），再加上 CCS 为 Cortex-M 工程自动加的选项（从 c2k 建过的 CM 工程的 CCS 生成 makefile 里读到：`--code_state=16 --diag_wrap=off --display_error_number --gen_func_subsections=on`，链接 `-i<cgt>/lib -i<cgt>/include --reread_libs --warn_sections --rom_model --xml_link_info`）。
- CPU1：`ethernet_c28x_config.projectspec` 的 CPU1_RAM / CPU1_FLASH（`-v28 -ml -mt --cla_support=cla2 --float_support=fpu64 --tmu_support=tmu0 --define=DEBUG --define=CPU1 [--define RAM | --define=_FLASH] --diag_warning=225 --diag_suppress=10063`；链接 `--entry_point code_start --stack_size=0x3F8 --heap_size=0x200`），再加 CCS 对 TMS320F28388D 的器件默认值 `--idiv_support=idiv0 --vcu_support=vcrc --abi=eabi`。`--define=ETHERNET` 只对 TI 自己的 cm_common_config_c28x.c 有意义，没加。
- 与 C2000Ware 唯一的偏差：`ecat_cm_probe` 的 `--stack_size=2048`（默认 1024；日志格式化缓冲在栈上），在 target 里显式写明。**没有定义 `USE_20MHZ_XTAL`**（cpu1_main.c 里如果被定义会直接 `#error`）。

### 2.3 给 SOEM 端口用的机制（用户要求：上游 SOEM 保持原样、就地编译，移植层分开）

- **源文件组（groups）**：每组有自己的 `root`（任意目录，例如 `{SOEM}` = `third_party/SOEM`）、`files`（相对 root 的 glob）、`exclude`、组内 `includes` / `defines` / `cflags`（例如 SOEM 组加 `--c11`，因为 armcl 默认 C89，ec_main.c 编不过）、`third_party`（warning 照常显示，但 `--strict` 不因它失败）。对象文件放在 `out/<target>/<config>/obj/<组名>/`，上游目录里不写任何东西。
- **include 搜索顺序（固定）**：① 组内 `includes`（按列出顺序）→ ② `{GEN}` = 本 target/配置生成的头文件目录 → ③ target 的 `includes` → ④ C2000Ware 的 device_support include + driverlib 目录 → ⑤ 编译器自带 include。`#include "x"` 先搜包含者所在目录（编译器行为）。`python build.py --list` 会把每组的实际顺序打印出来。
- **生成头文件步骤（gen）**：编译前运行；`{'cmd': [...], 'inputs': [...], 'outputs': [...]}` 运行外部命令（如 `gen_ec_options.py` 从上游 `ec_options.h.in` 生成 `soem/ec_options.h`），按输入时间戳和命令签名判断是否需要重跑；或 `{'builtin': 'build_info'}`（本次给探针生成 `ecat_build_info.h`，内容只在工具链变化时改变，不含时间戳）。
- **链接命令文件**：profile 的 C2000Ware .cmd（可用 `cmd_override` 按配置替换）+ target 的 `link_cmds`（追加我们自己的 `SECTIONS`；已实测 TI 链接器接受第二个文件里的第二个 `SECTIONS` 块）。
- **链接后检查**：`symbol_checks` 从 .map 的符号表核对地址；内存区占用写进 build.log 和 manifest。
- **演示**：`soem_layout_check` 就是一个现成样板——上游 `src/*.c` + `oshw/rtk/nicdrv.c` 原样就地编译，research/03 的端口/垫片头文件排在上游 include 之前，`ec_options.h` 构建时生成（EC_MAXSLAVE=9 等）。真正的端口建议放 `cm/soem_port/`（osal、oshw 胶水、shim、生成脚本），在 `targets.py` 里新建一个 `kind: 'image'` 的 target，把 `nic/`、`cm_common/` 和 SOEM 组放进去；`nic_open/nic_send/nic_recv/nic_time_ns` 对应 rtk 端口的 `oshw_mac_init/send/recv` 和 osal 时基。升级 SOEM 时只换 `third_party/SOEM` 的 tag，重跑 build 看端口层接口是否变化。
- **SOEM 上板前必须处理的内存问题**：cm8 配置的 SOEM 上下文约 31.7 KB `.bss`（research/02），而 C2000Ware CM .cmd 的 `.bss` 只在 S3RAM（16 KB）；`.text` 也会超过 `2838x_FLASH_lnk_shared_cm.cmd` 的 SECTOR0–2（.cinit 同样放 SECTOR2）。届时需要自己的 CM .cmd（可从 `2838x_FLASH_combined_sxram_lnk_cm.cmd` 出发），用 `cmd_override` 接上即可。（已完成：`link/cm_soem_flash.cmd`，见 §11。）

### 2.4 c2k 描述文件（stub）

每个镜像 target 链接成功后写 `out/<target>/.project` 和 `.cproject`。它们**不是 CCS 工程**（文件里有注释说明，不要导入 CCS，不要 `c2k build`），只为让 c2k 的工程解析器（`c2k.py` read_project()：从 `.project` 取 `<name>`，从 `.cproject` 取 `DEVICE_CONFIGURATION_ID` 和 `<configuration name=...>`；`.out` = `<目录>/<配置>/<名字>.out`）能把 `out/ecat_cpu1/`、`out/ecat_cm_probe/` 当作多核 flash/run 的目标，并从配置名推出核（`CPU1_*` → cpu1，`CM_*` → cm）。我用与 c2k.py 相同的正则在本地复核过解析结果（没有 import 或运行 c2k.py）：默认配置分别是 CPU1_FLASH / CM_FLASH，核分别是 cpu1 / cm，板子 f28388d，.out 存在。没有伪造 c2k 的构建戳（c2k_build_ok.json），所以 c2k 仍然要求 `--any-out`。

## 3. CPU1 伴随固件（`cpu1/`）

### 3.1 做什么（`cpu1_main.c` + `ecat_cpu1.c`）

1. `Device_init()`：C2000Ware 26.02 的 25 MHz 默认分支，SYSCLK 200 MHz，AUXPLL 125 MHz → CMCLK（device.c:61-172）。它内部已调 `Device_initGPIO()`（device.c:171）；按 C1CFG:73 再调一次（幂等）。
2. LED1（GPIO31）归 CPU1，每 500 ms 翻转；LED2（GPIO34）设成输出后交给 CM（`GPIO_setControllerCore(34, GPIO_CORE_CM)`，与 `led_ex1_c28x_cm_blinky_cpu1.c` 相同）。
3. SCIA（GPIO28/29，115200 8N1，初始化顺序照 `sci_ex3_echoback.c:103-142`）。
4. 以太网（`ecat_cpu1_enet_setup()`，对照 `examples/c28x/cm_common_config_c28x/cm_common_config_c28x.c`，即 `ethernet_c28x_config.projectspec` 用的源文件，记作 C1CFG）：`SysCtl_setEnetClk(DIV_2, SYSPLL)` → PTP 参考时钟 100 MHz（C1CFG:76-82）；17 根 MII/MDIO 引脚复用与 C1CFG:89-116 完全相同；PHY 掉电脚 GPIO108=1、复位脚 GPIO119=1（C1CFG:117-128）；等 10 ms。**EMAC 是 CM 独占外设，没有 `SysCtl_allocateSharedPeripheral`**（driverlib/sysctl.h:1184-1188 的可分配列表只有 USB、ETHERCAT、CAN_A/B、MCAN_A；C2000Ware 的以太网 CPU1 代码也没有分配语句）。enet_lwip 没有自己的 CPU1 工程（其 Readme 只说“Program the c28 core with correct pinmux configuration”）。
5. 在 CPU1→CM MSGRAM 写握手块（`ecat_c1_to_cm`：magic、标志位、SYSCLK/CMCLK/ENETCLK、CM 启动方式、nonce、心跳、日志读指针），然后 `Device_bootCM()`。
6. 主循环：转发 CM 日志到 SCIA、LED1、心跳。

与 C1CFG 的有意差异：
- **先配好时钟、引脚、PHY，再启动 CM**。TI 是先 bootCM 后复用引脚（C1CFG:65-69 在 82-128 之前）；而 CM 的 `Ethernet_initInterface()` 里 DMA 软复位无超时忙等（ethernet.c:3147-3160），需要 PHY 的 MII 时钟，PTP 设置函数无超时忙等 ENETCLK（ethernet.c:4150-4156、4288-4294）。
- PHY 控制脚先写输出锁存器再设成输出（TI 先设方向再写 1，可能有短暂低电平），并且默认把 RESET_N 拉低 100 µs 再释放（`ECAT_PHY_RESET_PULSE=1`，DP83822 要求 ≥10 µs），这样每次 CPU1 重启 PHY 都从 strap 重新开始。
- 可选 `ECAT_MII_QUAL_ASYNC=1`：给 MII 输入脚设 `GPIO_QUAL_ASYNC`（TI 的 ESC 引脚设了，以太网引脚没设）；默认 0 = 与 TI 相同。
- 不初始化 ESC（J5/J6）。`-DECAT_CPU1_WITH_ESC=1`（target `ecat_cpu1_esc`）时，在启动 CM 前调用并行 agent 写的 `esc_cpu1_init(1)`（PDI emulation 开），主循环里 `esc_cpu1_poll()`（这是 2026-12-09 上板之前的状态，那时回显在 `esc_cpu1_poll()` 里轮询；现在 `esc_cpu1_init()` 之后还调用 `esc_cpu1_start_irq()`，默认的回显是中断驱动的，`esc_cpu1_poll()` 只做回退和寄存器快照，见 §18）。我核对过它的引脚（GPIO125-168）和 J4/SCIA/LED 用的引脚不重叠；它的行为本身没有审查，也不归我维护。

### 3.2 CM 的 RAM 启动与 FLASH 启动，两个镜像以后怎么加载

`Device_bootCM(mode)`（device.c:239-257）把 `BOOT_KEY | CM_BOOT_FREQ_125MHZ | mode` 写进 IPC boot mode 寄存器，置 IPC FLAG0，释放 CM 复位并等它出复位。CM boot ROM 据此跳转：
- `BOOTMODE_BOOT_TO_FLASH_SECTOR0`（0x03）→ 0x00200000，即 CM_FLASH 镜像的 `.resetisr`（`CMBANK0_RESETISR`）。CPU1_FLASH 默认用这个。
- `BOOTMODE_BOOT_TO_S0RAM`（0x05）→ 0x20000800，即 CM_RAM 镜像的 `.resetisr`（`S0RAM_RESETISR`）。CPU1_RAM 默认用这个；**CM 的 RAM 镜像必须事先由调试器装进 S0..S3/E0**，CPU1 才启动 CM。
- 默认配对：CPU1_FLASH + CM_FLASH，CPU1_RAM + CM_RAM。要混搭可用 `-D ECAT_CM_BOOT_FROM_FLASH=0/1` 覆盖。
- 掉电重启后，CPU1 从自己的 flash 启动（需 boot 开关选 flash），再由 CPU1 把 CM 从 CM flash 启动，所以 FLASH 组合是唯一能脱离调试器运行的组合。

### 3.3 CM_FLASH 为什么用 `2838x_FLASH_lnk_shared_cm.cmd`

用 C2000Ware 的 `2838x_FLASH_lnk_cm.cmd` 链接本探针会失败（`python build.py ecat_cm_probe --config CM_FLASH --stock-cmd` 可复现，本次实测）：

```
"2838x_FLASH_lnk_cm.cmd", line 46: error #10099-D: program will not fit into available memory ...
placement with alignment fails for section ".cinit" size 0x5b.  Available memory ranges:
   CMBANK0_SECTOR0   size: 0x3ff8       unused: 0x16         max hole: 0xe
```

原因：该文件里 `.text : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1`，而 `.cinit : > CMBANK0_SECTOR0`；`--opt_level=off` 时 `.text` 约 20.7 KB（driverlib_cm 的 ethernet.obj 约 8.1 KB、本项目约 10.4 KB、RTS 约 1.2 KB），拆分分配先把 16 KB 的 SECTOR0 填满，`.cinit` 就放不下了。C2000Ware 自带的 `2838x_FLASH_lnk_shared_cm.cmd`（TI 的 CM USB 例程的 CM_FLASH 配置就用它，例如 `examples/cm/usb/CCS/usb_ex1_device_serial_cm.projectspec:20`）只在这几点不同：`.text/.const >> SECTOR0..2`、`.cinit > SECTOR2`、RAM 区长度各少 1 字节、多两个 DCSM 段。原来是原样就地引用；评审修复后改用它的拷贝 `link/cm_probe_flash.cmd`，唯一改动是 `.vftable : > C0RAM`（§7、§12 第 10 条），记在 `targets.py` 的 `cmd_override`。

## 4. CM 的文本输出与共享数据

### 4.1 为什么不用 CM UART

controlCARD 上 XDS100v2 的虚拟串口（FTDI，经隔离）接 MCU 的 GPIO28（MCU 接收）和 GPIO29（MCU 发送）：SPRUIL8B 的 S1:A 第 2 位说明“GPIO-28 will be coupled to the FTDI's USB-to-Serial adapter”，C2000Ware device.h:97-100 把它们定义为 SCIA RX/TX，原理图“Emulation”页的提取文本里 MID_SCI-RX → MCU_GPIO28、EMU_SCI-TX ↔ MCU_GPIO29。GPIO28/29 的复用里只有 SCIA（C28x 外设，driverlib/pin_map.h:338-359）。CM 的 UART0（UARTA）只能复用到 GPIO42/43（本卡接 USB D-/D+）或 GPIO84/85（HSEC 插针，板上没有 USB 转串口）（pin_map.h:483-489、864-872；`cm_common_config_c28x.c:163-178` 的 UART 段用的也是 84/85）。所以 CM 无法直接输出到这个 COM 口。

方案：CM 把日志写进 CM→CPU1 MSGRAM 的环形缓冲 `ecat_cm_log`，CPU1 读出来从 SCIA 发出（`\n` → `\r\n`）。调试器随时可以直接读这块 RAM（CPU1 不转发时也行）。CM 的行以 `CM <秒>.<毫秒> ` 开头，CPU1 自己的行以 `C1: ` 开头（时间来自两核共享的 IPC 计数器）。

### 4.2 共享对象和地址（`common/ecat_ipc.h`）

| 对象 | 写者 | CM 地址 | CPU1 地址 | 大小 |
|---|---|---|---|---|
| `ecat_c1_to_cm`（段 `ecat_ipc_c1`） | CPU1 | 0x20080000 | 0x039000 | 64 B |
| `ecat_cm_log`（段 `ecat_ipc_log`） | CM | 0x20082000 | 0x038000 | 32 B 头 + 1024 B 环 |

两个段由 `link/cm_ecat_sections.cmd` 和 `link/cpu1_ecat_sections.cmd` 绑定到 MSGRAM0 起始地址，`type = NOINIT`（map 的 cinit 表里确认只有 .data/.bss/.vtable(.vftable)，这两个段和 NIC 缓冲都不在里面）。**一开始我用的是 C2000Ware 的 `MSGRAM_CPU1_TO_CM` 等段名，构建的符号检查立刻报错**：CM 侧 `ecat_c1_to_cm` 落在 0x20080110，因为 `IPC_getCounter()` 把 driverlib 的 ipc.obj 拉了进来，它自己的消息队列也放在这些段里，两核的偏移不同就会错位。改成专用段后，四个镜像的 map 都核对一致。

日志协议：`head`（CM 写）/`log_tail`（CPU1 写）都是自由增长的字节计数；CPU1 宣告了 `ECAT_C1F_LOG_PUMP` 时，放不下的整条消息丢弃并计入 `dropped`；`nonce`（CPU1 启动时的 IPC 计数器低 32 位）防止 CPU1 把上一次运行残留的环当成新数据。握手块在 NOINIT 的 MSGRAM 里，除上电外的复位都不清它，所以 CM 不把 magic/version 当作 CPU1 正在运行的证据：`cm_log_init()` 不再沿用块里的 `LOG_PUMP`，只有 `cm_log_cpu1_alive()` 看到 CPU1 心跳在走以后才开日志泵（§12 第 2 条）。

## 5. CM 探针（`cm_probe/` + `nic/` + `cm_common/`）

流程（单上下文、全轮询、不开中断）：
1. `CM_init()`；时基 = IPC 自由计数器（SYSCLK，200 MHz，两核共享；`c2k clock` 就是用它测出 SYSCLK 的）；日志环初始化。
2. 检查 CPU1 握手块：magic/version、**心跳在 1.5 s 内前进**（块是 NOINIT 的，可能是上一次运行留下的）、ENETCLK/MII 引脚/PHY 已释放三个标志、CMCLK = `CM_CLK_FREQ`、ENETCLK = `NIC_PTP_REF_HZ`（100 MHz）、SYSCLK 在 10–400 MHz。任何一项不满足都**不碰 EMAC**，停在 `PROBE_ST_NO_CPU1`，每秒左右复查一次、每 5 次记一行原因（CPU1 停在断点上时，恢复运行后 CM 会自己继续）。
3. `nic_open()`：先用有超时的方式做一次和驱动相同的 DMA 软复位（证明 MII TX/RX 时钟在），失败返回 `NIC_ERR_NO_MII_CLK`(-9)；PTP 设置前同样先有超时地等一次 TSINIT（证明 ENETCLK 在），失败返回 `NIC_ERR_NO_PTP_CLK`(-10)，不再卡死在驱动的无超时忙等里。RX 地址过滤设为 promiscuous（`MAC_PACKET_FILTER.PR`，读回核对，不对返回 `NIC_ERR_FILTER`(-11)），这样线上每一帧都进 RX 环并被计数；交给调用者的仍只有 0x88A4。之后：EMAC MII、单通道、RBSZ=1536、自有 RX/TX 回调，MDIO CR=5（CSR/124，125 MHz 时约 1.0 MHz，与 TI ex2/ex3 相同；驱动默认留下的是 CSR/4 = 31.25 MHz，超过 DP83822 的 25 MHz），PHY 地址 1，MAC 地址 02:00:00:00:28:38，PTP 系统时间（默认粗调：数字翻转、SSINC 10 ns，与 TI ex4 相同；`ptp_fine_update=1` 可改为细调 SSINC 20 ns + addend 2^31），等 PHY ID（0x2000 / 0xA24x），只通告 100BASE-TX 全双工（ANAR=0x0101）并重启自协商。
4. 每 100 ms 读 PHYSTS；链路变化时按 PHY 结果设 MAC 的 FES/DM，并开 CST（剥除 Type 帧的 FCS），日志报告速率/双工和全部 PHY 寄存器（含 SOR1 strap 锁存值）。不是 100M 全双工就不发。
5. **发送安全门**（因为 ESC 会把任何 EtherCAT 广播帧反射回网络，主站和第一个从站之间不能有非网管交换机，ESC datasheet sec. I 第 3 章）：链路起来后先只听 10 s；这段时间收到任何一帧（含非 EtherCAT 帧、组播、发给别的 MAC 的单播，因为 MAC 是 promiscuous；也含 RX 环满或 MTL/DMA 丢掉的帧）就不自动发送（直连 ESC 的网线上是安静的，局域网通常不是）。这只是启发式的辅助判断，一个恰好安静 10 s 的局域网仍会被误判为直连；安全只能靠接线（§10）。发送中出现非 EtherCAT 帧，或一个周期内 EtherCAT 帧超过 8 个，立即停发。`g_probe.ctrl.tx_mode`：0 只听，1 自动（默认），2 强制；改完写 `g_probe.ctrl.rearm=1` 重新开始。
6. 每 `interval_ms`（100 ms）发一帧：DA ff:ff:ff:ff:ff:ff、SA 02:00:00:00:28:38、EtherType 0x88A4、EtherCAT 头 0x100E（长度 14、type 1）、一个 BRD 数据报（cmd 0x07、index 递增、ADP 0、ADO 0x0000、长度 2、IRQ 0、数据 0、WKC 0），共 30 字节，MAC 补齐到 60 字节并加 FCS。请求 TTSE 硬件发送时间戳。
7. 收：NIC 层只交出 EtherType 0x88A4 的完整无错帧（其余按原因计数）；探针再按 SA（首字节允许被 ESC 置 0x02）、EtherCAT 头 type=1、cmd=BRD、ADO=0、长度=2、index 匹配。WKC = 处理过该 BRD 的从站数；返回的 ADP（每个从站加 1）和数据（ESC 0x0000/0x0001 = Type/Revision，BRD 为各从站按位或）也记录。超时 20 ms。
8. 往返时间：软件 RTT = 发送前的 `nic_time_ns()` → 轮询看到回帧；硬件 RTT = TTSE 发送时间戳 → 轮询看到回帧；同一段间隔再用 IPC 计数器测一次（`ipc_rtt_last_ns`）作交叉检查。每 10 s 比较 PTP 时间和 IPC 计数器的走速（`ptp_vs_ipc_ppm`）。
9. 统计全部在 `volatile probe_t g_probe`（probe.h）和 `g_nic_stats`、`g_nic_mmc`（MMC 计数器）里，调试器可读；运行时每秒一行摘要，否则每 5 s 一行。

内存（评审修复后 `--rebuild --strict` 的 map，CM 单位字节；CPU1 两行是修复前的数，修复只多了几十个字的代码）：

| 镜像 | 代码/常量 | RAM |
|---|---|---|
| CM_FLASH | CMBANK0_RESETISR 6、SECTOR0 16352/16375、SECTOR1 6012、SECTOR2 96（.cinit）≈ 22.5 KB | C1 2048（栈）、C0 690（.TI.ramfunc 370 + .vftable 320）、S3 4208（.bss 4112 + .data 96）、E0 15360/16383（NIC 缓冲：RX 8×1536 + TX 2×1536）、MSGRAM CM→CPU1 1328（本项目 1056 + driverlib ipc 272）、CPU1→CM 336（64 + 272） |
| CM_RAM | S0 14328/14328（满）+ S1 7742 + S0_RESETISR 6；C0 102、C1 2190（栈 2048 + .const） | S3 4208、E0 15360、MSGRAM 同上 |
| CPU1_FLASH（16 位字） | BEGIN 2、FLASH1 5649、FLASH3 290、FLASH4 28、FLASH5 1492 ≈ 7461 字 | M1 1016（栈 0x3F8，满）、LS0 290（ramfunc 运行区）、LS5 19、MSGRAM CM→CPU 664（528 + 136）、CPU→CM 168（32 + 136） |
| CPU1_RAM（16 位字） | D0 2048（满）、D1 2046、LS0 1524、M0 32 | M1 1016、LS5 1373、MSGRAM 同上 |

## 6. 驱动调用自查（对照 C2000Ware 26.02 源码）

ETH = `driverlib/f2838x/driverlib_cm/ethernet.c`，NIC = `cm/nic/nic_cm.c`（行号是评审修复后的）。

| 调用（NIC 行号） | 核对的驱动行为 | 结论/处理 |
|---|---|---|
| `Ethernet_initInterface(ic)`（434；之前 429 行先做有超时的软复位 `nic_probe_mii_clocks()`，304 行） | ETH:687-754：清零 `Ethernet_device_struct`，调平台 enable/reset，写 `ETHERNETSS_CTRLSTS = key | phyMode | clockSel<<…`（722-729），`Ethernet_resetModule` 无超时等 SWR（3147-3160），返回 `&initConfig` | `ic` 先 memset（TI 例程没给 clockSel 赋值）；MII、外部时钟；4 个中断/临界区钩子全 NULL；前置条件由 CPU1 保证 |
| `Ethernet_getInitConfig(cfg)`（435） | ETH:756-897：numChannels=2、RBSZ 2K、TSF/RSF、过滤器全 0（ETH:799-813：PR/PM/RA 都关，MAC 只放行广播和 DA = 地址 0 的单播，组播和发给别的 MAC 的单播在进 DMA 之前就被丢掉、没有任何计数） | 之后通过 `cfg` 改：`macFilterConfig.promiscuousMode=1`（`nic_config_t.rx_promisc`，默认 1；getHandle 在 ETH:1886-1887 写进 MAC_PACKET_FILTER，NIC 读回核对），numChannels=1、`dmaBufferSize=1536/4`（RBSZ 单位 4 字节，写入时左移 3，ETH:3477-3510，hw_emac.h:1826） |
| 回调 `pfcbGetPacket/RxPacket/FreePacket` | getHandle 内填 RX 环时直接调 `pfcbGetPacket`（2794），`pfcbFreePacket`（2720）、`pfcbRxPacket`（3027）都不判空；驱动自带的 `Ethernet_getPacketBuffer` 只有一个共享描述符、2 个缓冲（3941-3959） | 每个缓冲一个固定的 `Ethernet_Pkt_Desc`；三个回调都给 |
| `Ethernet_getHandle((Ethernet_Handle)1, cfg, &h)`（472） | ETH:1778-1902：每通道参数取自 `initConfig`（1827-1837）；RX 环填满后立即开 MAC RE（3914-3921）；写假 MAC（1866-1870）；MDIO 设 CR=0b1000、PA=0（1891-1894）；MMC 读清（1897） | 检查 `rxGiveIdx == 8`；随后覆盖 MAC 地址和 MDIO |
| `Ethernet_configureMDIO(base,0,5,0)` + `configurePHYAddress(base,1)`（494-495） | configureMDIO 整寄存器写，configurePHYAddress 是 OR（ETH:4814-4830） | 顺序固定、各调一次 |
| `Ethernet_setMACAddr(base,0,hi,lo,CH0)`（502） | ETH:3571-3586，低 4 字节在 lo，置 AE | 按此字节序 |
| PTP：`setConfigTimestampPTP` → `enableSysTimePTP` → [`setAddend`] → `setSysTimePTP(0,0)`（518-533；之前 510 行先做有超时的 TSINIT `nic_probe_ptp_clock()`，333 行） | 整体覆盖 TIMESTAMP_CONTROL（3990-4034）；setSysTime 无超时等 TSINIT（4132-4163）；setAddend 无超时等 TSADDREG（4270-4296）；`getSysTimePTP` 跨秒可能回退（4170-4191） | 不开 TSENALL/TSIPENA/TSIPV4ENA，RX 不会出 context 描述符；读时间用秒/ns/秒三读（`nic_time_ns`） |
| `Ethernet_read/writePHYRegister`（164、169） | GB 无超时忙等（4849-4955）；读不清 GOC，写会清（行为一致） | 只在非实时路径用，每 100 ms 一次 PHYSTS |
| `Ethernet_sendPacket(h,d)`（691） | ETH:899-987：要 SOP、`pktLength ≤ pktMTU(1538)`、帧数 = numPktFrags；只入 waitQueue 再 `addPacketsIntoTxQueue`，永远返回成功；`extendedFlags & CTXT` 走 context 分支（2322）；TTSE 或进 TDES2（2577）；尾指针写“下一个”描述符（2632） | 描述符 memset；flags = SOP|EOP|SA_NO_INS|CRC_PAD_INS(+TTSE)；发送后若 waitQueue 非空计 `tx_waitq` |
| `Ethernet_removePacketsFromTxQueue(tx,NORMAL)`（289） | 按软件计数释放全部已提交包，不看 OWN（2644-2772，6319-6324）；仅当 LD 且 TTSS 才拷时间戳（2694-2701） | 只在 8 个 TX 描述符全部 OWN=0 时调用；时间戳字段先填哨兵 0xFFFFFFFF 判断是否写回 |
| `Ethernet_retrieveRxPacket(rx,NORMAL)`（767） | OWN=1 返回 NULL；`des3 & 0x0BFFFFFF` 抹掉 FD/LD/CTXT（2888）；有 TSA 时吃掉下一个 context 描述符并置 `nextBufferDiscarded=1`（2915-2945） | 调用前自己读 RDES3 判 FD/LD/ES/CTXT；`nextBufferDiscarded` 手动清 0 |
| `Ethernet_submitRxPacket(rx,p)`（810、822）+ `Ethernet_performPopOnPacketQueue`（818） | 只写描述符、不写尾指针（2967-3002）；TI 的回调路径遇 context 描述符时会再补一个缓冲（3043-3056） | 原缓冲还回；context 情况把队头那个缓冲也还回（与驱动做法等价） |
| `Ethernet_writeRxDescTailPointer(base,0,&rxDesc[8])`（263） | getHandle 用同一值（1839-1844）；驱动 RBU 恢复也是写尾指针（1295-1313） | 每次轮询都写（等价于 receive poll demand） |
| `Ethernet_clearDMAChannelInterrupt`（256、290） | 直接写 W1C 的 STATUS（3258-3265）；RBU 与 AIS 必须一起清（驱动注释 1218-1226） | 照做；FBE 计数后清除，`dma_status_or` 保留粘滞记录 |
| `Ethernet_set/clearMACConfiguration`（590-615） | `|=` / `&=~`（5294-5302）；驱动和例程从不设 FES、CST | 链路起来时清 RE/TE → 设 FES/DM/CST → 开 RE/TE |
| `Ethernet_getStatistics(h,&g_nic_mmc)`（859） | 读清寄存器，**累加**到调用者结构（1744-1777） | 全局结构，打开时清零 |
| CPU1：`SysCtl_setEnetClk`、`GPIO_setPinConfig`×17、`Device_bootCM` | 与 C1CFG:82-128、device.c:239-257 相同 | 顺序调整见 §3.1 |

自查中发现并已修正的我自己的问题：(1) MSGRAM 段冲突（§4.2）；(2) `nic_tx_result()` 原来用 32 位序号去比票据里的 28 位序号，约 2^28 帧后（SOEM 级 8000 帧/s 约 9 小时）会全部误报“已失效”，已改为比较低 28 位；(3) 日志行长度上限 200 可能截断每秒摘要，已改 256。

## 7. 发现（供后续参考）

- **CM_FLASH 的 flash 中断向量表不会被烧写**（从 map 推断，未上板验证）：`startup_cm.c` 的 `vectorTableFlash` 不是 const，链接后 `.vftable`（0x00200400，0x140 B）在段分配表里是 `rw-`、init length 0，在 `__TI_cinit_table` 里作为“从 SECTOR2 解压复制到 0x00200400”的记录出现，即运行时往 flash 里“复制”，而 flash 中这块不会被编程。c2k 建过的 TI 例程 `led_ex1_c28x_cm_blinky_cm`（CM_FLASH）的 map 里完全一样。`CM_init()` 把 VTOR 指向这里（cm.c:89），所以 FLASH 镜像里任何中断或 fault 都会跳到擦除值。本探针不用中断，但 DEBUG 构建里 driverlib 的 ASSERT 失败会进 `__error__()` 执行 `bkpt #0`（cm.c:132-138），不接调试器时升级成 HardFault，取到擦除值就是 lockup。**已修复**：探针的 CM_FLASH 改用 `link/cm_probe_flash.cmd`，SOEM 镜像用 `link/cm_soem_flash.cmd`，两者都把 `.vftable` 放进 C0RAM（同一条 cinit 记录在 main() 之前把表建好）；build.py 的 `symbol_ranges` 检查 `vectorTableFlash` 落在 C0RAM（本次两个都在 0x1FFFE400）。是否真能进到 `faultISR` 没有上板验证。
- driverlib 的 ipc.obj 会在 4 块 MSGRAM0 里各占 272 B（只要调用了任何用到 `IPC_Instance` 的函数）。
- 驱动的 3 个 ISR（genericISR 约 1.3 KB）会被链接进来（编译器保留 `interrupt` 函数），但没有任何代码注册或使能它们。
- 默认链接后 CM_RAM 的 S0RAM 已 100%（`.text` 拆到 S1），CPU1_RAM 的 D0/D1 也基本满；继续加代码时 RAM 配置会先满。

## 8. 第一次上板要检查什么

前提：**和正在调试板子的 agent 协调好**；接线按 `research/00_user_topology_update.md` 的“段 2”：J4（CM EMAC）直连 J5（ESC P0），J6 空着，这一段不接局域网。只有这两个镜像时 ESC 没有初始化：J5 的 PHY 大概率靠 RESET_N 内部上拉已经脱离复位、能建链（research/04 §6.2 推断），但 ESC 不会应答，**预期是全部超时**；要看到 WKC=1，CPU1 换成 `ecat_cpu1_esc`。

| 看什么 | 预期 | 不对时说明什么 |
|---|---|---|
| COM 口（115200） | `C1: ecat_cpu1 companion, SYSCLK=200000000 CMCLK=125000000 config=FLASH`，`... flags=0x003F; booting CM from flash sector 0`，`C1: CM released from reset` | 没有任何输出：CPU1 没跑或波特率不对。出现 `C1: WARNING: CM already out of reset ...`：CPU1 启动时 CM 已经出了复位（CPU1 单独重启，或调试器放开了 CM）；这时不脉冲 PHY 复位、沿用握手块，正在运行的 CM 不会被重启，要换 CM 镜像得复位整个芯片（§12 第 13 条） |
| CM 第一行 | `CM 0.00x ecat_cm_probe CM_FLASH built with TI ARM ... v20.2.7.LTS, C2000Ware 26.02.00.00`，`cpu1: flags=0x003f sysclk=200000000 cmclk=125000000 enetclk=100000000 bootmode=2 (heartbeat advancing)`（比修复前晚最多约 0.5 s：要等 CPU1 心跳走一步） | 3 s 后 CPU1 打印 `no CM log after 3 s`：CM 没启动（flash 里没有 CM 镜像，或启动方式不配对）。`EMAC not touched: stale CPU1 handshake ...`：块是旧的（CPU1 伴随固件没在跑）；`... CPU1 clocks differ ...`：CPU1 不是按本构建的时钟配置的 |
| `nic up` 出现前停下 | — | `nic_open failed rc=-9`＝DMA 软复位 20 ms 内没完成，没有 MII 时钟（PHY/引脚）；`rc=-10`＝TSINIT 没完成，ENETCLK 没开；`rc=-11`＝promiscuous 位没写进去。修复前这两种情况是卡死在驱动的忙等里 |
| `phy(open) id=2000:a24x ... sor1=....` | id1=0x2000，id2&0xFFF0=0xA240；SOR1 按 strap 表推算约 0x0FC3（推断） | id 全 FFFF：PHY 地址不是 1、PHY 还在复位/掉电，或 MDIO 没复用 |
| `link up 100 Mbit/s full duplex, AN complete` | J4↔J5 应为 100FD | `BAD_LINK`：对端只给了 10M 或半双工 |
| `clock check: ptp-ipc = N ppm` | |N| 很小（两者同源于 25 MHz，只有测量误差，几十 ppm 以内，推断） | 约 +100 % 或 −50 %：PTP 的 SSINC/addend 配置不对 |
| `listening 10000 ms` → `quiet for 10000 ms: sending ...` | 直连网线上应安静 | `TX stopped: frames received while listening`：J4 接在局域网上——**不要强制发送** |
| 只有本伴随固件时 | `timeout idx=1/2/3`，摘要里 `to` 随 `tx` 增长，`wkc=0` | 与预期一致（ESC 未初始化） |
| 用 `ecat_cpu1_esc` 时 | `reply idx=1 wkc=1 adp=0x0001 data=0x....`；摘要里 `to=0`、`wkc=1`、`late/dup/ecat_other=0` | `dup>0`：回路里不止一个 ESC 或有环路；`ecat_other>0`：有别的主站 |
| RTT | 直连 + store-and-forward，软件 RTT 估计几十 µs 量级（推断，未测） | — |
| `tx_ts=hw` / `hwrtt_avg_us` | TTSE 对非 PTP 帧生效时为 hw | `tx_ts=none`、`tx_ts_missing` 增长：TTSE 不给普通帧打时间戳（待证实的开放问题），只用软件 RTT |
| `rbu`、`miss`、`g_nic_mmc.rxCRCErrorPackets` | 直连时应为 0 | CRC 错多：考虑 `-D ECAT_MII_QUAL_ASYNC=1` 重新构建 CPU1 |
| LED | LED1 1 Hz 闪；LED2 在发送时每帧翻转（5 Hz），否则每 5 s 翻转 | — |
| 示波器（可选） | GPIO105（MDC）约 1.0 MHz | 31 MHz：MDIO 配置没生效 |

调试器里看：`g_probe`（state、guard、sent/received/timeouts、last_wkc、rtt_*、phy_*、ptp_vs_ipc_ppm）、`g_nic_stats`、`g_nic_mmc`；CPU1 侧 `g_cpu1_flags`、`g_cpu1_loops`、`g_cpu1_esc_flags`（ESC 版）。日志环：CM 0x20082000 或 CPU1 0x038000。

## 9. 板子空出来以后：用 c2k 加载/运行（以后的命令，本次没有运行）

c2k 的约束（读 `E:/C2000/README.md` 和 `c2k.py` 源码得到）：`flash`/`run` 只接受 c2k 自己构建并打过戳的 .out，否则要加 `--any-out`；RAM 配置默认不烧，必须显式 `--config`（c2k.py:391）；而 `--config`/`--core` 只能用于单个目标（c2k.py:1084-1085）；裸 .out 不带 `--core` 时一律当作 cpu1（c2k.py:386）。所以**两个裸 .out 不能放在同一条 `run` 里**，RAM 配置也不能走多目标 `run`。因此推荐：

**前置条件（每次运行前）**：确认 J4 已从局域网拔下、只接到从站（段 2：J4 直连 J5），并且已经和正在调试板子的 agent 确认过。镜像里的先听 10 s 只是启发式的辅助判断（§5 第 5 步、§10），不能代替这一步。

**推荐路径：两个 FLASH 配置 + `out/<target>/` 里的 c2k stub + `--any-out`**

```bash
cd E:/C2000
# 烧写 + 运行 + 校验串口输出（run 本身会先烧写；核由配置名推出：CPU1_FLASH→cpu1，CM_FLASH→cm）
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1 E:/C2000/ecat_master/cm/out/ecat_cm_probe \
    --board f28388d --any-out --baud 115200 --uart-seconds 15 \
    --expect "C1: ecat_cpu1 companion" --expect "nic up" --expect "link up 100 Mbit/s full"
# 要 WKC=1 时把第一个目标换成 ESC 版：
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc E:/C2000/ecat_master/cm/out/ecat_cm_probe \
    --board f28388d --any-out --baud 115200 --uart-seconds 15 --expect "reply idx=1 wkc=1"
# 只听串口 / 只校验：
python c2k.py uart --board f28388d --baud 115200 --seconds 20
python c2k.py verify E:/C2000/ecat_master/cm/out/ecat_cpu1 E:/C2000/ecat_master/cm/out/ecat_cm_probe --board f28388d
```

备选：单个裸 .out 分别烧（每条命令一个目标，可以带 `--core`）：
`python c2k.py flash E:/C2000/ecat_master/cm/out/ecat_cm_probe/CM_FLASH/ecat_cm_probe.out --board f28388d --core cm --any-out`，再烧 `.../ecat_cpu1/CPU1_FLASH/ecat_cpu1.out`（`--core cpu1`），然后复位或用 `run` 只跑 CPU1。

在线看变量（会话方式，参考 `E:/C2000/README.md` §1 Debug session）：
```bash
python c2k.py debug start --board f28388d
python c2k.py debug connect --board f28388d
python c2k.py debug open core=cm --board f28388d
python c2k.py debug symbols file=E:/C2000/ecat_master/cm/out/ecat_cm_probe/CM_FLASH/ecat_cm_probe.out --board f28388d
python c2k.py debug eval expr=g_probe.received --board f28388d
python c2k.py debug eval "expr=g_probe.ctrl.tx_mode = 0" --board f28388d        # 只听
python c2k.py debug read loc=0x20082000 count=264 bits=32 --board f28388d       # 日志环
python c2k.py debug stop --board f28388d
```
（`connect` 会经 GEL 复位 CPU1，用来“看正在跑的程序”时注意这一点；debug 会话占用期间 flash/scan 会返回 BUSY。）

RAM 配置（CPU1_RAM + CM_RAM）：c2k 的多目标 `run` 走不了（不能对多个目标给 `--config`），只能用 debug 会话手工 `load` 两个 RAM 镜像（先把 CM_RAM 镜像装进 CM 的 S0..，再让 CPU1_RAM 从入口运行去启动 CM）。CM 在被 CPU1 释放复位之前能否连上并装载，取决于 GEL/c2k 会话的行为，**我没有验证**；需要 RAM 调试时更稳妥的做法是以后把这两个 target 包装成真正的 c2k/CCS 工程，或在 CCS GUI 里操作。

## 10. 没有验证的东西 / 风险

- 没有任何硬件运行：EMAC 初始化顺序、PHY 地址/strap、MDC 频率、FES/CST 的实际效果、TTSE 是否给普通帧打时间戳、MISS/MTL 溢出计数器是否读清（代码按 DWC EQoS 文档假定读清，若不是，`rx_dma_missed/rx_mtl_*` 会多算）、RTT 数值、日志链路，全部只是编译 + 读源码。
- MII 输入脚的 GPIO qualification（同步 vs ASYNC）是开放问题，默认保持 TI 的做法。
- 发送安全门是启发式的：只靠“10 s 内有没有收到帧”判断是否直连。评审修复前 MAC 的地址过滤是驱动默认值，组播和发给别的 MAC 的单播在硬件里就被丢掉，安全门实际只能看到广播（评审者在这个局域网上被动抓包实测：3 s 窗口约 5 %、5 s 窗口约 3 % 的时间里一个广播都没有，见 §12 第 1 条；不是本次修复时测的）；现在 MAC 是 promiscuous，窗口也加长到 10 s。接在一个恰好安静 10 s 的局域网上仍可能误判；所以最终安全仍取决于接线（段 2 直连）。
- `cm/cpu1_esc/` 由并行 agent 维护，`ecat_cpu1_esc` 只是把它原样编进来；它的正确性不在本任务审查范围内。
- 没有主机 C 编译器，`cm_vsnprintf`、帧构造/匹配逻辑没有做主机端单元测试，只经过编译（含 `-O2 --strict`）和人工审查。
- CM_FLASH 的 flash 向量表问题（§7）是从 map 推断的。

## 11. SOEM v2.0.1 移植（port `f2838x_cm`）与应用 `cm_slaveinfo`

状态（2026-12-09）：编译、链接通过（armcl 20.2.7，`--strict` 下 0 warning / 0 error）；port 中与 SOEM 打交道的部分和应用逻辑在 LubanCat 上做了主机验证（§11.5）。**没有在 CM 上运行过。** 上游分离、接口契约和升级步骤见 `soem_port/UPSTREAM.md`，本节只讲设计、用量、上板顺序和风险。

### 11.1 构建

```bash
cd E:/C2000/ecat_master/cm/build
C:/Python314/python build.py                                   # 默认目标里已经包含两个 SOEM 镜像
C:/Python314/python build.py ecat_cm_slaveinfo ecat_cm_slaveinfo_only --strict   # 增量构建也算上次的 warning（§12 第 5 条）
C:/Python314/python build.py ecat_cm_slaveinfo --opt off       # 调试变体（默认是 -O2）
cd ..
C:/Python314/python -I soem_port/tools/check_packed_codegen.py   # armcl 对 packed 结构的代码生成
C:/Python314/python -I soem_port/tools/map_budget.py out/ecat_cm_slaveinfo/CM_FLASH/ecat_cm_slaveinfo.map
C:/Python314/python -I soem_port/tools/test_upstream_candidate.py # 把 port 放进上游的导出副本，用上游 CMake + Ninja + armcl 构建
```

| 目标 | 内容 | 配置 |
|---|---|---|
| `ecat_cm_slaveinfo` | 从站列表 → SAFE-OP → OP → 1 ms 周期，统计在 `g_ecat` | 只有 CM_FLASH |
| `ecat_cm_slaveinfo_only` | 同上，加 `-DCM_SLAVEINFO_ONLY=1`：只列出从站，不进 OP，不跑周期 | 只有 CM_FLASH |
| `ecat_cm_master` | 同 `ecat_cm_slaveinfo`，加 `APP_ID_POLICY=2 APP_ECHO_CHECK=1 APP_DC=1`：身份不符拒绝 OP、过程数据回显检查、DC（§14） | 只有 CM_FLASH |

- 没有 CM_RAM 配置：代码（-O2 约 51 KB）、SOEM 上下文（31.8 KB）、IOmap（4 KB）、NIC 缓冲（15 KB）、栈（4 KB）加起来超过 CM 全部约 94 KB RAM。
- 和 C2000Ware 工程的偏差（都写在 `build/targets.py`）：
  - `--opt_level=2`（C2000Ware 是 off，`--opt off` 可以切回）；
  - SOEM、port、应用三组加 `--c11`；
  - 只对上游那一组压制 #190、#515；
  - 栈 4096，heap 0；
  - 链接文件 `link/cm_soem_flash.cmd`（派生自 `2838x_FLASH_combined_sxram_lnk_cm.cmd`；改动及原因写在文件头），外加原来的 `link/cm_ecat_sections.cmd`。
- 每次构建，gen 步骤都会运行 `soem_port/tools/gen_ec_options.py`。它检查 `third_party/SOEM` 是否干净、是否在 pin 的 commit 上，然后从上游模板生成 `out/<target>/CM_FLASH/gen/soem/ec_options.h`；生效的选项值和上游 commit 记进 `build_manifest.json` 的 `gen.ec_options`。
- 配对的 CPU1 镜像不变：`ecat_cpu1`（不初始化 ESC）或 `ecat_cpu1_esc`（另一个 agent 写的 ESC 初始化，28388 自己的 ESC 才会作为从站出现）。

build.py 的改动：
- 支持 target/group 级的 `opt`；
- gen 步骤支持 `always`（每次都跑）和 `record`（把生成器的 JSON 记进 manifest）。

另外给 `cm_common/cm_log.c` 加了 `cm_vlogf()` 和 `cm_log_pending()`，`cm_logf()` 改为调用 `cm_vlogf()`，行为不变；探针镜像重新构建过，仍是 0 warning。

### 11.2 设计

```
cm_slaveinfo/ecat_app.c (平台无关) ──ecx_*──> third_party/SOEM/src (原样)
        │                                    ├─osal.h──> soem_port/osal/f2838x_cm/osal.c ──> IPC 计数器 (driverlib_cm)
        │ app_log/app_log_flush/             └─nicdrv.h─> soem_port/oshw/f2838x_cm/nicdrv.c
        │ app_background                                     └─oshw_mac.h─> oshw_mac_f2838x_emac.c ──> nic/nic_cm.c ──> EMAC + DP83822 (J4)
cm_slaveinfo/main_cm.c (CM_init、CPU1 握手、日志环、LED2、EMAC 维护)
```

- **单上下文、全轮询、不开中断。** 所有 SOEM 调用都在 `main()` 里。osal 的 mutex 是空操作，所以这套代码**不能**直接放进中断里调用（research/02 的 B 阶段要另做）。误用会被计数：在异常/中断上下文里加锁，或对已持有的 mutex 再加锁，`osal_f2838x_cm_mutex_misuse()` 加 1，`main_cm.c` 的后台会记一行日志（只计数，不阻止）。
- **时基**：64 位 IPC 计数器（SYSCLK）。`main_cm.c` 用 CPU1 在握手块里写的 `sysclk_hz` 调 `osal_f2838x_cm_set_counter_hz()`。在这之前和探针一样做 `cm_log_cpu1_check()`：握手块有效、**心跳在前进**、三个标志齐、CMCLK/ENETCLK 与本构建一致；不满足就不碰 EMAC，反复复查（§5 第 2 步）。
- **向量表**：`cm_soem_flash.cmd` 把 `.vftable` 放进 C0RAM。原因：在 flash 里它是一个从未被编程的 cinit 复制目标（见 §7）。放进 RAM 后，fault 至少能进到 `startup_cm.c` 的 `faultISR`。这一点是从 map 推断的，没有上板验证。
- **EMAC 胶水**（`soem_port/oshw/f2838x_cm/oshw_mac_f2838x_emac.c`）：
  - `oshw_mac_init()`：调 `nic_open()`（MII，PHY 地址 1，MDIO CR=5 约 1 MHz，promiscuous 但只交出 0x88A4，只通告 100FD）；
  - 等链路，最多 6 s，`nic_link_update()` 会同时设置 FES/DM/CST；链路必须是 100M 全双工；
  - 先听 10 s：期间收到任何帧（promiscuous，所以组播和发给别的 MAC 的单播也算；RX 环满和 MTL/DMA 丢帧也算），就拒绝发送，`ecx_init` 失败。只是启发式判断，防不住恰好安静的局域网；运行守卫也拦不住 `ecx_config_init` 开头几毫秒内的那串广播写，真正起作用的只有这个先听窗口和接线；
  - 链路建立后读一次 PHY ANLPAR，记在 `g_oshw_mac_emac.phy_anlpar`（只记录不判断，见 §12 第 3 条）；
  - 运行中收到任何非 EtherCAT 帧，立即停止发送（守卫）；
  - TX 两个槽都忙时，最多等 500 µs；连续 4 次等不到空槽，或出现 DMA 致命总线错误（`g_nic_stats.dma_fbe`），进入 `OSHW_MAC_ST_DMA_ERROR`（`dma_error` 1 = FBE，2 = TX 卡住），之后每次发送立即失败，不再每帧空转 500 µs。没有自动恢复（需要重新 `nic_open()` 并重新先听）。
  - 网卡自己的 MAC 地址用 02:00:00:00:28:38，只影响目的地址过滤。帧里的源 MAC 是 SOEM 的 `EC_PRIMARY_MAC`（01:01:01:01:01:01），和 Linux 版 SOEM 相同。
  - 状态和控制都在 `g_oshw_mac_emac`。`force_tx=1` 会跳过两道检查，接在局域网上时绝对不要用。
- **应用流程**（`g_ecat.state`）：
  1. INIT：`ecx_init("emac0")`；
  2. CONFIG：`ecx_config_init`；`ecx_config_map_group` 映射到 4 KB 的 IOmap（返回值大于 IOmap 就停下，因为 SOEM 自己不检查越界；`nsegments == 0`，即过程数据放不进 `EC_MAXIOSEGMENTS` 个帧被 SOEM 禁用，也停下；每周期需要的帧数 `nsegments`（有 BlockLRW 从站时 +1）超过 `EC_MAXBUF` 也停下）；`ecx_configdc`；
  3. SAFEOP：`ecx_statecheck(SAFE_OP, 3×EC_TIMEOUTSTATE)`；
  4. LISTED：`ecx_readstate` 后打印从站列表（名字、Man/ID/Rev、状态和 AL 状态码文本、输出/输入位数、DC、传播延迟、站地址、端口、邮箱），并复制进 `g_ecat.slave[1..8]`；
  5. 仅 slaveinfo 模式：这时 `ecx_close` 后结束（state 8）。完整模式：做一次过程数据往返 → 写 OP → 最多 10 轮（往返 + statecheck）；
  6. CYCLIC：进入周期循环；
  7. `g_ecat.ctrl.stop=1` 时：全部写 INIT → statecheck → readstate → `ecx_close`（state 7）。
- **周期循环**（polled deadline）：
  - 在固定的时间网格上忙等截止时刻，到点后 `ecx_send_processdata` → `ecx_receive_processdata(rx_timeout_us=500)`；
  - 统计：WKC 错误、连续错误最大长度、丢帧（wkc<0）、错过的截止时刻（overrun，跳过并计数，不累积漂移）、起点相对截止时刻的迟到量（min/avg/max + 对数直方图 `lat_hist`）、相邻周期间隔与周期的偏差（`per_err_min/max`）、发送+接收耗时（`exec_*`，近似 RTT）、DC 时间；
  - 后台工作只在离截止时刻还有 ≥400 µs 时才做，每 100 ms 一次：`oshw_mac_emac_service()`（读 PHYSTS，一次 MDIO 约 64 µs）、心跳、LED2 1 Hz、每秒一次 MMC 计数和一行日志摘要；
  - WKC 不对时做 `check_state()`：沿用 simple_ng 的逻辑（ACK SAFE-OP+ERR、SAFE-OP→OP、重配置、恢复丢失的从站），另加一条：从站断电重启后站地址丢失时，先 `ecx_recover_slave` 再 `ecx_reconfig_slave`。这一步是**阻塞**的，可能要几百 ms 到几 s，期间周期停止，计入 overrun；
  - `g_ecat.ctrl.write_outputs=1` 会把一个 16 位计数器写到输出字节 0..1。只能对测试从站用。
- **日志**：通过 MSGRAM 日志环，由 CPU1 从 SCIA 发出。打印从站列表这类突发输出时，`app_log_flush()` 最多等 300 ms，让 CPU1 读走，避免整条被丢掉。

### 11.3 RAM / flash 用量（`ecat_cm_slaveinfo` CM_FLASH，-O2，来自评审修复后重编的 .map；`soem_port/tools/map_budget.py` 可以重新生成，结果也保存在 `out/<target>/CM_FLASH/budget.txt`）

| 区域 | 用量 / 容量（字节） | 内容 |
|---|---|---|
| SxRAM（S0–S3 合并） | 39 452 / 63 480 | `.bss` 39 228：SOEM 上下文 `s_ctx` **31 816**（`EC_MAXIOSEGMENTS` 4→3）、IOmap 4 096、`g_ecat` 760、driverlib `Ethernet_device_struct` 612 + 描述符 512、NIC 包描述符等；`.data` 208；`.sysmem` 16（heap 0，链接器最小值）。**剩余约 24 KB** |
| E0RAM | 15 360 / 16 383 | EMAC DMA 缓冲：RX 8×1536 + TX 2×1536 |
| C1RAM | 4 096 / 8 191 | 栈 |
| C0RAM | 690 / 8 191 | `.TI.ramfunc` 370 + `.vftable` 320 |
| MSGRAM | CM→CPU1 1 328、CPU1→CM 336、CM↔CPU2 各 272 | 日志环 1 056 + 握手 64；其余是 driverlib ipc.obj 的队列 |
| flash | `.text` 52 044（sector 4）、`.const` 20 876（sector 1–2）、`.cinit` 128 + ramfunc 加载像 370（sector 0） | 合计约 73 KB / 512 KB |

按模块分（代码 / 只读 / 读写，字节）：
- SOEM 上游：22 749 / 20 474（`ec_print` 的字符串表）/ 144
- port：2 874 / 6 / 212
- 应用：5 155 / 0 / 36 688
- NIC + 日志：4 194 / 0 / 17 651
- C2000Ware：9 458 / 136 / 2 624
- TI RTS：8 295 / 257 / 4（其中 `_printfi` 4.8 KB，因为 `ec_config.c:403` 的 `snprintf`）

仅 slaveinfo 的镜像，代码少约 4.3 KB（48 329 对 52 725），RAM 相同。

改选项会怎样影响 RAM：每增加一个从站，`EC_MAXSLAVE` +1 约 408 B；`EC_MAXBUF` +1 约 3 KB；`EC_MBXPOOLSIZE` +1 约 1.5 KB（research/02 §4.3）。SxRAM 剩余约 24 KB，所以 `EC_MAXBUF=8` 加 `EC_MBXPOOLSIZE=8` 这组（research 里的 B 阶段推荐值）还放得下。

### 11.4 和黄金抓包对比：前几帧应该是什么样

黄金抓包 `lubancat/pcap/soem_slaveinfo_map.pcap` 由另一个 agent 录制：上游 Linux SOEM v2.0.1，CMake 默认选项，`slaveinfo ecm0 -map`，对象是 esc_sim 的 2 个从站。用 `soem_port/test/host/pcap_dgrams.py dump` 解码后，主站最开始发出的请求依次是：

| # | 数据报 | 来源（`src/ec_config.c`） | 含义 |
|---|---|---|---|
| 1 | BWR 0x0103 len 1 = 00 | :67 | 忽略 alias |
| 2–3 | BWR 0x0120 len 2 = 0x0011（两次） | :69-71 | 所有从站 → INIT + ACK |
| 4 | BRD 0x0000 len 2 | :72 | 数从站个数：WKC = 从站数；数据 = ESC 类型/版本按位或（模拟器返回 0x0304） |
| 5 | BWR 0x0101 = 00 | :97 | 端口 loop 设为自动 |
| 6 | BWR 0x0200 = 0x0004 | :99 | ECAT 事件屏蔽 |
| 7 | BWR 0x0300 len 8 = 0 | :100 | 清 RX 错误计数 |
| 8 | BWR 0x0600 len 48 = 0 | :101 | 清 FMMU 0–2 |
| 9 | BWR 0x0800 len 32 = 0 | :102 | 清 SM 0–3 |
| 10–14 | BWR 0x0981、0x0910(4)、0x0920(12)、0x0930=0x1000、0x0934=0x0C04 | :104-112 | 复位 DC |
| 15–16 | BWR 0x0103、0x0120=0x0011 | :114-116 | 再做一次 alias / INIT |
| 17– | BWR 0x0500 = 02、= 00 …，然后逐个从站 APWR 站地址、读 SII | :118- | EEPROM 交给主站 |

以太网头：目的 ff:ff:ff:ff:ff:ff，源 01:01:01:01:01:01，类型 0x88A4。返回帧的源地址首字节被 ESC 改成 03。

数据报的 index 字节就是 SOEM 的缓冲下标，从 1 开始循环：EC_MAXBUF 为 16 时是 1..15、0；cm8 为 4 时是 1、2、3、0。CM 镜像发出的帧和 LubanCat 上**用同一组选项**构建的 Linux SOEM 发出的应当逐字节相同。唯一的区别是 CM 的 EMAC 会把短帧补到 60 字节并加 FCS（veth 上的帧不补齐），数据报本身不受影响。

实测（主机验证 T2/T3，详见 `soem_port/UPSTREAM.md` §9）：
- port 的 nicdrv 和上游 nicdrv 发出的 342 个不同请求帧完全相同，4 轮测试每轮都是如此。原始序列（包括下标和每次轮询）有时逐帧相同；不同时只差在 EEPROM busy / AL 状态的轮询次数，因为 port 是忙等轮询，上游是 `ppoll` 50 µs；
- 和上面这份黄金抓包比较，合并后同样相同；
- 应用的仅 slaveinfo 模式，到从站列表为止都和上游 slaveinfo 相同。

### 11.5 主机验证（LubanCat，T0–T4 全部 PASS）

`soem_port/test/host/run_host_tests.sh` 在 LubanCat 上自建两个 netns（`cmpm`/`cmps`，veth `cmpm0`↔`cmps0`），从站用现成的 esc_sim（2 个），结束后把 netns 删掉。没有碰 end0。

| 测试 | 内容 | 结果 |
|---|---|---|
| T0 | 选项生成器对比真实 CMake 的 `configure_file` | 逐字节相同（默认值和 cm8 两套） |
| T1 | osal 单元测试（真实 osal.c，假的 IPC 计数器/PRIMASK） | 0 失败 |
| T2 | 上游 slaveinfo，分别链接上游 nicdrv 和 port nicdrv，比较帧 | 相同 |
| T3 | `ecat_app.c` 跑 5000 个 1 ms 周期 | WKC 全部等于 6，0 错误，0 overrun |
| T4 | 中途停掉并重启模拟器（从站断电重启） | 检测到丢失（两轮分别 510、552 次 WKC 错误），每轮恢复 2 次，WKC 回到 6 |

结果在 `soem_port/test/host/results/`。注意：主机上的时间数字（例如 exec 平均约 15 µs、最大约 270 µs）是 Linux + veth 的，**不能**当作 CM 的预期值。

应用功能的测试 T5（身份检查）、T6（回显）、T7（DC）见 §14.5；CPU1 过程数据接口的测试 T8、T9 见 §15.8。

### 11.6 第一次上板的顺序（本次没有执行；必须先和正在调试板子的 agent 协调）

接线：按 `research/00_user_topology_update.md`。
- 串链方案：把链头线从 Zynq PS 拔下，插到 28388 **J4**；链路为 J4 → F28P65 P0(IN) → F28P65 P1(OUT) → 28388 J5(P0)，J6 空着。
- 或者用段 2：J4 直连 J5。
- **J4 绝不接局域网。** 胶水的先听 10 s（promiscuous）只是启发式的辅助判断：一个恰好安静 10 s 的局域网仍会被当成直连，然后 `ecx_config_init` 的广播写（0x0120 AL control、清 FMMU/SM、复位 DC）就会发进局域网。安全只能靠接线保证。
- **运行下面任何命令之前**：确认 J4 已从局域网拔下、只接到从站，并且已经和正在调试板子的 agent 确认过。

1. **CPU1 用 `ecat_cpu1_esc`，CM 用 `ecat_cm_slaveinfo_only`**（只读信息，不进 OP）。CPU1 选 ESC 版，28388 自己的 ESC 才会应答。以后可以用的 c2k 命令（本次没有运行）：
   ```bash
   cd E:/C2000
   python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc E:/C2000/ecat_master/cm/out/ecat_cm_slaveinfo_only \
       --board f28388d --any-out --baud 115200 --uart-seconds 30 --expect "slave(s), expected WKC" --expect "slaveinfo done"
   ```
   COM 口上预期依次出现：
   - `CM x.xxx ecat_cm_slaveinfo_only CM_FLASH built with TI ARM ... v20.2.7.LTS`
   - `cpu1: flags=0x...`
   - `SOEM slaveinfo-only: ecx_init("emac0"), context 31816 bytes, IOmap 4096 bytes, EC_MAXSLAVE 9 EC_MAXBUF 4`（`EC_MAXIOSEGMENTS` 4→3 之后的值，当前 map 里 `s_ctx` = 0x7C48；以前这里写的 31824 是 4 段时的值）
   - 链路建立并先听 10 s 之后：`N slave(s), expected WKC ...`，每个从站 4 行
   - `slaveinfo done`
   - `emac: state 5 ...`
   - `ecat_app_run returned 0 ...`

   出问题时按下表判断：

   | 现象 | 说明什么 |
   |---|---|
   | `EMAC not touched: no CPU1 handshake ...` / `stale CPU1 handshake ...` / `CPU1 clocks differ ...`（每 5 次复查记一行） | CPU1 镜像不对、还没运行、停在断点上，或时钟配置和本构建不一致。CM 不碰 EMAC，一直复查 |
   | `ecx_init failed`，`emac: state 1 nic_rc -9` / `-10` / `-11` | 没有 MII 时钟 / 没有 ENETCLK / promiscuous 位没生效（§8） |
   | `ecx_init failed`，`emac: state 1 nic_rc -4` | PHY ID 读不到（地址或 strap 不对，或 PHY 还在复位） |
   | `state 2` | 6 s 内没有链路（检查线缆和对端） |
   | `state 3` | 链路不是 100M 全双工 |
   | `state 6 guard 1 (quiet rx N)` | 先听期间收到了帧：J4 在局域网上，或者有别的主站。**不要**设 `force_tx` |
   | `state 7 ... dma_error 1/2` | DMA 致命总线错误 / TX 卡住；发送已停，需要复位 CM |
   | `process data does not fit ...` / `process data needs N frames per cycle ...` | 过程数据超过 `EC_MAXIOSEGMENTS` 段 / 每周期帧数超过 `EC_MAXBUF`，应用停下（以前会带着错的 expected WKC 空转） |
   | `no slaves found` | ESC 没有初始化（CPU1 用的是不带 ESC 的镜像），或者链路中断 |
   | Man/ID 显示 0xFFFFFFFF、从站停在 INIT 或 PRE-OP | SII EEPROM 是空白的（research/04 的 S2 状态），硬件层面是预期的；写 EEPROM 是另一个任务 |

   调试器里看这些变量：
   - `g_ecat`：`state`、`slavecount`、`slave[1..]`、`expected_wkc`；
   - `g_oshw_mac_emac`：`state`、`guard_why`、`quiet_rx`、`link_*`、`tx_*`；
   - `g_nic_stats`：`rx_filtered` 应为 0，`rx_err_*`、`rx_rbu`；
   - `g_nic_mmc`；
   - 日志环在 CM 0x20082000。
2. **列表正确后，CM 换成 `ecat_cm_slaveinfo`。** 预期看到 `all slaves OP`，之后每秒一行 `cyc N wkc E/E err 0 noframe 0 overrun 0 lat a..b ns exec c..d ns per e..f ns`。
   - 用调试器看 `g_ecat.cycles`、`wkc_errors`、`wkc_noframe`、`overruns`、`lat_max`、`lat_hist[]`、`exec_min/max`（近似 RTT）、`per_err_min/max`。
   - 预期值（**推断**，未测）：直连 1–2 个 ESC、60 字节帧时，`exec` 应在几十 µs 量级，`lat_max` 是 µs 级。如果从站没有 PDO（例如 SII 空白），expected WKC 可能是 0，那时周期统计没有意义。
3. **停止**：调试器写 `g_ecat.ctrl.stop = 1`，从站回到 INIT，NIC 关闭。
   - 用调试器暂停 CM 会让周期中断，处于 OP 的从站会因为 SM watchdog（常见 100 ms）进入 SAFE-OP+ERR。恢复运行后，`check_state` 会 ACK 并重新请求 OP，这属于预期现象。
4. 需要单步调试时，用 `build.py ecat_cm_slaveinfo --opt off` 重新构建，烧录方式不变。

### 11.7 已知风险 / 没有验证的

- **CM 上一行都没运行过。** 以下各项全部只编译过或只读过源码：IPC 计数器的实际速率（取 CPU1 报告的 SYSCLK）、osal 换算（只在主机上用假计数器测过）、EMAC 胶水（等链路、先听、守卫、TX 等槽）、`nic_cm.c` 本身（见 §10）、`.vftable` 放进 C0RAM 之后 fault 向量是否真的有效、flash 镜像能否启动。
- **单上下文的限制**：
  - `check_state()`、`ecx_reconfig_slave()` 是阻塞的，期间没有周期，会被计为 overrun；
  - OP 期间不能做阻塞的 SDO（`EC_TIMEOUTRXM` 700 ms）；
  - mutex 是空操作，不能在中断里调用 SOEM（误用只会被计数，见 §11.2）。
  - 要做到 OP 中也能做 SDO、并且没有抖动，需要 research/02 §7.3 的 B 阶段：定时器中断 + `ecx_mbxhandler` + 把 BASEPRI 当作 mutex。（已做，见 §16：中断 + BASEPRI；邮箱在主循环里用阻塞调用，没有用 `ecx_mbxhandler`。）
- **抖动**：周期靠轮询驱动。后台工作只在有 ≥400 µs 余量时做，但日志格式化和 MDIO 仍然占用 CPU；`check_state` 会打乱周期。CM 上的抖动必须实测。
- **DC**：`ecat_cm_slaveinfo` 只调 `ecx_configdc`，没有开 SYNC0，也没有做漂移补偿。现有接线下两个 28388 PHY 共用一个晶振，F28P65 有独立晶振。静态漂移补偿、SYNC0 和主站 PI 在 `ecat_cm_master`（`APP_DC=1`）里，见 §14.4。
- **选项上限**：最多 8 个从站；PDO 条目超过 0x40 个时，SII 里多出的部分读不到；IOmap 4 KB，超出时只在映射之后才能发现。E0RAM 已用 94%，NIC 只有 2 个 TX 槽。
- **从站内容未知**：两块板的 SII EEPROM 内容和 F28P65 上运行的固件都不归本任务管理，从站能走到哪个状态、有没有 PDO，都不确定。
- **测试边界**：主机测试用的是上游的 `osal/linux`，不是本 port 的 osal；EMAC 胶水在主机上被 rawsock 替代。主机上的时序数字没有参考价值。
- **许可**：SOEM 是 GPLv3 或商业许可。只要镜像里链接了 SOEM，对外分发时整个 CM 固件都受此约束（research/02 §8）。

## 12. 评审修复记录（2026-12-09）

范围：只改了 `cm/` 下我们自己的文件。C2000Ware、`third_party/SOEM`、c2k.py 都没动；没有碰板子、调试器、COM 口。下面所有修复都只编译、链接过；主机上能测的部分在 LubanCat 上测过（§12.3）。**没有上板验证。**

用户要求移植层和上游分开，这次照此执行：所有改动都在 port、NIC、应用和构建层。SOEM 上游仍是 0 个 patch，`git -C third_party/SOEM status --porcelain` 为空。

### 12.1 评审确认的问题

1. **MAC 地址过滤保持驱动默认，先听后发和运行守卫看不到组播、也看不到发给别的 MAC 的单播。** 三条评审意见说的是同一个缺陷，合并处理。
   - `nic/nic_cm.c`：`nic_open()` 在 `Ethernet_getHandle()` 之前设置 `cfg->macFilterConfig.promiscuousMode`，getHandle 会在 ethernet.c:1886-1887 把它写进 MAC_PACKET_FILTER.PR。
     - getHandle 之后读回核对，不对就返回新错误码 `NIC_ERR_FILTER`(-11)。
     - 开关是 `nic_config_t.rx_promisc`，占用原来的 `reserved` 字节，结构布局不变；`nic_default_config()` 默认 1。
     - `nic_recv()` 的 0x88A4 EtherType 过滤不变：交给 SOEM 和探针的仍只有 EtherCAT 帧，其余帧计入 `rx_filtered`。
     - 这和上游 linux nicdrv.c:166 的 IFF_PROMISC 一致。
     - 顺手删掉了从没用过的 `extern Ethernet_setMACPacketFilter` 声明。
   - 先听窗口加长到 10 s：`OSHW_MAC_EMAC_QUIET_MS` 从 3000 改为 10000，`PROBE_QUIET_MS` 从 5000 改为 10000。
   - 计数补全：胶水的 `emac_rx_total()` 和探针的 `rx_total()` 都加上 `rx_rbu`、`rx_dma_missed`、`rx_mtl_missed`、`rx_mtl_ovf`。胶水的先听循环大约每 1 ms 调一次 `nic_service()`，读出这几个读清计数器。
   - 文档改了这些地方：
     - 本 README §5、§6、§10、§11.2、§11.6；
     - `oshw_mac_f2838x_emac.h` 文件头。现在写明：“收到任何一帧”依赖 promiscuous；这仍然只是启发式判断；运行守卫拦不住 `ecx_config_init` 开头的那串广播写。
     - §9、§11.6 的命令前加了前置条件：J4 已从局域网拔下，并且已和调试板子的 agent 确认。
   - 评审给出的本局域网数据：评审者在 LubanCat 上非混杂、被动抓包测得，不是这次修复时测的。
     - 只看广播（修复前安全门实际能看到的）：3 s 窗口约有 5 % 的时间一帧都没有，5 s 窗口约 3 %。
     - 算上组播：3 s 窗口约 2.5 %；10 s 窗口在 118 s 的样本里是 0。
     - 所以 promiscuous 加 10 s 只是降低误判概率，不是保证。

2. **CPU1 握手块没有新鲜度检查。**
   - `cm_common/cm_log.c` 新增两个函数：
     - `cm_log_cpu1_alive(timeout_ms)`：握手块有效，并且 `heartbeat` 在超时之内变化过。等待用 `DEVICE_DELAY_US` 数 CPU 周期，不依赖块里可能已经过时的 sysclk。
     - `cm_log_cpu1_check()`：按顺序检查块有效、心跳在走、三个标志齐全、时钟一致（第 7 条），通过返回 NULL，否则返回原因。
   - `main_cm.c` 和 `probe_main.c` 在碰 EMAC 之前调用它，超时 1.5 s（CPU1 心跳周期约 500 ms）。
     - 检查不通过就不调 `nic_open()`，记下原因，大约每秒复查一次，不再 idle_forever。
     - CPU1 停在断点上时，恢复运行后 CM 会自己继续。
   - 日志状态：
     - `cm_log_init()` 不再沿用块里的 `LOG_PUMP`，`s_pump` 初始为 0。
     - 心跳确认之后，`cm_log_attach()` 才打开日志泵。
     - 如果 CPU1 在这期间写了新的握手块（nonce 变了），先把 `head` 对齐到 `log_tail`，再更新 `nonce_seen`。
   - `nic_open()` 自己加了两道有超时的时钟检查：
     - MII 时钟：调用 `Ethernet_initInterface()` 之前，按驱动的顺序开时钟、写 CTRLSTS、做外设复位，再写 `DMA_MODE.SWR`，最多等 `NIC_CLK_PROBE_US`（20 ms）让它自清。不清就返回 `NIC_ERR_NO_MII_CLK`(-9)。
     - ENETCLK：PTP 设置之前写 TSENA、把更新寄存器清零、置 TSINIT，同样最多等 20 ms。不清就返回 `NIC_ERR_NO_PTP_CLK`(-10)。
     - 这样驱动里那几处无超时的忙等（ethernet.c:3147-3160、4150-4163、4283-4289）只会在时钟已经证明存在之后才执行。
   - 没做：评审提到的可选方案，把 nonce 放进 IPC 寄存器做确定性检查。原因是没核实那个寄存器在 XRSn 之后是否清零。

3. **ANLPAR 检查：只记录，不强制。** 这是第 1 条里另一条评审意见建议的确定性检查。
   - 现在的做法：`oshw_mac_init()` 链路建立后读一次 PHY ANLPAR，存进 `g_oshw_mac_emac.phy_anlpar`，`main_cm.c` 的 `emac:` 状态行会打印出来。
   - 为什么不强制：J4↔J5 直连时，对端 ESC 的 PHY 通告什么还没有实测。如果它也通告 10BASE-T，强制拒绝就会挡掉已经上板验证过的直连（`hw/run1`）。等上板看到实际值再决定。

4. **探针默认 `PROBE_TX_MODE` 没改，仍是 1。** 那条高严重度意见里有一个可选建议：默认改成 0。没采纳，因为另一个 agent 的上板流程（`hw/run1`）依赖探针自动发送（受守卫限制）。

5. **`--strict` 和 build_manifest 只统计本次重编的文件。**
   - `build/build.py` 的编译：
     - 每次编译成功后，先写 `<obj>.diag.json`（诊断计数加编译器原文），再写 `.cmd.json` 签名。
     - 对象 up to date 时读 `.diag.json`：计数加回结果，缓存的编译器输出带 `(cached)` 标记写进 build.log。
     - 没有 `.diag.json` 或读不了，就重编。
   - 链接也一样，用 `.link.diag.json`。
   - `--strict` 下，自己的对象有 warning 就不写签名，下次一定重编、再报一次。“失败一次以后原样再跑就通过”的问题也就没有了。
   - manifest 新增 `compiled`、`reused`、`object_status`（每个对象是 compiled 还是 reused）、`link_fresh`；摘要行也打印 compiled/reused。
   - 自测（实际运行过）：
     - 给一个对象的 `.diag.json` 人为写进 1 个 warning，不加 `--rebuild` 跑 `--strict`；
     - 结果：0 个文件重编，报告 `warnings=1` 和 `--strict: 1 warning(s) in our own sources`，退出码 1；
     - 之后用 `--rebuild` 恢复。

### 12.2 评审未独立核实的意见（我逐条对照源码核过，都成立，都已修）

6. **DMA 致命总线错误，或 TX 描述符卡住之后，没有恢复，也不通知上层。**
   - 胶水新增状态 `OSHW_MAC_ST_DMA_ERROR`(7) 和字段 `dma_error`。
   - 两种情况会进入这个状态：
     - `g_nic_stats.dma_fbe != 0`，send 和 service 里都检查；
     - 连续 `OSHW_MAC_EMAC_TX_STALL_MAX`（4）次发送都等不到空槽。
   - 进入后每次发送立即失败，不再每帧空转 500 µs。
   - 没做自动恢复：恢复要重新 `nic_open()` 并重新先听，放在周期里做不合适。README §11.2、§11.6 写明要复位 CM。

7. **CM 没有核对 CPU1 握手块里的时钟。** `cm_log_cpu1_check()` 现在要求：
   - `cmclk_hz == CM_CLK_FREQ`（125 MHz，cm.h:57）。DEVICE_DELAY_US 和 MDIO CR=5 的选择都依赖它。
   - `enetclk_hz == NIC_PTP_REF_HZ`（100 MHz，新定义在 nic_cm.h）。SSINC 10/20 ns 以它为前提。
   - `sysclk_hz` 在 10–400 MHz 之间。时基按它换算，所以不要求正好是 200 MHz。
   - 不一致就不碰 EMAC，并把这三个值写进日志。

8. **EC_MAXBUF=4 与 EC_MAXIOSEGMENTS=4 之间没有余量。**
   - 核实了两处：ec_main.c:2559-2639，有 BlockLRW 时先发 LRD 再发 LWR，最多 nsegments+1 帧；ec_main.c:2456-2466，pushindex 超出 EC_MAXBUF 时静默丢弃。
   - 选项文件里 `EC_MAXIOSEGMENTS` 从 4 改为 3。
     - 3 段最多装 1466 + 2×1486 = 4438 B，仍大于 4 KB 的 IOmap。
     - `EC_MAXBUF` 不变，所以帧里的 index 序列和主机测试、黄金抓包一样。
     - 顺带改正了 EC_MAXBUF 那句注释。
   - `ecat_app.c` 映射之后检查：`nsegments + (blockLRW ? 1 : 0) > EC_MAXBUF` 就停下。
   - **没有**按建议在 `oshw.c` 里加 `EC_MAXBUF >= EC_MAXIOSEGMENTS + 1` 的静态断言。
     - port 还要能用上游默认选项编译（EC_MAXBUF 16、EC_MAXIOSEGMENTS 64）。主机测试 `si_port_default` 就是这样编译的，加了断言会编不过。
     - 一个周期实际要几帧，要到映射之后才知道。

9. **`ecx_config_map_group()` 返回 0 时被当成成功。**
   - 核实了 ec_config.c:1086-1105、1310、1323-1325。
   - 正常映射之后 `nsegments` 总是 ≥1。现在 `ecat_app.c` 在 `grp->nsegments == 0` 时打印 `process data does not fit in EC_MAXIOSEGMENTS=...`，执行 `go_init_and_close()`，以 `APP_ERR_IOMAP` 结束。

10. **探针的 CM_FLASH 镜像还在用 flash 里的 .vftable。**
    - 新增 `link/cm_probe_flash.cmd`：C2000Ware `2838x_FLASH_lnk_shared_cm.cmd` 的拷贝，只把 `.vftable` 改成 `> C0RAM`。`targets.py` 的 `cmd_override` 指向它。
    - build.py 新增 `symbol_ranges`，按配置检查符号地址是否落在给定范围内。
    - 探针的 CM_FLASH 和两个 SOEM 镜像都检查 `vectorTableFlash` 是否在 C0RAM。本次三个都是 0x1FFFE400。

11. **`--config` 按 profile 而不是按 target 过滤；c2k stub 列出了不存在的配置。**
    - `main()` 现在只在 target 自己的 `configs` 里选：
      - 没指定 target 时，跳过没有该配置的 target，摘要里列出 skipped；
      - 指定了 target、却给了它没有的配置，就报错退出。
    - 实测：`build.py ecat_cm_slaveinfo --config CM_RAM` 输出 `no configuration CM_RAM`，退出码 1；`build.py --config CM_RAM` 只构建探针的 CM_RAM。
    - `write_c2k_stub()` 改用 `tgt['configs']`，`out/ecat_cm_slaveinfo*/.cproject` 现在只列 CM_FLASH。

12. **osal_mutex 是空操作，也没有重入检测。**
    - 现在没有缺陷：所有 SOEM 调用都在 main 里。
    - 按建议加了误用检测：`osal_mutex_lock()` 遇到以下两种情况就计数，`osal_f2838x_cm_mutex_misuse()` 可以读出：
      - 在异常或中断上下文里加锁。判断方法是读 SCB ICSR.VECTACTIVE，和 IPSR 等价，不需要编译器内建函数。
      - 对已经持有的 mutex 再加锁。
    - `main_cm.c` 的后台发现计数变化时记一行日志。只计数，不停机。
    - 主机测试用的假 driverlib 头文件把这项检查定义为 0。

13. **只有 CPU1 重启、CM 还在跑时：PHY 被复位，日志通道卡死。**
    - `cpu1_main.c` 启动时用 `SysCtl_isCMReset()` 判断 CM 是否已经出了复位。已出复位时：
      - 不脉冲 PHY 的 RESET_N（`ecat_cpu1_enet_setup_ex(0)`）；
      - 用 `ecat_cpu1_handshake_resume()` 只更新 flags，保留 nonce、heartbeat、log_tail，CPU1 从 `log_tail` 接着转发日志；
      - 打印一行警告。
    - **仍然调用 `Device_bootCM()`**：
      - CM 出了复位以后，可能还停在 boot ROM 里等 CPU1 的 IPC flag 0（cmbrom_system_boot.c:50-54，比如调试器放开了 CM），这时必须发启动命令；
      - 对已经在运行的 CM 应用，它只写 boot mode、置 flag 0，没有可见影响。
    - 没有把 CM 强制放回复位，因为那会打断“调试器先装 CM RAM 镜像”这类流程。

### 12.3 实际运行过的验证（2026-12-09）

| 编号 | 在哪里 | 做了什么 | 结果 |
|---|---|---|---|
| R1 | PC | `build.py ecat_cpu1 ecat_cpu1_esc ecat_cm_probe ecat_cm_slaveinfo ecat_cm_slaveinfo_only --rebuild --strict`（全部修复完成后的最后一次） | 8 个配置全部 OK，0 warning / 0 error；`ecat_c1_to_cm`/`ecat_cm_log` 地址检查和 `vectorTableFlash` 范围检查全部通过 |
| R2 | PC | 同一条命令去掉 `--rebuild` | 0 个文件重编，全部 reused，诊断计数来自 `.diag.json`，仍然全部 OK |
| R3 | PC | 人为注入一个缓存 warning 后跑 `--strict`；`--config` 的两种用法 | 见第 5、11 条 |
| R4 | PC | `soem_port/tools/test_upstream_candidate.py` | OK。只有已知的 4 个上游 warning（ec_base.c:81,134 #190；ec_eoe.c:55、ec_foe.c:63 #515）；CMake 生成的 ec_options.h 和项目生成器的一致；`third_party/SOEM` 干净 |
| R5 | LubanCat | `run_host_tests.sh`，`BASE=/root/ecat/cmport_fix`（新目录，旧结果没动）；私有 netns cmpm/cmps，veth 相连；esc_sim 模拟 2 个从站 | T0–T4 全部 PASS（cm8 选项此时 EC_MAXIOSEGMENTS 已是 3）。T2：合并后 342 个请求帧和上游相同，和黄金抓包也相同。T3：5000 个周期 WKC 全是 6，0 错误。T4：检测到从站丢失并恢复。结束后 cmpm/cmps 已删除，end0 没碰。摘要拷到了 `soem_port/test/host/results/logs/summary_review_fix.txt` |

还没有验证的，全部需要上板：
- promiscuous 模式下的实际计数，以及 10 s 窗口；
- 心跳检查的时序；
- 有超时的 SWR/TSINIT 检查在真实硬件上是否像预期那样在微秒级完成；
- C0RAM 向量表能否让 fault 真正进入 `faultISR`；
- DMA_ERROR 路径；
- CPU1 的“CM 已出复位”分支。

## 13. 上板结果与上板修复（2026-12-09，主会话）

详见 `hw/run3/RESULTS.md`。两从站链（28388 J4 → F28P65 → 28388 J5）上：探针 WKC=2；SOEM slaveinfo 列出 2 个从站（站 2 "C2K_ESC_TEST"，32/32 位，延时 640 ns）；OP 后 1 kHz 跑 48 000 个周期，WKC 3/3，零丢帧，发送时刻偏差 0–1.8 µs，send+receive 37–41 µs。

上板发现并修复：
- `nic/nic_cm.c` `nic_link_update()`：先读 BMSR 再读 PHYSTS。DP83822 的 PHYSTS.0 是 BMSR 锁存低 link 位的副本，读 PHYSTS 不清锁存（SNLS505H Table 8-16）；自协商重启后不读 BMSR 就永远看不到 link。胶水层 `oshw_mac_init()` 增加 link-wait 诊断 `g_oshw_mac_emac.lw_*`，`cm_slaveinfo/main_cm.c` 打印一行 `emac link-wait: ...`。
- `cpu1_esc/esc_cpu1.c`：过程数据回显 `ESC_CPU1_ECHO`（默认开）。三缓冲 SM1 激活后必须先由 PDI 写一次，否则主站读输入不计 WKC（ESC 手册 sec I 8.7 的原文是“PDI 停用 SM 后重新激活”时 “has to be written first”，`research/esc_datasheet/sec1.txt:3936-3943`；初次激活同样适用是推断，上板 WKC 2→3 与之相符）。之后 Zynq 主站发现回显只有 2 Hz（`esc_cpu1_poll()` 在 500 ms 分支里），已挪进约 1 ms 的主循环（`hw/run3/RESULTS.md` 补充一节）；CM 的 48 000 周期那次用的还是修复前的 CPU1 镜像。

## 14. 应用功能：从站身份检查、过程数据回显检查、DC（2026-12-09，编译 + 主机测试，未上板）

范围：只改了 `cm_slaveinfo/ecat_app.c/.h`、`cm_slaveinfo/main_cm.c`（结束时多一行汇总）、`build/targets.py`（新 target）、主机测试（`soem_port/test/host/`：`main_host.c`、`run_host_tests.sh`、`pcap_dgrams.py stats`）和文档。`third_party/SOEM` 仍是 v2.0.1、`git status` 为空、0 个 patch；C2000Ware、esc_sim、板子、调试器、COM 口都没碰。仍然是单上下文、全轮询（research/02 的 A 阶段）。

### 14.1 镜像和默认值

| 选项（`ecat_app.h`） | 默认（`ecat_cm_slaveinfo`、`_only`） | `ecat_cm_master` |
|---|---|---|
| `APP_ID_POLICY` | 1 = 只警告 | 2 = 不符就拒绝 OP |
| `APP_ECHO_CHECK`（`g_ecat.ctrl.echo_check` 的初值） | 0 = 关（回显从站照样识别并打印一行，调试器写 1 可在运行中打开） | 1 |
| `APP_DC` | 0 = 和以前一样只调 `ecx_configdc` | 1 |

对已上板验证镜像的影响（`ecat_cm_slaveinfo`，默认配置）：
- 发出的帧序列不变（身份检查和回显识别都只用 `ecx_config_init` 已经读到的数据，不发帧；主机测试 T3 的帧比较结果和以前一样：合并后前 204 帧与上游 slaveinfo 相同）。
- 周期部分每个周期多两次比较（`echo_check` 关时什么都不做，`toff` 恒为 0），没有新的阻塞调用；后台的日志调度改写成“没有余量就 `continue`”，逻辑等价。
- 多出的日志行：`options: ...`、身份检查结果（默认表就是 hw/run3 的链，预期 `identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok`）、`echo check: slave 2 "C2K_ESC_TEST" ... off`，结束时 `summary: ...`。
- 体积（-O2 map）：`.text` 55 484 B（原来约 52 KB），SxRAM 40 460 B（`g_ecat` 从 760 B 变为约 1.7 KB）。`ecat_cm_master`：`.text` 59 880 B（SECTOR4 的 91 %，`cm_soem_flash.cmd` 允许溢出到 SECTOR5），SxRAM 40 768 B。（这些是 §14 当时的数字；当前构建见 §17.5：`ecat_cm_slaveinfo` `.text` 56 384 B，`ecat_cm_master` 61 392 B，`g_ecat` 1 760 B。）

### 14.2 (a) 从站数量/身份检查

- 时机：`ecx_config_init()` 之后、映射之前（只用 SOEM 已读出的 SII：`eep_man/eep_id/eep_rev/name`）。
- 期望表 `APP_ID_TABLE`：`{vendor, product, revision, name}` 的列表，第 n 项对应 SOEM 第 n 个从站（自增地址顺序 = 接线顺序）。`APP_ID_ANY`（0xFFFFFFFF）表示该字段不查；name 为 0 或 "" 不查，否则要求完全相同。默认表 = hw/run3 的链：站 1 `0x59D/0x10003201 rev 1`（F28P65，TI SII），站 2 `0x59D/0x10003201 rev 0x100`（28388，C2K_ESC_TEST）。两站的 vendor/product 相同，只有 revision 不同。
- `APP_ID_COUNT`：期望的从站数，-1 = 表的项数（默认），0 = 不查数量。多出来的从站标 `extra`，少的报 `MISSING`。
- 策略 `APP_ID_POLICY`：0 关；1 只写日志和 `g_ecat`；2 拒绝 OP：照常映射（为了打印过程数据），但**不请求 SAFE-OP**（映射时 `manualstatechange = 1`，第二阶段评审修复，§17），从站留在 PRE-OP，打印从站列表，然后全部写回 INIT、关网卡，`ecat_app_run()` 返回 `APP_ERR_IDENTITY`(-6)，`g_ecat.state = 9`。`APP_DC=1` 时检查失败会跳过 DC 设置（不发静态漂移帧、不开 SYNC0）。仅 slaveinfo 的镜像只报告。
- 结果：`g_ecat.id_policy/id_expected/id_table_size/id_count_ok/id_mismatches/id_mismatch_mask/id_missing/id_refused`，每个从站 `g_ecat.slave[n].idres`（bit0 已比较，bit1 vendor，bit2 product，bit3 revision，bit4 name，bit5 extra）。日志每个问题两行（找到的、期望的），最后一行汇总。
- 用 `build.py -D` 改表的例子（表里有引号时要整体作为一个参数传）：`-D "APP_ID_TABLE={0x59D,0x10003201,APP_ID_ANY,0},{APP_ID_ANY,APP_ID_ANY,APP_ID_ANY,\"C2K_ESC_TEST\"}"`。

### 14.3 (b) 过程数据回显检查

- 适用的从站：过程数据正好是 `APP_ECHO_OBITS` 输出 / `APP_ECHO_IBITS` 输入（默认 32/32，字节对齐），并且名字以 `APP_ECHO_NAME` 开头（默认 `"C2K_ESC_TEST"`；"" = 任何 32/32 位的从站，只能用于测试从站）。最多 4 个，`g_ecat.echo[]`。
- 每个周期发送前：输出字 `APP_ECHO_OUT_WORD`(0) = 本周期号低 16 位，`APP_ECHO_OUT_INV_WORD`(1) = 它的反码（-1 = 不写）。
- 接收后（只在 WKC 等于期望值的周期评估，否则计 `skipped`；第二阶段评审修复后，还要求上一次状态检查确认所有从站都在 OP（`grp->docheckstate` 为假），否则这个周期不检查、计 `notop`，确认 OP 之后从预热重新开始，§17）：
  - 计数器字 `APP_ECHO_IN_CNT_WORD`(0)：和上一个有效周期比，+1..`APP_ECHO_CNT_MAX_STEP`(4) 计 `cnt_adv`，没变计 `cnt_same`，连续 `APP_ECHO_STALL_CYCLES`(3) 个有效周期没变计一次 `counter_stalls`，跳得更多或倒退计 `counter_jumps`。两个有效周期之间隔了 K 个没评估的周期（WKC 错误、丢帧）时，允许的步长是 (K+1) × `APP_ECHO_CNT_MAX_STEP`（§17）。
  - 回显字 `APP_ECHO_IN_ECHO_WORD`(1)：因为写出去的是周期号，`lag = (本周期写的值 - 回显值) mod 2^16` 直接就是“几个周期以前写的”。1..`APP_ECHO_MAX_LAG`(8) 计 `ok` 并记进 `lag_hist[lag]`；更老（到 `APP_ECHO_STALE_MAX` = 1000）计 `stale`；lag 0 或我们根本没写过的值计 `mismatch`。打开检查后的前 `APP_ECHO_WARMUP`(200) 个周期里、第一次 `ok` 之前的计 `warmup`（不算错）。
  - 合计：`g_ecat.echo_ok/echo_stale/echo_mismatch/counter_stalls`。
- 日志：每秒每个回显从站一行，例如 `echo s2: ok 999 stale 0 mism 0 skip 0 warm 1 notop 0 | cnt +999 =0 stall 0 jump 0 run 0 | lag 1:999`（计数都是累计值；`notop` 是第二阶段评审修复加的）（`run` = 最长的“计数器不变”连续周期数）。
- 两种回显从站的字布局相同，所以不用特殊处理，差别只在参数：
  - 28388 + `cpu1_esc` 的 `ESC_CPU1_ECHO`（`cpu1_esc/esc_cpu1.c:189-243`）：SM1 = {CPU1 计数器, SM0 字 0, ...}，CPU1 主循环大约每 1 ms 一次（`DEVICE_DELAY_US(1000)` + 轮询，`cpu1/cpu1_main.c:182-197`），和主站不同步。**推断**：lag 大多是 1，偶尔 2；CPU1 周期略长于 1 ms，所以 `cnt_same` 偶尔加 1，但 `counter_stalls`（连续 3 个周期不变）应为 0。CPU1 的日志转发不阻塞（只填 SCI FIFO 的空位，`cpu1/ecat_cpu1.c:332`）。
  - esc_sim（`lubancat/README_soem_sim.md` §4.2）：{Counter, Echo Out1}，主站每读一次 Counter +1；LRW 时 lag 正好 1，`-L`（LRD+LWR）时正好 2。主机测试用 `APP_ECHO_NAME="ESC_SIM"`、`APP_ECHO_STALL_CYCLES=1`（每个周期都必须前进）。

### 14.4 (c) DC

顺序（`APP_DC=1`，`ecat_app_run()` 里）：
1. `ecx_config_map_group()` 之前置 `ctx.manualstatechange = 1`，映射完不自动请求 SAFE-OP（`src/ec_config.c:1336-1345`），之后恢复 0。
2. `ecx_configdc()`（传播延时、偏移，和以前一样）。
3. 读参考时钟（第一个 DC 从站，`slavelist[0].DCnext`）的 0x0008，记录是不是 64 位 DC（sec. II 表 9）。PI 用 64 位 `ctx.DCtime` 算相位，32 位参考时钟每 4.29 s 回绕一次，不是周期的整数倍，日志会给警告。
4. 复位时间控制环：每个 DC 从站的 0x0930 读出来原值写回（sec. I 9.1.3.2；`research/esc_datasheet/sec1.txt:4485-4488`，初始化例子第 8 步 `:4660-4662`）。
5. 静态漂移补偿：`APP_DC_STATIC_FRAMES`（15000）个单独的 FRMW，读参考时钟的 0x0910（8 字节）并写给其它 DC 从站（`sec1.txt:4519-4523`、`:4663-4665`，“e.g. 15,000”）。**SOEM v2.0.1 的 samples 里没有这一步**（`samples/` 里没有 FRMW；`ec_sample.c` 只有主站 PI），所以这里依据的是 ESC 数据手册，不是照抄 sample。之后读一次每个非参考 DC 从站的 0x092C 写进日志。
6. SYNC0：对 `APP_DC_SYNC0_MASK` 里的 DC 从站调 `ecx_dcsync0(slave, TRUE, 周期, APP_DC_SYNC0_SHIFT_NS)`，第一个脉冲大约在 100 ms 之后（`src/ec_dc.c:22`、`:59-62`），SYNC0 落在 DC 时间 ≡ shift（mod 周期）。然后读回 0x0981、0x09A0、0x0990、0x0910，0x0981 = 0x03 且周期一致才算激活（`g_ecat.dc_sync0_mask`、`slave[n].dcsync0`），日志一行 `DC: SYNC0 slave N: 0x0981=0x03 cycle 1000000 ns shift 0 ns, start - now ~100000 us`，没激活会写 `(NOT ACTIVE)`。
7. 广播写 SAFE-OP（`slavelist[0].state = SAFE_OP; ecx_writestate(0)`），之后和以前一样 statecheck、列表、请求 OP、进周期。
8. 停止时（`go_init_and_close()`）先对激活过的从站 `ecx_dcsync0(..., FALSE, 0, 0)` 关 SYNC0，再写 INIT。

周期里的主站 PI（`dc_pi()`，仿 `samples/ec_sample/ec_sample.c:45-57` 的 `ec_sync()`，整数增益，CM 没有 FPU）：
- 误差 = 过程数据帧经过参考时钟时的 DC 时间（`ctx.DCtime`，SOEM 每帧带的 FRMW，`src/ec_main.c:2664-2670`）减去目标相位 `g_ecat.ctrl.dc_offset_ns`（默认 = (`APP_DC_SYNC0_SHIFT_NS` + 半个周期) mod 周期，即帧在两个 SYNC0 正中间经过；shift = 0 时就是半个周期；调试器可以改；`dc: PI on` 行会打印帧在 SYNC0 之后多少 ns 经过参考时钟），对周期取模并折到 ±周期/2。> 0 表示帧晚了。
- 校正下一个周期的起点：`next += period + toff`，`toff = -err/APP_DC_KP_DIV(100) + iterm`，`iterm = 积分/APP_DC_KI_DIV(50000)`（ec_sample 的 pgain 0.01、igain 0.00002），`|toff| <= APP_DC_TOFF_MAX_NS`(20 µs)。稳态下 `iterm`（ns/周期）就是主站时钟和参考时钟的频率差：+1 ns/ms = 主站快 1 ppm。
- 样本过滤（主机测试里一条一条碰到过，见 §14.5）：无帧（`wkc <= 0`，`dc_skipped`）；这一周期 send+receive 超过 `APP_DC_EXEC_MAX_US`（周期/4，`dc_slow`）；一致性门：相邻两个样本之间 DC 时间的增量必须和主站发送时刻的增量相差不超过 `APP_DC_JUMP_NS`（20 µs，`dc_jumps`），挡住“接收队列里已经在等的旧回帧（只靠 index 匹配到新请求）”。
- 大误差：|误差| > `APP_DC_COARSE_NS`(100 µs) 时只用 P（误差截到 ±100 µs，最多 1 µs/周期），不积分；连续 `APP_DC_COARSE_CYCLES`(20) 个这样的样本、且它们之间的离散 ≤ 50 µs，才一步把周期起点挪过去（`dc_coarse_steps`；离散太大不挪，`dc_coarse_rejected`）。正常只在启动时（初始相位随机）或参考时钟真的跳变后发生一次。
- 锁定：|误差| ≤ `APP_DC_LOCK_NS`(5 µs) 连续 1000 个样本 → `dc_locked = 1`；锁定期间的误差极值在 `dc_err_min/max`。
- 每秒一行：`dc: err min/avg/max ns (of n) toff a..b ns iterm N ns coarse C (rej R) lock L (lost K) skip S slow W jump J`；窗口值也在 `g_ecat.dc_sec_*`。
- 每个周期的开销：一次 64 位取模、一次 64 位除法和几个比较，在接收之后做，不影响本周期的发送时刻。`cyc` 行里的 `per a..b` 现在包含 PI 的校正（启动时的一步对齐会让它出现一次几百 µs 的值）。

0x092C（System Time Difference）：在周期循环的空闲时间里（离截止时刻 ≥ `APP_BG_SLACK_US` = 400 µs），每 `APP_DC_DIFF_MS`(10 ms) 用一次 FPRD 读一个非参考 DC 从站（轮流），超时 `APP_DC_DIFF_TIMEOUT_US`(300 µs)。符号按数据手册（sec. II 表 103，`sec2.txt:4229-4245`）换成有符号数：> 0 = 本地系统时间副本超前于收到的系统时间。每个从站：`g_ecat.slave[n].dcdiff_last/min/max`（周期开始以来）、`dcdiff_sec_min/avg/max/n`（上一秒）、`dcdiff_n/fail`；每秒一行 `dc diff sN: min/avg/max ns (of n) fail F`。

### 14.5 主机测试（LubanCat，2026-12-09，实际运行）

运行方式（本次）：源码 tar 到 `/root/ecat/impl1_app/src/`，`BASE=/root/ecat/impl1_app NSM=i1m NSS=i1s IF_M=i1m0 IF_S=i1s0 bash src/soem_port/test/host/run_host_tests.sh`。私有 netns `i1m`/`i1s` + veth `i1m0`/`i1s0`，结束后已删除（`ip netns list` 只剩别人的 ecsim/ecigh，没有 esc_sim/tcpdump 残留）；结果拷回 PC 之后 `/root/ecat/impl1_app` 也删掉了（抓包没有保留，重跑脚本即可重新生成）；没有碰 end0、ecsim/ecigh、别人的目录。脚本现在可以用这些环境变量换目录和名字，`TESTS="T5 T6"` 只跑一部分（T0 总会跑）。最后一次完整运行 **T0–T7 全部 PASS**，69 项检查；所有 gcc 构建 0 warning。PC 和 LubanCat 上源码 md5 一致。摘要：`soem_port/test/host/results/logs/summary_app_features.txt`，日志：`results/logs_app_features/`。

| 测试 | 内容 | 结果 |
|---|---|---|
| T5 身份 | 默认（硬件）表 + 策略 2 对 esc_sim | 拒绝：rc -6、state 9，2 个不符，idres `1:0x0f 2:0x0f`（vendor/product/revision 都不同），抓包里 0 个 LRW，从站全部回到 INIT |
| | 名字检查（站 1 要求叫 "ESC_SIM"，实际 "ESC_SIM slave"） | 拒绝，idres `1:0x11 2:0x01` |
| | esc_sim 表 + `-n 3` / `-n 1` | 拒绝：`3 slave(s) found, 2 expected`，站 3 idres 0x20（extra）；1 个 MISSING |
| | `ecat_cm_master` 的选项组合（默认表）对 esc_sim | 拒绝，而且 DC 设置被跳过（0 个静态漂移帧、0 次 0x0981 写） |
| | esc_sim 表 + 策略 2，`-n 2` | `identity check: ... ok`，进 OP，rc 0 |
| | T3 的构建（策略 1 + 硬件表） | 只警告，照常 OP，5000 周期 0 WKC 错误 |
| T6 回显 | LRW，2 个 esc_sim 从站，5000 周期 | 每站 ok 4999 + warmup 1，stale/mismatch/stall/jump 全 0，lag 直方图只有 bin 1；计数器每个有效周期都前进 |
| | esc_sim `-L`（LRD+LWR+FRMW 各 5002） | 每站 ok 4998 + warmup 2，lag 全部 = 2，其余全 0 |
| T7 DC | 0 ppm，5 s 时应用时钟阶跃 +400 µs | 15 000 个单独 FRMW 0x0910（抓包计数）0 个无应答，约 0.33–0.38 s；SYNC0 两站读回 0x0981=0x03、周期 1 000 000 ns，线上看到 FPWR 0981=03，结束时 0981=00；阶跃后同一秒内一步对齐（coarse 2 = 启动 1 + 阶跃 1），iterm 保持 0 |
| | 应用时钟 +200 ppm / -200 ppm（`--wrap`） | iterm 收敛到 +202 / -200 ns/周期（理论 ±200），最后一秒平均相位误差 -115 / -53 ns；coarse 1 |
| | +200 ppm，冻结模拟器 6 次（3–15 ms，SIGSTOP/SIGCONT） | 32 个周期无帧，没有多余的对齐（coarse 1 = 启动那一次），iterm 仍是 200，回显 mismatch 0 |
| | 每次 | 0x092C 读约 1000 次、0 失败；回显检查同时打开，stale/mismatch 0 |

开发过程中被测试抓到、已经修掉的 PI 问题（都是主机测试实际看到的）：
- 模拟器偶尔连续几个周期延迟 100 µs 以上（Linux 调度），原来“连续 3 个大误差就一步对齐”会来回对齐 2 次 → 改为连续 20 个、离散 ≤ 50 µs，且大误差只做 P、不积分。
- 模拟器冻结后一次性回复积压的帧，这些回帧的 DC 时间几乎相同；下一个请求会按 index 直接拿到队列里的旧回帧（往返时间看起来很短），误差“一致但错误”，曾导致 6 次错误对齐 → 加了 send+receive 时间过滤和 DC/发送时刻增量一致性门。
  在真实 ESC 链上帧是直通处理的，这两种情况预计不会出现（推断）；过滤条件在正常情况下不会丢样本（CM 上 exec 稳定在 40 µs 左右，hw/run3）。

esc_sim 的 DC 模型局限（为什么有些东西主机上测不了）：
- 所有 ESC 的本地时间都由 `CLOCK_MONOTONIC` 推出（`lubancat/esc_sim/esc.c:90-99`），从站之间没有频率差，0x092C 在主机测试里**始终是 0**：只验证了读取路径和统计，符号约定和数值只按数据手册实现，没有被测试验证。
- 主站和参考时钟之间的频率差是用 `-Wl,--wrap=osal_get_monotonic_time` 让应用自己的时钟快/慢 ±200 ppm 模拟出来的（`main_host.c` 的 `HOST_CLOCK_WRAP`、`HOST_CLOCK_PPM`、`HOST_CLOCK_STEP_NS/_AT_MS`），模拟器本身没改。
- 模拟器的时间控制环很粗（每次最多按 500 ppm 修正，README_soem_sim.md §8），静态漂移补偿在模拟器上没有可观察的效果，只验证了帧数和应答。
- 没有真实的 SYNC0 脉冲，只有寄存器（0x0981/0x0990/0x09A0）；DC 时间取的是用户态模拟器处理帧的时刻，噪声是 Linux 唤醒延迟（每秒的误差极值几 µs 到几百 µs），不是 ESC 的 ns 级抖动。锁定（5 µs）在主机上时有时无，没有参考意义。

### 14.6 上板测试计划（给主会话；本次没有运行任何一步）

> **注（2026-12-09 之后）**：这个计划已经在板子上跑过，结果见 `hw/run4/RESULTS.md`（s0、s1、s2）和本文 §18。下面的文字保持写计划时的原样。

前提与以前相同：J4 只接链头，绝不接局域网；链 = 28388 J4 → F28P65 → 28388 J5（hw/run3）；CPU1 = `ecat_cpu1_esc`（带回显）。镜像：`out/ecat_cm_master/CM_FLASH/ecat_cm_master.out`（sha256 `86bd1b51…741e87`），CPU1 不变（`ecat_cpu1_esc` CPU1_FLASH，sha256 `34fce9c3…a3aa911`）。（这两个哈希已过时：`86bd1b51…` 是 §14 当时的 CM 构建；`34fce9c3…` 是 `hw/run3/ecat_cpu1_esc` 那个文件，当前 `out/` 里的是 `bbb929ae…`，装载内容与它相同。当前值见 §17.5，核对用装载段。）

```bash
cd E:/C2000
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc E:/C2000/ecat_master/cm/out/ecat_cm_master \
    --board f28388d --any-out --baud 115200 --uart-seconds 40 \
    --expect "identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok" \
    --expect "DC: static drift compensation done" --expect "all slaves OP" --expect "echo s2:" --expect "dc diff s2:"
```

预期的 COM 口输出（数值是推断）：
1. `options: identity policy 2 (2 table entries), echo check 1, DC 1`；先听 10 s 之后 `identity check: ... ok`。
2. `DC: reference clock features 0x....: 64-bit DC`（如果出现 32-bit 警告，PI 结果不可信）。
3. `DC: 2 DC slave(s), reference clock slave 1 (0x1001)`，`DC: static drift compensation done: 15000 frames in N ms, 0 without reply`（N 估计 0.3–0.8 s），`DC: slave 2 system time difference (0x092C) X ns`。
4. 两行 `DC: SYNC0 slave 1/2: 0x0981=0x03 cycle 1000000 ns shift 0 ns, start - now ~100000 us`。28388 的 SII（`hw/sii/f2838x_esc_test.bin`）第 2 字 SYNC 脉宽 = 0，所以 28388 的 SYNC0 是“cyclic acknowledge”模式（`sec1.txt:4930-4937`）：CPU1 不读 0x098E，引脚在第一个脉冲之后一直保持有效，示波器上看不到周期脉冲；0x0981 读回仍应是 0x03。F28P65 的脉宽未知。
5. 从站列表（SAFE-OP）、`echo check: slave 2 "C2K_ESC_TEST" ... on`、`all slaves OP`、`cyclic loop: ... expected WKC 3`、`dc: PI on, target phase 500000 ns, ...`。
6. 之后每秒四行：
   - `cyc N wkc 3/3 err E ...`：E 只应在进 OP 后的头几十 ms 增长（hw/run3：CPU1 第一次写 SM1 之前）；
   - `echo s2: ok ... stale 0 mism 0 ... stall 0 jump 0 ... | lag 1:a 2:b`：预期 lag 集中在 1–2，`=`（cnt_same）偶尔增长，stall/jump/mism 为 0，`skip` 等于进 OP 初期的 WKC 错误数；
   - `dc: err a/b/c ns ... iterm I ns coarse 0 或 1 ... lock 1`：几秒后应锁定，误差极值估计在 ±2 µs 量级（发送时刻抖动 0–1.8 µs，hw/run3）；I ≈ 28388 与 F28P65 两个晶振的频率差（ppm，两块独立的 25 MHz 晶振，估计 |I| < 100）；
   - `dc diff s2: a/b/c ns (of ~100) fail 0`：28388 ESC 相对参考时钟（F28P65）的差，估计几十 ns 以内。
7. 调试器看：`g_ecat.id_*`、`g_ecat.echo[0]`（`lag_hist[]`、`cnt_same`、`same_run_max`）、`g_ecat.dc_*`（`dc_iterm`、`dc_err_min/max`、`dc_sec_*`、`dc_slow/dc_jumps/dc_coarse_*`）、`g_ecat.slave[2].dcdiff_*`、`g_ecat.slave[1..2].dcsync0`。停止：`g_ecat.ctrl.stop = 1`（先关 SYNC0，再 INIT）。
8. 回归（**必做**，而且要最先做，见 §16.7 第 0 步）：`ecat_cm_slaveinfo` 的 CM 镜像已经和 hw/run3 上板的版本不同。预期行为和 hw/run3 相同，只多出 `options:`、`identity check: ... ok`、`echo check: slave 2 ... off` 和结束时的两行 `summary:`。

出问题时：
| 现象 | 说明 |
|---|---|
| `identity: slave N MISMATCH ...` + `OP refused` | 链上的从站和默认表不符（例如 SII 改过、链换了）；看日志里“found/expected”两行，改表或临时用 `-D APP_ID_POLICY=1` |
| `DC: SYNC0 slave N: ... (NOT ACTIVE)` | ESC 没接受（0x0981 读回不是 3，或周期不对）；看 0x0980 是否被 PDI 占用、SII |
| `dc:` 行 `coarse` 一直涨、`lock 0`、iterm 顶在 ±20000 | PI 不收敛：先看 `slow/jump` 是否在涨（样本被过滤），再看参考时钟是否 32 位 |
| `echo s2:` `stall` > 0 或 `stale` 持续增长 | CPU1 回显没在跑（CPU1 不是 `ecat_cpu1_esc`，或停在断点）；`mism` > 0：回显内容不是我们写的值。不一定是从站的问题：从站自己离开 OP（例如 SM watchdog → SAFE-OP+ERR）而 WKC 仍然完整时，主站不会触发状态检查，mismatch 是唯一的症状；丢帧之后主站也可能收下同类型的旧应答（旧 LRW 配给新 LRW，nicdrv 的请求匹配挡不住，§17）。先看 `notop`、`cyc` 行的 err 和结束时的 `summary:`（recoveries、port 拒收的旧应答数） |

### 14.7 没有验证的 / 风险

- **新功能没有在 CM 上运行过**，以上硬件预期全是推断。
- 0x092C 的符号和数值只按数据手册实现，主机上恒为 0，没有被测试验证；静态漂移补偿在真实 ESC 上的效果（0x092C 收敛到多少）没有测过。
- F28P65 和 28388 的 ESC 是否都支持 64 位 DC、SYNC0 激活在 TI ESC 上的实际行为（0x0981 读回、ack 模式）没有核实；`ecx_dcsync0` 对两块板的固件（F28P65 上 Zynq 会话的 ecat_emu.c、28388 的 PDI emulation）有没有副作用不清楚（推断无，因为两边都不处理 SYNC 事件）。
- 回显检查的 lag 分布依赖 CPU1 轮询周期（约 1 ms，不同步），只是推断。
- PI 的增益照搬 ec_sample，没有针对 CM 调过；过滤门限（exec ≤ 周期/4、增量差 ≤ 20 µs、20 个样本才一步对齐）是在主机上定的，硬件上预计不会触发。
- 仍是单上下文轮询：`check_state()` 等阻塞调用期间没有周期、PI 不更新（主站时间网格保持相位，恢复后继续）；OP 中仍不能做阻塞 SDO。

## 15. CPU1 ↔ CM 过程数据接口（2026-12-09，编译 + 主机测试，未上板）

目的：CPU1 上的控制环直接使用 CM 主站的过程数据。CM 每个周期把 CPU1 最新的输出映像放进帧里，把收到的输入映像交给 CPU1，CPU1 知道每个从站的数据在映像里的位置。**本节所有内容都没有在 CM / CPU1 上运行过**：编译（`--strict` 0 warning）+ LubanCat 主机测试（T8、T9，§15.8）。板子、调试器、COM 口都没碰；`third_party/SOEM` 仍是 v2.0.1、`git status` 为空、0 个 patch；C2000Ware 没动。

### 15.1 文件和 target

| 文件 | 核 | 作用 |
|---|---|---|
| `common/ecat_pd_ipc.h` | 两核 + 主机测试 | 两个共享块的布局、地址、常量、seqlock 协议、内存屏障宏 |
| `cm_slaveinfo/ecat_pd_cm.c/.h` | CM | 布局导出、每周期的输出拷贝 / 输入发布、输出所有权和丢失策略、统计 `g_pd`、日志。与平台无关（和 `ecat_app.c` 一样），主机上原样编译 |
| `cm_slaveinfo/ecat_app.c/.h` | CM | `APP_PD=1` 时的调用点：`pd_cm_init`（启动）、`pd_setup`→`pd_cm_layout`（进周期前）、`pd_cm_outputs`（截止时刻后、发送前）、`pd_cm_inputs`（接收后）、`pd_cm_stop`（退出周期）、每秒一行 `pd:`。`APP_PD=0` 时没有任何代码 |
| `cm_slaveinfo/main_cm.c` | CM | 三个钩子：`app_pd_ticks()`（IPC 计数器，PRIMASK 保护）、`app_pd_ticks_per_us()`、`app_pd_notify()`（IPC 标志）；结束时一行 `pd summary:` |
| `cpu1/ecat_pd_cpu1.c/.h` | CPU1 | 控制环 API（§15.5）。也能用 gcc 编译（主机测试） |
| `cpu1/ecat_pd_demo.c/.h` | CPU1 | 演示控制环（§15.6）：1 kHz CPU timer 0 中断，或者每个输入映像一次（IPC 标志中断）；每秒两行 `C1: pd ...` |
| `cpu1/cpu1_main.c` | CPU1 | `ECAT_CPU1_WITH_PD=1` 时两处调用：启动 CM 之后 `ecat_pd_demo_start()`，主循环里用 `ecat_pd_demo_log_pump()` 代替 `ecat_cpu1_log_pump()` |
| `link/cm_pd_sections.cmd`、`link/cpu1_pd_sections.cmd` | 各自 | 把两个块绑定到固定地址（§15.2），只在 PD target 里使用 |
| `build/targets.py` | — | 新 target `ecat_cm_pd`（CM）、`ecat_cpu1_esc_pd`（CPU1，只有 CPU1_FLASH）；`ecat_cpu1`、`ecat_cpu1_esc` 排除 `cpu1/ecat_pd_*.c`，其它 SOEM 镜像排除 `cm_slaveinfo/ecat_pd_*.c`，所以它们编译的文件和以前完全相同 |
| `soem_port/test/host/test_pd.c`、`main_host.c`、`run_host_tests.sh` | 主机 | T8（协议单元测试 + 双线程压力测试）、T9（`ecat_app.c` + 模拟的 CPU1 线程对 esc_sim） |

配对：CPU1 `ecat_cpu1_esc_pd` + CM `ecat_cm_pd`。

- `ecat_cm_pd` = 已上板验证的轮询主站（`ecat_cm_slaveinfo` 的选项）+ `APP_ECHO_CHECK=1` + `APP_PD=1`。CPU1 不驱动输出时，它的行为就是打开了回显检查的 `ecat_cm_slaveinfo`，另加每秒一行 `pd:`。需要 DC 时可以加 `-D APP_DC=1 -D APP_ID_POLICY=2`（已编译验证，0 warning）。
- `ecat_cpu1_esc_pd` = `ecat_cpu1_esc`（时钟、J4 引脚、ESC 初始化 + PDI emulation、回显、启动 CM、日志转发）+ 演示控制环。CPU1_RAM 放不下：C2000Ware 的 `2838x_RAM_lnk_cpu1.cmd` 把 `.const` 放在 RAMLS5 或 RAMLS6（各 2 K 字），这里约 2.4 K 字（C28x 的 char 是 16 位），所以这个 target 只有 CPU1_FLASH。

构建：

```bash
cd E:/C2000/ecat_master/cm/build
C:/Python314/python build.py ecat_cpu1_esc_pd ecat_cm_pd --strict
# 变体（都已用 --strict 编译过，0 warning；输出覆盖同一个 out/ 目录）：
C:/Python314/python build.py ecat_cpu1_esc_pd -D ECAT_PD_DEMO_TRIGGER=1 --strict              # CPU1 由 IPC 标志触发（同步）
C:/Python314/python build.py ecat_cpu1_esc_pd -D ECAT_PD_DEMO_PAUSE_AT=25000 --strict         # 第 25000 个 tick 起停 300 个 tick
C:/Python314/python build.py ecat_cm_pd -D APP_PD_LOSS_POLICY=1 --strict                      # 丢失后输出全 0
```

### 15.2 共享内存：位置、大小、预算

每个核只能写自己方向的 MSGRAM，所以只有两个块，各由一个核写：

| 对象（段） | 写者 | CM 地址 | CPU1 地址（16 位字） | 大小 | 所在 MSGRAM |
|---|---|---|---|---|---|
| `ecat_c1_to_cm`（已有） | CPU1 | 0x20080000 | 0x039000 | 64 B | CPU1TOCMMSGRAM0 |
| driverlib ipc.obj `MSGRAM_CPU1_TO_CM`（已有） | — | 0x20080040（链接器放的） | — | 272 B | 同上 |
| **`ecat_pd_c1`** | CPU1 | **0x20080400** | **0x039200** | 928 B | CPU1TOCMMSGRAM0 的第二个 KB |
| `ecat_cm_log`（已有） | CM | 0x20082000 | 0x038000 | 1056 B | CMTOCPU1MSGRAM0 |
| **`ecat_pd_cm`** | CM | **0x20082800** | **0x038400** | 1424 B | CMTOCPU1MSGRAM1 |

为什么放在这里：
- CPU1TOCMMSGRAM1（0x20080800）不能用：CM 的 boot ROM 在 IPC-copy 启动时从这里读（`boot_rom/f2838x/revA/.../cmbootrom.h:118` `CPU1_TO_CM_MESSAGE_RAM = CPU1TOCMMSGRAM1_BASE`，`cmbrom_ipc_msg_copy.c:64`），所以 `ecat_pd_c1` 放在 MSGRAM0 的后 1 KB，头文件里有静态断言保证它不超过 1 KB。
- CMTOCPU1MSGRAM1：boot ROM 只用 IPC 标志 0 和寄存器（`cmbrom_ipc.c:45-59`、`cmbrom_system_boot.c:54,85`），不用这块 RAM；CM 的 `.cmd` 只把 ipc.obj 的 `MSGRAM_CM_TO_CPU1` 放进 MSGRAM0。
- 地址对应关系来自 `driverlib{,_cm}/inc/hw_memmap.h`（CPU1 `CPUXTOCMMSGRAM0_BASE 0x39000`、`CMTOCPUXMSGRAM1_BASE 0x38400`；CM `CPU1TOCMMSGRAM0_BASE 0x20080000`、`CMTOCPU1MSGRAM1_BASE 0x20082800`）。build.py 在两边的 .map 里核对这四个地址（本次全部 ok）；两个 .map 里 ipc.obj 的段都落在我们的块之外（CM 0x20080040 / 0x20082420，CPU1 0x039040 / 0x038240）。
- 两个块都是 NOINIT：内容在复位后保留，所以有效性全靠块里的字段（magic、`layout_gen`、序号），见 §15.3。

块的内容（全部是 32 位字，两核字节偏移相同）：
- `ecat_pd_cm`（CM 写）：64 B 头（magic、version、`layout_gen`、`state`、`slavecount`、`obytes`、`ibytes`、`cycle_ns`、`expected_wkc`、`ticks_per_us`、`in_seq`、`owner`、`out_seq_used`、`policy`、`timeout_us`、`heartbeat`）+ 从站表 8 × 56 B + 输入映像 3 × 304 B。
- `ecat_pd_c1`（CPU1 写）：64 B 头（magic、version、`ctrl`、`layout_ack`、`out_seq`、`heartbeat`、`in_seq_read`、`period_ns`）+ 输出映像 3 × 288 B。
- 输入缓冲头：`seq_begin`、`cycle`（主站周期号）、`wkc`、`flags`（`VALID` = WKC 等于期望值，`NOFRAME`，`OUT_CPU1` = 这一帧带的是 CPU1 的输出，`CHECK` = 上一次状态检查看到有从站不在 OP，`DC_LOCKED`，`OP` = 上一次状态检查确认所有从站都在 OP、这一帧的输出确实被应用了（第二阶段评审修复，§17）。SAFE-OP 下输出 SM 是开的，WKC 完整，`VALID` 照样置位，但从站不应用输出）、`out_seq`（这一帧带的是 CPU1 的哪个输出映像）、`t_send`（帧发出前的 IPC 计数器；中断版在等待截止时刻之后、发送之前打，§17）、`t_pub`（映像写完时的 IPC 计数器）、DC 时间、`seq_end`，然后 256 B 数据。
- 输出缓冲头：`seq_begin`、`tick`、`in_seq`（根据哪个输入映像算出来的）、`nbytes`、`t_write`、`layout`（为哪个 `layout_gen` 构造的）、`seq_end`，然后 256 B 数据。

预算：`ECAT_PD_MAX_BYTES` = 每个方向 256 B。映像更大时 `state = ECAT_PD_ST_TOO_BIG`，接口关闭，主站照常运行（日志一行 `pd: process image O .. / I .. bytes > 256: CPU1 interface OFF`）。256 + 256 B 一定在一个 LRW 帧里（SOEM 的一段最多约 1486 B），所以一个输入映像里所有从站的数据都来自同一帧。

从站表（每个从站一项，项 n-1 = SOEM 从站 n，最多 8 项）：`out_off`/`out_bits`、`in_off`/`in_bits`（字节偏移，相对于本映像；没有数据时 `0xFFFFFFFF`）、`bitpos`（Ostartbit | Istartbit<<8，位打包的小从站用）、AL 状态、vendor/product/revision、站地址、名字前 16 个字符。偏移直接取自 SOEM 的映射：非重叠映射里输出从 IOmap 开始、输入从 IOmap + Obytes 开始（`src/ec_config.c:1195,1279`），`out_off = slave->outputs - grp->outputs`。hw/run3 的链：从站 1 无过程数据，从站 2 `out 0 / 32 bit`、`in 0 / 32 bit`，`obytes = ibytes = 4`。

### 15.3 一致性协议和保证

每个映像缓冲是一个 seqlock，两个序号字，三缓冲：
- 写者（只有一个核）：`seq_begin = s` → 屏障 → 头和数据 → 屏障 → `seq_end = s` → 屏障 → 块头里的 `in_seq` / `out_seq = s`。缓冲下标 = `s % 3`，序号从 1 开始，回绕时跳过 0。
- 读者：`s` = 块头序号 → `e = buf.seq_end` → 屏障 → 把头和数据拷到自己的 RAM → 屏障 → `b = buf.seq_begin`，只有 `e == b == s` 才用这份拷贝，否则重试（CM 最多 `APP_PD_READ_TRIES` = 3 次，CPU1 最多 `ECAT_PD_CPU1_TRIES` = 3 次），重试不成功就保留上一份（CPU1 返回 `ECAT_PD_RD_BUSY`，CM 计 `out_torn`）。
- 三缓冲：写者要再写完两个映像才会重用读者正在读的缓冲；拷贝只要几 µs，写者每周期写一次，所以正常不会重试；读者被打断很久（调试器暂停、长中断）时检查会失败，然后取最新的映像。
- 布局：CM 先写 `layout_gen = 0`，再写表，最后写新的 `layout_gen`（每次映射、每次 CM 启动都不同：取自 IPC 计数器，奇数）；CPU1 拷贝前后各读一次 `layout_gen`，相同且非 0 才接受，然后写 `layout_ack`。CPU1 的每个输出映像都带着它所依据的 `layout_gen`，CM 只用和当前布局相同的映像（`out_layout_mismatch` 计不同的）。
- 屏障（`ECAT_PD_BARRIER()`）：CM 用 `_dmb()`（TI ARM `arm_acle.h`；CM 的 SRAM/MSGRAM 没有数据缓存，flash 的缓存只管 flash）；C28x 不需要（访问都是 volatile，按程序顺序发出，没有缓存）；主机测试用 `__atomic_thread_fence`。
- C28x：共享字段都是 32 位（`MOVL`，偶地址对齐）；映像在 CPU1 本地按 16 位字保存（字节 k = 字 k/2 的低/高字节，两核都是小端，与 EtherCAT 线上一致），API 拼 32 位值时只做 16 位访问，没有非对齐的 32 位访问。

保证：
1. 每个方向的映像要么整个用上，要么完全不用；读到一半被覆盖的拷贝永远不会交给应用或放进帧（T8：两线程压力测试里交出的映像逐字检查，0 个不一致）。
2. CPU1 一个 tick 内看到的所有输入来自同一个主站周期（同一帧），带周期号、WKC 和 `VALID` 标志。`VALID = 0`（WKC 不对或者丢帧）时数据不可信：有的从站可能没处理这一帧，`NOFRAME` 时是上一次的数据。
3. 一帧里所有从站的输出来自 CPU1 的同一个 tick（同一个输出映像）。
4. 不保证的：从站之间在同一时刻生效（要 DC SYNC0，§14.4）；从站应用自己的一致性（由 3-buffer SM 负责）。
5. 重启：CM 重启时 `pd_cm_init()` 先撤回布局（`layout_gen = 0`、`state = OFF`），CPU1 下一个 tick 得到 `ECAT_PD_RD_NONE`、停止发布，新布局出来后重新接受；之前按旧布局构造的映像会被 CM 拒绝。CPU1 重启时序号从一个与运行相关的值开始（IPC 计数器），CM 不会把新映像误认为旧的。

### 15.4 CM 侧：每个周期做什么，谁拥有输出

```
截止时刻 → pd_cm_outputs(): 读 CPU1 最新的一致映像；决定本帧输出归谁；归 CPU1/hold 时把 CM 自己保存的映像拷进 IOmap，归 zero 时清 0（每个周期都写）
         → （只有归 app 时）回显图案 / write_outputs
         → pd_cm_mark_send()（t_send、输出年龄）→ ecx_send_processdata → ecx_receive_processdata
         → pd_cm_inputs(): IOmap 输入 + 周期号、WKC、标志、时间戳 → 下一个输入缓冲 → IPC 标志 4
```

输出所有权（每帧，`g_pd.owner`，日志 `pd: owner ...`）：

| owner | 条件 | 帧里的输出 |
|---|---|---|
| `cpu1` | CPU1 已挂接（magic、`ECAT_PD_C1C_OUTPUTS`，并且它的 `heartbeat` 或 `out_seq` 在 `APP_PD_TIMEOUT_US` 之内动过：块是 NOINIT 的，旧镜像留下的块不算挂接，§17），并且在 `APP_PD_TIMEOUT_US`（默认 10 ms）之内送来过一个按当前布局构造的完整映像 | CPU1 最新的映像；没有新映像的周期重复上一个（`reuse`）；一个周期内来了多个只用最新的（`skip`）。应用自己的输出（回显图案、`write_outputs`）关闭 |
| `app` | CPU1 从来没拥有过输出 | 和没有这个接口时完全一样（`ecat_cm_pd` 里是回显检查的图案） |
| 丢失后按 `APP_PD_LOSS_POLICY` | CPU1 拥有过，之后超时、detach 或关掉了 `OUTPUTS` | `2` app（默认）：输出先清 0，然后应用自己的图案恢复（回显检查从预热重新开始，不计 mismatch）；`1` zero：全部输出保持 0；`0` hold：保持 CPU1 最后一个映像 |

- CPU1 关掉输出或 detach 之后，要重新拿回输出必须先送一个新映像（不会用关之前的旧映像）。
- 新布局（重新映射）时所有权回到 `app`。
- 选项（`ecat_pd_cm.h`）：`APP_PD`、`APP_PD_LOSS_POLICY`（也是运行时的 `g_pd.policy`）、`APP_PD_TIMEOUT_US`、`APP_PD_NOTIFY`（1 = 每个输入映像之后设 CM→CPU1 IPC 标志 4，`ECAT_PD_IPC_FLAG`；boot ROM 只用标志 0；CPU1 侧是 `INT_CMTOCPUXIPC4`）、`APP_PD_READ_TRIES`。
- 统计 `g_pd`：`owner_changes/takeovers/losses`、`out_new/out_reused/out_skipped/out_retries/out_torn/out_layout_mismatch/out_short`、`out_age_*`（CPU1 写完 → 帧发出，IPC 计数器 tick）、`out_exec_max/in_exec_max`（两个函数的耗时）、`in_pub`、`notify_busy`（上一个标志 CPU1 还没确认）、`c1_lag_max`（CPU1 落后几个映像）、`sec_*`（上一秒）。
- 每秒一行：`pd: owner cpu1 (chg 1 lost 0) c1 attached | out new 1000 reuse 0 skip 0 torn 0 | age a/b/c us (cpu1 write -> send) | in pub N c1 behind max 1 notify-busy n | lay-mism 0 | cost o/i ns`。
- 顺带修了回显检查的一个问题（影响所有镜像，§15.9）：检查暂停后再打开（调试器改 `g_ecat.ctrl.echo_check`，或者 CPU1 拿走过输出）时，从站还在回显暂停前的值、计数器也走远了，以前会被算成 mismatch / jump；现在 `echo_restart()` 让它重新预热。第一次启动时行为不变（T6 结果和以前一样）。
- 体积（-O2 map，§15 当时的数字；当前 `ecat_cm_pd` `.text` 60 236 B、`.bss` 41 532 B，见 §17.5）：`ecat_pd_cm.obj` 代码 2894 B，加上 `ecat_app.c` 里的调用点，`.text` 比 `ecat_cm_slaveinfo` 多 3664 B（59 188 B，SECTOR4 90 %）；SxRAM 多 984 B（`s_tmp` 256、内部状态 128、`g_pd`、`pd_setup` 的表 448）；MSGRAM 见 §15.2。

### 15.5 CPU1 侧 API（`cpu1/ecat_pd_cpu1.h`）

这是**主站的应用侧**。在这块测试卡上 CPU1 同时也是从站 2 的 PDI 侧（`cpu1_esc/esc_cpu1.c`），两者在代码上完全分开：这个模块和演示只访问两个 MSGRAM 块、IPC 计数器和 IPC 标志，从不访问 ESC 寄存器，也不 include `esc_cpu1.h`；`esc_cpu1.c` 没有改动，仍在主循环里运行。两边之间唯一的联系是线上的 EtherCAT 帧。

```c
ecat_pd_cpu1_init(1000000UL);                 /* 一次：挂接（输出关闭）              */
/* 每个控制周期（一个上下文，不可重入，例如定时器中断）： */
r = ecat_pd_cpu1_begin();                     /* 心跳、布局、拷贝最新的一致输入映像   */
if (r >= ECAT_PD_RD_SAME) {                   /* 有布局 */
    const ecat_pd_layout_t *lay = ecat_pd_cpu1_layout();
    n = ecat_pd_cpu1_find_slave("C2K_ESC_TEST", 32, 32);       /* 或者直接用从站号 */
    if (ecat_pd_cpu1_in_valid() && ecat_pd_cpu1_in_age_us() < 2000U)
        x = ecat_pd_cpu1_in_u16(lay->slave[n - 1].in_off + 0);
    ecat_pd_cpu1_out_u16(lay->slave[n - 1].out_off + 0, y);   /* 写本地输出映像 */
    ecat_pd_cpu1_enable_outputs(1);           /* CPU1 驱动输出                     */
}
ecat_pd_cpu1_end();                           /* 整个输出映像一次发布               */
```

- `begin()` 返回 `ECAT_PD_RD_NEW`（新映像）、`SAME`（没有新映像，本地拷贝不变）、`NONE`（没有布局：CM 还没进周期、已停止、映像太大）、`BUSY`（3 次都没拿到一致拷贝，保留旧的）。
- 新鲜度：`ecat_pd_cpu1_in_info()`（周期号、WKC、标志、这一帧带的 CPU1 映像号 `out_seq`、跳过的映像数 `missed`、`t_send/t_pub/t_read`）、`ecat_pd_cpu1_in_valid()`（WKC 对）、`ecat_pd_cpu1_outputs_applied()`（WKC 对并且所有从站已确认在 OP，即 `ECAT_PD_IF_OP`；只有它能说明这一帧的输出被从站应用了）、`ecat_pd_cpu1_in_age_us()`（现在 − 发布时刻）。CM 停了以后 `begin()` 一直返回 `SAME`（`in_age_us` 增长）或 `NONE`（布局撤回），由应用决定故障反应。
- 访问函数：`in_u8/u16/u32/bit`、`out_u8/u16/u32/bit`、`out_get_u16`，偏移是映像里的字节偏移（位访问用 8 × 字节 + 位），任意字节偏移都可以，越界的访问被忽略并计入 `g_pd_cpu1.bad_offset`。
- 统计 `g_pd_cpu1`：`rd_new/rd_same/rd_none/rd_busy/retries/missed/layouts/layout_drops/published/not_published/bad_offset`。
- IPC 计数器在 CPU1 上用 `__disable_interrupts()` 保护读取（读 COUNTERL 会锁存 COUNTERH，driverlib `ipc.h` `IPC_getCounter`）。
- 体积（map，16 位字）：`ecat_pd_cpu1.obj` 代码 1305 字，本地 RAM 约 680 字（两份输入映像 + 一份输出映像 + 布局拷贝；另外 1176 字是两个 MSGRAM 块）；演示 `ecat_pd_demo.obj` 代码 2111 字、常量 436 字、RAM 646 字（含 200 字的行缓冲）。

### 15.6 演示（`ecat_cpu1_esc_pd`）

- 触发：默认 CPU timer 0（SYSCLK，周期 1 ms，C2000Ware `timer_ex1_cputimers.c` 的初始化顺序，调试器暂停时停止），和主站周期不同步；`ECAT_PD_DEMO_TRIGGER=1` 时每个输入映像一次（`INT_CMTOCPUXIPC4`），和主站同步。
- 每个 tick：`begin()`；按名字前缀 `ECAT_PD_DEMO_NAME`（默认 `"C2K_ESC_TEST"`）+ 32/32 bit 找演示从站（hw/run3 的从站 2）；输出字 0 = tick 号低 16 位，字 1 = 它的反码；找到从站后才打开 CPU1 的输出；`end()`。
- 检查和测量（都用 IPC 计数器，两核同一时基）：`pub->read`（CM 发布 → CPU1 读到）、`send->read`（帧发出 → CPU1 读到）、`frame lag`（发布一个输出映像 → 读到带着它的那一帧的输入映像，单位 tick）、`echo lag`（写出 tick 号 → 从从站输入字 1 读回，包括从站自己的 PDI 循环）、从站计数器（输入字 0）是否前进。回显只在带 `OUT_CPU1` 和 `OP` 的帧上评估；不带 `OUT_CPU1` 的帧（CPU1 还没拿到输出，或者丢失后主站自己的图案）让检查重新预热（`foreign`），WKC 对但没有 `OP` 的帧（有从站没确认在 OP）也让检查重新预热（`notop`）。
- `ECAT_PD_DEMO_PAUSE_AT=N`：从第 N 个 tick 起 `ECAT_PD_DEMO_PAUSE_TICKS`（300）个 tick 什么都不做（不读、不发布、没有心跳），模拟挂死的控制环，用来在板上测试主站的丢失处理（连调试器会经 GEL 复位核，所以不靠调试器）。ESC 的 PDI 侧照常运行。
- 日志：每秒两行，和 CM 的日志共用 SCI，只在行边界切换，不阻塞（`ecat_pd_demo_log_pump()` 只往 16 级 TX FIFO 的空位写）：
  - `C1: pd tick N slave 2 | in new a same b miss c busy d inval e c1-frames f | pub->read x..y send->read x..y us exec z us | frame lag 1:a 2:b`
  - `C1: pd echo s2 ok a stale b mism c warm d foreign e notop f | lag 2:a 3:b | cnt +a =b jump c run d`（CPU1 的两行都是这一秒的增量）
  - CM 还没进周期时：`C1: pd tick N: no master layout yet (CM not cyclic)`。
- 统计在 `g_pd_demo`（调试器可读）。

### 15.7 延迟：从 CPU1 输出到线上、从线上到 CPU1 输入，各几个周期

记号：T = 主站周期（1 ms）；`exec` = 发送 + 接收（hw/run3 实测 37–41 µs）；`c_o`、`c_i` = `pd_cm_outputs` / `pd_cm_inputs` 的耗时（板上未测，日志 `cost o/i`）。

| 路径 | CPU1 用定时器（默认，异步） | CPU1 由 IPC 标志触发（同步） |
|---|---|---|
| CPU1 写完输出映像 → 帧发出（CM 的 `out age`） | 等到下一个主站周期起点：0 … 1 个周期，再加 `c_o`。均匀分布还是固定值取决于两个时钟的相位（见下） | ≈ T − (`exec` + `c_i` + 中断延迟 + 控制计算)，恒定 |
| 帧经过从站 → CPU1 读到输入（`send->read`） | `exec` + `c_i` + 0 … 1 个周期 | `exec` + `c_i` + 中断延迟（几十 µs） |
| frame lag：CPU1 发布输出 → 读到带它的那一帧的输入 | 1 或 2 个 tick | 恒为 1 个 tick |
| 传感器（帧 k 经过从站时锁存）→ 执行（用它算出的输出随帧经过从站） | 1 … 3 个周期 | 恒为 1 个周期（单帧轮询主站、"接收后计算"能做到的最小值） |
| 经过从站回显（演示的 echo lag） | 再加上从站应用的延迟（28388 的 PDI 回显由 CPU1 主循环大约每 1 ms 做一次，不同步） | 同左，但主站这一侧是固定的 |

- 时钟关系：CPU timer 0 和 IPC 计数器都是 SYSCLK。不开 DC 时 CM 的周期网格就是 SYSCLK 的整数倍，所以两个 1 kHz 是**同频、相位固定**（由启动时刻决定，随机），`out age` 和 `pub->read` 是一个常数加几 µs 抖动；如果相位恰好让 CPU1 的发布落在 CM 读取的几 µs 之内，会出现成对的 `reuse` + `skip`（某个周期没拿到新映像，下一个周期跳过一个）。打开 DC（`APP_DC=1`）时 CM 的周期跟着参考时钟（F28P65 的晶振）走，相位会慢慢扫过整个周期（频差 50 ppm 时每 20 s 一圈），每扫过一次出现一对 `reuse` + `skip`。要确定的延迟就用同步触发（`ECAT_PD_DEMO_TRIGGER=1`）。
- 主机上的数字（§15.8）是 Linux + veth 的，不能当作 CM 的预期；结构（frame lag 恒为 1、echo lag 恒为 2）在主机上验证过。

### 15.8 主机测试（LubanCat，2026-12-09，实际运行）

运行方式：源码 tar 到 `/root/ecat/impl2_pd/src/`，`BASE=/root/ecat/impl2_pd NSM=i2m NSS=i2s IF_M=i2m0 IF_S=i2s0 bash src/soem_port/test/host/run_host_tests.sh`。私有 netns `i2m`/`i2s` + veth `i2m0`/`i2s0`，结束时删除；没有碰 end0、ecsim/ecigh、IgH 和别人的目录。

最后一次完整运行（源码和 PC 上 md5 一致，53 个文件）：T0–T6、T8、T9 PASS；T7 有 1 项 FAIL（见下面最后一条）。日志拷回了 PC：`soem_port/test/host/results/logs/summary_pd.txt`（完整摘要），`results/logs_pd/`（T8/T9 日志、第一次运行和 T7 重跑的摘要）。LubanCat 上的 `/root/ecat/impl2_pd` 结果拷回后已删除。

| 测试 | 内容 | 结果 |
|---|---|---|
| T8 功能 | `test_pd.c`：`ecat_pd_cm.c` 和 `ecat_pd_cpu1.c` 原样链接在一起，MSGRAM 换成普通内存，假时钟。布局导出/接受、访问函数（非对齐、越界）、owner cpu1/app/hold/zero、超时边界（正好 10 ms 仍是 cpu1，多 1 ns 就丢失）、detach / 关输出、重复和跳过的映像、两边的撕裂拷贝（把序号字设成写者重用缓冲时的值）、布局变化、映像太大、CM 重启、CPU1 旧块、输入年龄、IPC 标志 | 82 项全部通过 |
| T8 压力 | 两个线程（CM 角色、CPU1 角色）不停地在 256 B + 256 B 的映像上互相读写 10 s，每个交出的映像逐字检查 | CM 802 万周期、CPU1 拥有的 IOmap 检查 802 万次，**0 个不一致**；CPU1 635 万 tick、新输入映像检查 634 万次，**0 个不一致**；检测到并重试的竞争：CM 3 次、CPU1 44 次（`busy` 0、`torn` 0）。去掉屏障的对照构建同样 0 个不一致（CM 重试 56、torn 9）：这个测试在这台机器上**不能证明**屏障是必需的 |
| T9 定时器 | `ecat_app.c`（`APP_PD=1`）对 esc_sim 2 个从站，5000 个周期；另一个线程跑 CPU1 演示（1 ms 定时器，不同步），驱动从站 1；3.5 s 时 CPU1 "停住" 300 ms | WKC 错误 0；`takeovers 2 losses 1`；`torn 0 lay_mism 0`；`out new 4671 reuse 39 skip 29`（这次两个 1 ms 的相位几乎重合：`age` 大多约 40 µs，最小/平均 2/43 µs，最大 10 ms 是停住期间重复的映像）；CPU1：`in new 4678 busy 0 missed 321`（300 个在停住期间），回显 `ok 4675 stale 0 mismatch 0`，echo lag `1:21 2:4624 3:30`，frame lag `1:4668 2:9`，`pub->read 41..995 µs`、`send->read 55..1007 µs`；停住期间主站自己的回显检查恢复：`ok 578 mismatch 0 stale 0`；`foreign 1`（CPU1 恢复后读到的第一个映像还是主站自己的输出，回显检查重新预热） |
| T9 同步 | 同上，`HOST_PD_TRIGGER=1`：每个输入映像一次 CPU1 tick（IPC 标志在主机上是信号量） | frame lag 1 = 4998/4998，echo lag 2 = 4997/4998（1 次 lag 1），`notify-busy 0`，`c1 behind max 1`，`age 409/951/981 µs`（≈ 1 周期 − 收发 − 唤醒），`pub->read 8..451 µs`（Linux 唤醒） |
| T9 暂停 | 演示自带的 `ECAT_PD_DEMO_PAUSE_AT=3500` + `APP_PD_LOSS_POLICY=1`（zero） | CPU1 日志 `PAUSED 300`；owner 变化 3 次（app → cpu1 → zero → cpu1），`takeovers 2 losses 1`；zero 策略下主站自己的回显图案一直关着（主站回显 `ok 0`，policy app 时约 580）；CPU1 回显 `mismatch 0` |
| T3、T6 回归 | 回显重新预热的修改（§15.4） | T3 帧比较和以前相同；T6 LRW：每站 `ok 4999 + warmup 1`，lag 全部为 1；`-L`：`ok 4996 + warmup 2 + skip 2`，lag 全部为 2 |

运行历史（如实记录）：
- 第一次完整运行（PD 代码比最后版本少了演示的暂停选项和 `pd:` 行的 `cost`）：T0–T8 PASS；T9 有 2 项 FAIL，都是我写错的检查，不是代码问题：主站停止后演示把 `slave` 清 0，所以最后的值是 0；停住的 CPU1 在停住期间根本不读输入，所以 `foreign` 每次接管后只有 1 左右，不是 100 以上。改了这两项检查（改为从 `[c1]` 日志行确认演示驱动的是从站 1，`foreign >= 1`），加了暂停 + zero 的第三个用例。
- 最后一次完整运行：T7 的 `app_dc_stall_cm8`（实现者 1 的模拟器冻结用例，`APP_PD=0`）有 1 项 FAIL：冻结期间的一秒里每个从站 88 次回显 mismatch（lag > 1000）。这个二进制和第一次运行时的 md5 完全相同（那次 mismatch 0），之后单独重跑 T7 也通过（stale 10、mismatch 0）。所以是这个冻结用例**偶发**的结果，原因没有查清（推测和冻结后积压回帧按 index 配对有关；第二阶段评审查清并修复：旧应答被当成 AL 状态 → 状态检查把在 OP 的从站重配置 → 约 88 个周期的 SAFE-OP 被回显检查算成 mismatch，§17）；本节的修改在这个二进制里只有 `echo_restart()`，而它只在第一个周期执行一次。两次运行的日志都在 `results/logs_pd/`（`app_dc_stall_cm8_run2_FAIL.log`、`app_dc_stall_cm8_rerun_PASS.log`）。

### 15.9 对已上板验证镜像的影响（本次实测比较）

用一个小脚本比较 ELF 里所有要装载的段（名字、地址、内容；不比较调试信息），修改前的 .out 先存了副本：
- `ecat_cpu1`、`ecat_cpu1_esc`（CPU1_RAM、CPU1_FLASH）：**装载内容完全相同**。.out 文件的 SHA-256 变了（`ecat_cpu1_esc` CPU1_FLASH `34fce9c3…` → `30b260ee…`），只是因为 `cpu1_main.c` 加了 `#if ECAT_CPU1_WITH_PD` 段、`ecat_ipc.h` 末尾加了注释，调试信息里的行号变了。
- `ecat_cm_probe`（CM_RAM、CM_FLASH）、`ecat_cm_slaveinfo_only`：装载内容完全相同。
- `ecat_cm_slaveinfo`、`ecat_cm_master`：不同，`.text` 多 40 / 36 B，只来自回显检查的 `echo_restart()`（§15.4；其它段的差别是 `.text` 里函数地址移动的结果）。新的 SHA-256：`ecat_cm_slaveinfo` `ee95ac42…92e931c6`，`ecat_cm_master` `ff6d655e…d44408`（§14.6 里写的 `86bd1b51…` 已经过时）。`ecat_cm_slaveinfo` 默认 `echo_check = 0`，这段代码只在回显检查被打开的那个周期执行一次；`ecat_cm_master` 里第一次启动时它什么都不改。主机 T3（帧比较）、T6（回显）重跑结果和以前相同。
- 所有默认 target（8 个配置，含新的 `ecat_cm_pd`）+ `ecat_cpu1_esc`（2 个配置）+ `ecat_cpu1_esc_pd` `--rebuild --strict`：0 warning / 0 error，地址检查全部通过。

### 15.10 上板测试计划（给主会话；本次没有运行任何一步）

> **注（2026-12-09 之后）**：这个计划已经在板子上跑过，结果见 `hw/run4/RESULTS.md`（s3、s6、s7）和本文 §18。下面的文字保持写计划时的原样。

前提和 hw/run3 相同：J4 只接链头（28388 J4 → F28P65 → 28388 J5），绝不接局域网。镜像（本次最后一次构建）：`out/ecat_cpu1_esc_pd/CPU1_FLASH/ecat_cpu1_esc_pd.out`（SHA-256 `c7a75767…bad534b9`，默认选项：定时器触发、不暂停）、`out/ecat_cm_pd/CM_FLASH/ecat_cm_pd.out`（`562edd30…c494d1d`）。下面第 2、3 步的变体会覆盖同一个 CPU1 输出文件，做完要用默认选项重新构建。（这两个哈希已过时，当前的见 §17.5。）

1. 基本运行（CPU1 定时器触发）：
   ```bash
   cd E:/C2000
   python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc_pd E:/C2000/ecat_master/cm/out/ecat_cm_pd \
       --board f28388d --any-out --baud 115200 --uart-seconds 40 \
       --expect "C1: process-data demo" --expect "all slaves OP" --expect "cyclic loop" --expect "pd: layout 0x" \
       --expect "pd: owner cpu1" --expect "C1: pd echo s2 ok"
   ```
   预期（数值是推断）：
   - `C1: ESC init flags=0x....`、`C1: CM released from reset`、`C1: process-data demo: 1 kHz CPU timer 0, slave "C2K_ESC_TEST"`；CM 进周期之前每秒一行 `C1: pd tick N: no master layout yet (CM not cyclic)`。
   - CM：`echo check: slave 2 "C2K_ESC_TEST" ... on`、`all slaves OP`、`cyclic loop: ... expected WKC 3`、`pd: layout 0x........: 2 slave(s), O 4 I 4 bytes, cycle 1000000 ns; CPU1 timeout 10000 us, loss policy app, IPC flag 0x10 on`、`pd: slave 2: out off 0 bits 32.0, in off 0 bits 32.0`。
   - 每秒：`cyc N wkc 3/3 ...`（和 hw/run3 一样）；`pd: owner cpu1 (chg 1 lost 0) c1 attached | out new ~1000 reuse ~0 skip ~0 torn 0 | age a/b/c us ...`，a ≈ c（相位固定，差几 µs），值在 0–1000 µs 之间随机；`lay-mism 0`；`cost o/i` 估计各几 µs。
   - CPU1：`C1: pd tick N slave 2 | in new ~1000 same ~0 miss ~0 busy 0 inval 0 c1-frames ~1000 | pub->read x..y send->read ... | frame lag 1:… 或 2:…`；`C1: pd echo s2 ok ~1000 stale 0 mism 0 warm 0 foreign 0 notop 0 | lag 2:… 3:… | cnt +~1000 =… jump 0`（echo lag 估计 2–4 个 tick）。
   - 回显检查被 CPU1 接管后，CM 的 `echo s2:` 行不再出现新的计数（只在 app 拥有输出时评估）。
2. 丢失和接管：`python build.py ecat_cpu1_esc_pd -D ECAT_PD_DEMO_PAUSE_AT=25000 --strict`，同样的 `c2k run`（`--uart-seconds 45`，加 `--expect "lost 1"`）。预期：开机约 25 s 时 CM 一行 `pd: owner app (chg 2 lost 1)`，同一秒里 CM 的回显检查恢复：`echo s2:` 的 `ok` 在暂停期间增加约 290（CM 的 `echo s2:` 行打印的是累计值，不是每秒值），`mism 0`，`warm` 增加 1–3；CPU1 一行 `... PAUSED 300 ...`（暂停可能跨两个日志窗口，例如 200 + 100）；CPU1 恢复后的那一行 `foreign 1`–`2`（CPU1 的行是每秒增量；暂停期间 CPU1 根本不读输入，只有恢复后读到的第一个、仍带主站自己输出的映像才计 1，§15.8）；再下一秒 `pd: owner cpu1 (chg 3 lost 1)`。暂停期间 CM 的 `pd:` 行显示 `c1 absent`（心跳不动，§17）。
3. 同步触发：`python build.py ecat_cpu1_esc_pd -D ECAT_PD_DEMO_TRIGGER=1 --strict`，同样运行。预期：`frame lag 1:~1000` 且没有别的 bin；`pub->read` 只有中断延迟（几 µs）；CM 的 `age` ≈ 1000 µs − `exec` − 计算，几乎不变；echo lag 集中在 1–2 个值（取决于 PDI 回显循环）。
4. 回退：CPU1 用 `ecat_cpu1_esc`（没有 PD）、CM 用 `ecat_cm_pd`：`pd: owner app ... c1 absent`，`notify-busy` 每周期加 1（没人确认标志，无害），其它和 `ecat_cm_slaveinfo` + 回显检查相同。
5. 回归（**必做，而且要在第 1 步之前做**）：见 §16.7 第 0 步。
6. 调试器（可选，连接会经 GEL 复位核）：CM `g_pd`、`ecat_pd_cm`（0x20082800）；CPU1 `g_pd_cpu1`、`g_pd_demo`、`ecat_pd_c1`（0x039200）。

出问题时：

| 现象 | 说明 |
|---|---|
| CPU1 一直 `no master layout yet` | CM 没进周期（看 CM 的日志），或者 CM 镜像不是 `ecat_cm_pd` |
| `pd: ... c1 absent` | CPU1 不是 `ecat_cpu1_esc_pd`，或者演示没找到从站（CPU1 行 `slave 0`：名字/位数不符，例如 SII 改过） |
| `torn` 或 CPU1 `busy` 持续增长 | 一致性协议在硬件上的假设不成立（例如 32 位访问不是原子的）——需要报告 |
| `lay-mism` 增长 | CPU1 用的是旧布局（CM 重启过而 CPU1 没跟上），应该只在重启后出现一次 |
| `reuse`/`skip` 成对、稳定增长 | CPU1 发布时刻和 CM 读取时刻几乎重合（相位，§15.7），不是错误；需要确定延迟就用同步触发 |
| CPU1 `inval` 增长 | WKC 不对（和 `cyc` 行的 err 对照） |
| CPU1 echo `mism` > 0 | 回显的值不是 CPU1 写过的：PDI 回显没在跑，或者输出不是 CPU1 的（看 `c1-frames`） |

### 15.11 没有验证的 / 风险

- **CM 和 CPU1 上都没运行过。** MSGRAM 的实际访问时间、`pd_cm_outputs/inputs` 在 CM 上的耗时（会推迟帧的发送，日志 `cost`）、CPU1 中断的执行时间（`exec`）、IPC 标志中断都只编译过。
- 一致性协议假设两核对 MSGRAM 的 32 位对齐访问都是一次总线访问（C28x `MOVL`、M4 `LDR/STR`）；这是按指令集推断的，没有查到 MSGRAM 仲裁的文字说明。即使不成立，序号检查也会发现撕裂的拷贝（计入 `torn` / `busy`），只是不能保证每次都发现被撕裂的序号字本身。
- 主机压力测试里，去掉屏障的构建同样 0 个不一致（§15.8），所以这个测试**没有证明**屏障在这台主机上是必需的；屏障按 ARM 架构规则保留。C28x 不加屏障是推断（volatile、按序、没有缓存）。
- 定时器模式下的相位由启动时刻决定，每次上电不同，`out age` 和 frame lag 的分布也会不同。
- `ecat_pd_demo_log_pump()` 在发自己的行时（约 10–17 ms/秒）不转发 CM 的日志，CM 日志环（1 KB）要暂存这段时间的输出；按现在的日志量（每秒约 0.5 KB）足够，推断。
- CPU1 定时器中断会抢占主循环里的 ESC 回显（`esc_cpu1_poll`），推迟一次 SM1 写几 µs；两者不共享任何数据。
- 演示只驱动一个从站，其它从站的输出是 0（CPU1 拥有输出时整个输出映像都来自 CPU1）。

## 16. B 阶段：周期放进定时器中断，抖动测量（2026-12-09，编译 + 主机测试，未上板）

目的：research/02 §7.3 的 B 阶段。进 OP 之后，过程数据交换由 CM 的定时器中断驱动；状态检查和恢复、日志、0x092C、邮箱/SDO 这类会阻塞的工作放在主循环里，不再让周期停下来。另外加了抖动测量：每周期两个 GPIO 测试点（给示波器），以及 `g_ecat.isr_*` 里的周期起点迟到量直方图和中断执行时间直方图。

**本节所有内容都没有在 CM 上运行过。** 做过的只有：用 armcl / cl2000 编译（`--strict` 0 warning）、ELF 装载内容比较、反汇编检查、调用图栈深估算，以及 LubanCat 主机测试（T1b、T10，§16.6）。中断调度本身（CPU timer、NVIC、BASEPRI、中断延迟）在主机上**测不了**：主机上用一个 SCHED_FIFO 线程扮演中断，验证的是“中断里做什么、主循环做什么”的分工和数据交接，不是 Cortex-M4 的时序。板子、调试器、COM 口都没碰；`third_party/SOEM` 仍是 v2.0.1、`git status` 为空、0 个 patch；C2000Ware 没动。

### 16.1 文件、选项、target

| 文件 | 改动 |
|---|---|
| `cm_slaveinfo/ecat_app.c/.h` | `APP_ISR=1` 时：`ecat_app_isr()`（一个周期，中断里调用）、`cyclic_isr()`（主循环）、统计 `g_ecat.isr_*`、新的日志行。`APP_ISR=0` 时轮询循环原样编译（`#if !APP_ISR` 包住，代码一字未改） |
| `cm_slaveinfo/ecat_isr_cm.c/.h`（新） | CM 平台部分：CM CPU timer 0 + NVIC、`app_isr_*` 钩子、测试点 `app_scope()`、统计 `g_isr_cm`、结束时一行 `isr summary:`。只在 `ecat_cm_isr*` 里编译 |
| `cm_slaveinfo/main_cm.c` | `#if APP_ISR`：include 和结束时的 `isr_cm_summary()` |
| `soem_port/osal/f2838x_cm/osal_defs.h`、`osal.c` | port 选项 `OSAL_F2838X_CM_LOCK_BASEPRI`（默认 0 = 原来的空操作 mutex，代码不变）；非 0 时 SOEM 的 mutex 用 BASEPRI 实现，另有 `osal_f2838x_cm_irq_lock/unlock()` |
| `soem_port/oshw/f2838x_cm/oshw_mac_f2838x_emac.c`、`oshw_mac.h` | 同一选项打开时，`nic_send()`、`nic_recv()`、`nic_service()` 前后屏蔽周期中断；默认构建的代码不变 |
| `cm_common/cm_time.c` | `CM_TIME_IRQ_SAFE=1` 时 `cm_ticks()` 在 PRIMASK 下读 IPC 计数器（原因见 §16.2 第 7 条）；默认不变 |
| `common/ecat_ipc.h` | 新标志 `ECAT_C1F_SCOPE_TO_CM`、测试点引脚号 `ECAT_SCOPE_PIN_CYCLE`(27) / `ECAT_SCOPE_PIN_ISR`(9)（只有宏，不影响已有镜像的代码） |
| `cpu1/cpu1_main.c` | `ECAT_CPU1_SCOPE_PINS=1` 时把 GPIO27、GPIO9 设成 GPIO 输出（先写 0）后交给 CM，置 `ECAT_C1F_SCOPE_TO_CM`；默认 0 |
| `build/targets.py` | 新 target（下表）；`ecat_isr_cm.c` 从其它 SOEM 镜像中排除，所以它们编译的文件和以前完全相同 |
| `soem_port/test/host/`：`main_host.c`、`test_osal.c`、`fake_driverlib/driverlib_cm.h`、`run_host_tests.sh`、`pcap_dgrams.py` | 主机上的“中断”线程、BASEPRI 单元测试、T1b、T10；`stats` 多一行邮箱写计数 |

| target | 核 | 内容 | 默认构建 |
|---|---|---|---|
| `ecat_cm_isr` | CM（CM_FLASH） | `ecat_cm_pd` 的选项（回显检查 + CPU1 过程数据接口）+ `APP_ISR=1`、`OSAL_F2838X_CM_LOCK_BASEPRI=0x20`、`CM_TIME_IRQ_SAFE=1` | 是 |
| `ecat_cm_isr_dc` | CM（CM_FLASH） | 同上 + `ecat_cm_master` 的 `APP_ID_POLICY=2`、`APP_DC=1`（DC 的 PI 在中断里） | 是 |
| `ecat_cpu1_esc_scope` | CPU1（RAM + FLASH） | `ecat_cpu1_esc` + `ECAT_CPU1_SCOPE_PINS=1`（同一组源文件，多一个宏） | 否（和 `ecat_cpu1_esc` 一样，cpu1_esc 由别人维护） |

配对：
- 示波器 + 主站自己的回显检查：CPU1 `ecat_cpu1_esc_scope` + CM `ecat_cm_isr`（或 `ecat_cm_isr_dc`）。
- CPU1 控制环 + 中断周期：CPU1 `ecat_cpu1_esc_pd` + CM `ecat_cm_isr`（没有测试点信号，除非 CPU1 用 `-D ECAT_CPU1_SCOPE_PINS=1` 重新构建）。
- 不配合 PD 的 CPU1 时，`pd:` 行显示 `c1 absent`，`notify-busy` 每周期加 1（无害，§15.10 第 4 步）。

选项（`ecat_app.h`）：`APP_ISR`（默认 0）、`APP_ISR_SPIN_US`（20：中断比截止时刻提前多少 µs 触发，然后在时基上等到截止时刻；0 = 中断一来就发）、`APP_ISR_MIN_ARM_NS`（2000）、`APP_ISR_EARLY_NS`（5000）、`APP_ISR_HIST_LOG_S`（10：每 10 s 打印一次直方图）、`APP_ISR_SDO_MS`（0：关；> 0 时主循环每这么多 ms 读一次从站 `APP_ISR_SDO_SLAVE` 的 SDO 0x1000:00，测试选项）、`APP_ISR_SDO_SLAVE`（1）、`APP_ISR_SDO_TIMEOUT_US`（100000）；第二阶段评审修复（§17）加了 `APP_RX_MIN_US`（60：接收超时被按帧限制到低于它时日志告警）和 `APP_ISR_LOG_ROOM`（256：主循环只在日志环里至少还有这么多字节空位时才写下一行）。

构建：

```bash
cd E:/C2000/ecat_master/cm/build
C:/Python314/python build.py ecat_cm_isr ecat_cm_isr_dc ecat_cpu1_esc_scope --strict
# 变体（都只影响同一个 out/ 目录，做完用默认选项重新构建）：
C:/Python314/python build.py ecat_cm_isr -D APP_ISR_SPIN_US=0 --strict      # 不等待：起点 = 中断入口（对比用）
C:/Python314/python build.py ecat_cpu1_esc_pd -D ECAT_CPU1_SCOPE_PINS=1 --strict   # PD 演示 + 测试点
```

### 16.2 设计

**1. 定时器和时间模型。** CM CPU timer 0（`CPUTIMER0_BASE` 0x40084000，`INT_TIMER0` = 64，`driverlib_cm/inc/hw_memmap.h:84`、`inc/hw_ints.h:104`），计数时钟是 CMCLK（TI 的 `examples/cm/timer/timer_ex1_cputimers.c` 用 `CM_CLK_FREQ` 算周期；125 MHz）。`app_isr_start()` 先让定时器自由跑 2 ms，对着 IPC 计数器量出实际频率（偏离 125 MHz 超过 0.5 % 就用实测值），日志一行 `cycle interrupt: CPU timer 0 at ... Hz (measured ...)`。时间网格仍然是轮询版的：绝对截止时刻 `next`（osal 时基，ns），DC 的 PI 照旧在 `next += period + toff` 里移动它。每次中断末尾，`app_isr_arm(next - spin)` 用“目标时刻 − 现在”换算成定时器 tick（Q24 乘法，32×32 位），写 PRD 再 `CPUTimer_startTimer()`（重装 TIM 并运行，`cputimer.h:286-292`）。每次都相对新读的“现在”编程，误差不累积。

**2. 一个周期（`ecat_app_isr()`）：**
```
中断入口 (GPIO9 = 1, 记 te)
  ├─ 本帧输出：pd_cm_outputs() / 回显图案 / write_outputs（和轮询版相同，只是放在等待之前）
  ├─ app_isr_spin(next)：在 IPC 计数器原始值上忙等到截止时刻（每次读几个时钟周期）
  ├─ t0, GPIO27 = 1 → ecx_send_processdata → ecx_receive_processdata(rx_timeout) → GPIO27 = 0, t1
  ├─ 统计（和轮询版相同的 g_ecat 字段）、pd_cm_inputs()、回显检查、dc_pi()
  ├─ next += period + toff；赶不上的截止时刻跳过并计 overrun；app_isr_arm(next - spin)
  └─ 中断统计和直方图；主循环要求时关闭一秒窗口 (GPIO9 = 0)
```
- 为什么先发后收、都在同一个中断里（不是 `ec_sample` 那种“先收上一帧、再发”）：这样第 k 帧带的就是第 k 个周期算出的输出，§15.7 的延迟表不变；发送时刻只由等待的结束决定，最确定。代价是中断里忙等约 40 µs 的往返（hw/run3：send+receive 37–41 µs）。按 hw/run3 的数字估计中断约 65–75 µs / 1 ms（≈ 7 % CPU，推断）。
- 为什么提前 20 µs 进中断再等：中断入口会被推迟——Cortex-M4 的 12 个周期中断延迟、flash 等待、以及主循环里屏蔽中断的小段（第 4 条）。等待把这些吸收掉，发送时刻只剩等待循环的粒度（推断亚 µs）。代价：每周期约 20 µs 忙等（2 %）。`APP_ISR_SPIN_US=0` 可以直接看中断时序（对比用）。
- 一个周期的所有输出（CPU1 映像或回显图案）在等待之前就写好，所以等待结束到发送之间只有一次 GPIO 写。

**3. 主循环（`cyclic_isr()`）**：每 100 ms `app_background()`（NIC 维护、LED2、MMC、mutex 误用检查），中断要求时 `check_state()`（阻塞，可能几百 ms；中断照常跑），每秒 `cyc` 行和本节的新行，DC 时每 10 ms 读一个 0x092C（不再需要 400 µs 余量，中断随时可以插进来），`APP_ISR_SDO_MS` 打开时的 SDO 读。轮询版的 `APP_BG_SLACK_US` 在这里不用了。第二阶段评审修复（§17）之后：慢的启动工作（`cyclic loop` 等日志行、`pd_setup()`、`app_isr_start()` 的 2 ms 定时器校准、`app_log_flush(200)`）在 `isr_prepare()` 里、**OP 请求之前**做，进 OP 后立即 arm 中断，再打 `cycle interrupt: on`；每秒的几行日志一行一行地写，只在日志环里有 `APP_ISR_LOG_ROOM` 字节空位时才写下一行（以前一次写完，带直方图的那一秒约 1.1–1.5 KB，超过 1 KB 的环会丢行）。

**4. 互斥：BASEPRI。** 中断的 NVIC 优先级 = 1（`Interrupt_setPriority(INT_TIMER0, 0x20 >> 5)`，F2838x CM 有 3 个优先级位，`inc/hw_ints.h:117-118`）。
- port 的 SOEM mutex（`OSAL_F2838X_CM_LOCK_BASEPRI=0x20`）：在线程模式加锁时把 BASEPRI 抬到 0x20（屏蔽优先级 1–7，也就是这个中断），对所有 mutex 计嵌套数，最外层解锁时恢复原值；在中断里（ICSR.VECTACTIVE ≠ 0）加锁什么也不做——中断运行时主循环不可能在跑。BASEPRI 用 TI 内建函数 `_set_interrupt_priority()` 写（`driverlib_cm/cpu.h:278`，它也是 `CPU_setBASEPRI()` 的实现）；反汇编确认它是 `MRS R0, BASEPRI` + `MSR BASEPRI, R1`，返回旧值。
- 误用计数（`osal_f2838x_cm_mutex_misuse()`，主循环每 100 ms 检查，变化时日志 `osal: N mutex misuse(s)`）：线程模式对已持有的 mutex 再加锁；或者在中断里发现 mutex 被持有——说明锁没有屏蔽住中断（优先级配错）。
- 这样成立的理由（research/02 §7.3，本次核对了 port 的 nicdrv.c）：主循环持锁的时间都很短（`ecx_getindex` 的下标分配、`ecx_inframe` 的一次收帧和拷贝、邮箱池/队列操作）；中断从不等主循环；主循环在 `ecx_srconfirm` 里忙等时不持锁；双方读到对方的帧时，靠 SOEM 的缓冲状态机归位（port 的 `oshw/f2838x_cm/nicdrv.c:453-471`：中断在收自己的帧时拿到主循环的应答，就存进对方下标、标 RCVD；主循环加锁前后各查一次 RCVD，`nicdrv.c:391-404`。行号是第二阶段评审修复加了 `ecx_rx_matches()` 之后的，以前这里写的 383-401 / 328-348 是修复前的）。
- SOEM 没加锁的地方：`ecx_outframe()` 直接调 `oshw_mac_send()`（port `nicdrv.c:283-298`；上游 linux 版同样不加锁，靠 socket 自身线程安全）。所以 MAC 胶水自己在 `nic_send()` / `nic_recv()` / `nic_service()` 前后屏蔽中断（这三个碰 DMA 描述符环和 DMA 状态位，NIC 层不可重入）。等 TX 空槽（最多 500 µs）和 `nic_link_update()` 的 MDIO 读（每次约 64 µs，中断不用的寄存器）不屏蔽，免得中断被推迟几十 µs。
- 估计主循环屏蔽中断的最长时间：一次 `nic_send` 或一次收帧加两次拷贝（最长帧 1.5 KB），推断 ≤ 15 µs，小于 20 µs 的提前量；没有在 CM 上测过，§16.3 的 `entry` 直方图就是用来看这个的。

**5. 共享数据规则。** `g_ecat` 的计数器由中断写、主循环读（32 位字；64 位的 `cycles` 可能读到撕裂值，只用于日志）。一秒窗口（`isr:` 行、DC 的 `dc:` 窗口、`pd:` 窗口）由中断填、也由中断关：主循环把 `s_win_req` 加 1，中断在下一个周期末尾关窗口并回应，主循环等最多 3 个周期，等不到就屏蔽中断后自己关（计 `win_timeouts`）。0x092C 的窗口属于主循环。中断只置 `s_need_check`，`check_state()` 由主循环做。中断里没有任何日志调用。

**6. EC_MAXBUF。** 主循环的阻塞调用（状态检查、0x092C、邮箱）可能正好有一帧在路上，所以要求 `nsegments + (BlockLRW ? 1 : 0) + 1 ≤ EC_MAXBUF`，映射后检查，不满足就停（日志 `... + 1 for the main loop > EC_MAXBUF`）。hw/run3 的链是 1 段：2 ≤ 4。选项文件没改（改了会影响所有已上板的镜像）。

**7. `cm_time.c` 的 IPC 计数器读。** 读 COUNTERL 会锁存 COUNTERH（`driverlib_cm/ipc.h:712-716`）。主循环（日志时间戳、`app_log_flush`）在两次读之间被中断打断、而中断也读了计数器的话，主循环会拿到旧的低 32 位配新的高 32 位（跨低位回绕时差 2^32 tick = 21 s）。所以 ISR 镜像用 `CM_TIME_IRQ_SAFE=1`，像 osal 一样在 PRIMASK 下读。

**8. 邮箱。** 中断里**不**调 `ecx_mbxhandler()`：它的 FPRD/FPWR 每次最多等 `EC_TIMEOUTRET` = 2 ms（`src/ec_main.c:1318`、`1326`、`1346`、`1535`），丢一帧就会占掉两个周期。邮箱在主循环里用阻塞调用做（非 cyclic 邮箱模式，`ecx_SDOread` → `ecx_mbxsend`/`ecx_mbxreceive`）。`APP_ISR_SDO_MS` 是演示和测试用的（主机 T10 用它压测）；硬件上默认关，因为 hw/run3 链上两个从站的 CoE 支持没有核实过。

**9. DC。** `dc_pi()` 原样在中断里调用，输入还是 `t0`（发送时刻）和 `ctx.DCtime`，输出 `toff` 移动下一个截止时刻；粗调一步、锁定、过滤门限都不变（§14.4）。0x092C 在主循环里读。主机 T10 在 +200 ppm 下：积分项 199 ns/周期（理论 200），10000 个样本全部用上（§16.6）。

**10. 向量表、PRIMASK、栈。**
- `Interrupt_registerHandler()` 把当前向量表（`vectorTableFlash`，`cm_soem_flash.cmd` 已放在 C0RAM）拷到 driverlib 的 `vectorTableRAM`（段 `.vtable`，也在 C0RAM），VTOR 指过去（`driverlib_cm/interrupt.c:488-527`）。map：`vectorTableFlash` 0x1FFFE400、`vectorTableRAM` 0x1FFFE800，build.py 的 `symbol_ranges` 两个都检查。
- 设置完调 `Interrupt_enableInProcessor()`（TI 的不少 CM 例程这样做，例如 `driverlib/f2838x/examples/cm/ethernet/ethernet_ex2_phy_loopback.c`）。复位后 PRIMASK 本来就是 0，CM boot ROM 源码（`libraries/boot_rom/f2838x/revA/rom_sources/cm`）里除了 driverlib 的封装定义之外没有关中断的调用，所以预计不改变什么；之前的状态记在日志 `PRIMASK was N`。
- 栈（`armofd --call_graph` + `research/02_soem_probe/link/stack_depth.py`，不含间接调用）：主循环最深 1692 B（`log_errors → ecx_err2string → snprintf → __TI_printfi`），中断最深 408 B（`ecat_app_isr → ecx_send_processdata → … → nic_send → Ethernet_*`），加硬件压栈 32 B，约 2.1 KB < 4 KB。

### 16.3 测量：`g_ecat.isr_*` 和日志

定义（ns，除非注明）：
- `entry` = 中断入口 − 编程的触发时刻：中断延迟 + 主循环屏蔽中断的时间 + `app_isr_arm()` 自身的一点偏移（从读“现在”到写定时器之间约几百个周期，推断约 1 µs，每次大致相同）。
- `start` = 发送开始 − 截止时刻（= 等待的残差）。轮询版的 `lat` 在 ISR 镜像里就是它（`lat_min/max`、`lat_hist` 照旧更新）。
- `isr` = 中断入口到出口（含等待），`work` = 发送开始到出口，`exec` = send + receive（和轮询版相同），`per` = 相邻两次发送的间隔 − 周期。
- 直方图：`isr_hist_start[21]`、`isr_hist_entry[21]`，边界 `app_isr_hedge_ns[]` = 250, 500, 750, 1000, 1500, 2000, 3000, 4000, 6000, 8000, 12000, 16000, 24000, 32000, 48000, 64000, 128000, 256000, 512000, 1000000 ns（最后一格 ≥ 1 ms）；`isr_hist_time[128]`：1 µs 一格，最后一格 ≥ 127 µs。
- 每秒窗口：`isr_sec_*`（最小/最大的 entry、start、isr、exec、per，负载 ppm）。
- 其它：`isr_calls`、`isr_early`（比编程时刻早 5 µs 以上进来的中断：长延迟被拆分，正常为 0）、`isr_late`（进中断时已经过了截止时刻：等待没东西可吸收）、`isr_checks_req`、`bg_loops`、`win_timeouts`、`sdo_*`。CM 平台部分在 `g_isr_cm`（实测定时器频率、Q24 系数、优先级读回、VTOR、测试点是否交接、编程次数和被截断次数）。

日志（每秒，在 `cyc` 行之后；格式和轮询版相同的行不变）：
```
cyc N wkc 3/3 err E noframe 0 overrun 0 lat a..b ns exec c..d ns per e..f ns
isr: entry a..b start c..d isr e..f exec g..h ns per i..j ns load x.yz % (n 1000) | late 0 early 0 checks k bg n
isr hist start (ns): <500:9990 <750:10        （每 10 s，只列非零格）
isr hist entry (ns): <1500:...
isr hist isr (us): 64:... 65:...
```
结束时 CM 再打一行 `isr summary: ...`。

### 16.4 示波器测试点（controlCARD 上的 J2 “FSI Header”）

J2 是 controlCARD 自己的 2 × 5 针、2 mm 间距排针（Samtec TMM-105-01-T-D，003 装配变体的 BOM 里有：`research/04_work/bom003_strings.txt:370,503`、`research/04_work/ref/bom_MCU063B_003_strings.txt:448,581`），不需要底板。引脚（C2000Ware `boards/controlCARDs/TMDSCNCD28388D/Rev.B/MCU062B_Altium/MCU063B_Support.SchDoc`，用 `research/04_work/scripts/schdoc_net.py` 提取 J2 和 R21–R27；原理图 PDF 的文字在 `research/04_work/sch003_layout.txt:407-410`）：

| J2 针 | 信号（原理图名） | MCU 引脚 | 本项目 |
|---|---|---|---|
| 1 | FSI-RX0 | GPIO8 | — |
| 2 | FSI-RX1/GND | GPIO10 | — |
| **3** | FSI-RXCLK | **GPIO9** | **测试点 B：中断执行期间为高** |
| **4** | GND | — | B 的地 |
| 5 | FSI-TX0 | GPIO26 | — |
| 6 | FSI-TX1/GND | GPIO25 | — |
| **7** | FSI-TXCLK | **GPIO27** | **测试点 A：发送开始到接收结束为高** |
| **8** | GND | — | A 的地 |
| 9 | （无连接，PDF 里标 KEY） | — | 不接 |
| 10 | 3V3 | — | **不要接地** |

- 奇数针一排、偶数针一排，所以 3↔4、7↔8 正好面对面，探头的接地弹簧可以直接用。1 号针在板上的位置（丝印）没有核实，接线前要目视确认。
- GPIO9/GPIO27 同时经 0 Ω 电阻（R23、R27）接到 HSEC 金手指；如果卡插在底板上，要确认底板上没有东西驱动这两个 HSEC 引脚。
- 引脚复用：两个都是 GPIO 功能（`pin_map.h` 的 `GPIO_9_GPIO9`、`GPIO_27_GPIO27`），3.3 V 推挽输出。CPU1（`ecat_cpu1_esc_scope`）设好方向和初值后用 `GPIO_setControllerCore(..., GPIO_CORE_CM)` 交给 CM（和 LED2 的做法相同），CM 用自己的 GPIO 数据寄存器 SET/CLEAR 写（`driverlib_cm/gpio.h:224-247`）。CPU1 不是 scope 版时，CM 的写对引脚没有影响（日志 `scope: ... NOT handed over`）。
- 这两个引脚与 J4 的 MII 引脚、SCIA（GPIO28/29）、LED（31/34）、PHY 控制（108/119）、ESC 引脚（cpu1_esc：GPIO125–168）都不冲突。28388 ESC 的 SYNC0 在 GPIO127（esc_cpu1.c:102），只到 HSEC，而且 28388 的 SII 让它工作在 ack 模式（§14.6 第 4 条），看不到周期脉冲。

要测什么（**接探头之前，主会话必须先问用户**；PC 上有 DSCope M454，openm454 工具要求先确认接线）：
1. CH1 = J2-7（A），CH2 = J2-3（B），地 = J2-8 / J2-4。采样 ≥ 100 MS/s。
2. A 的周期和周期抖动：以 A 的上升沿触发，看 +1 ms 处下一个上升沿的分布（余辉 / 周期统计）。这就是发送时刻的抖动。预期（推断）：没有 DC 时周期 1.000000 ms（定时器和 IPC 计数器同源于 25 MHz 晶振），抖动亚 µs；hw/run3 的轮询版内部统计是 `per -1545..1720 ns`。
3. A 的高电平宽度 = send + receive，预期 37–41 µs（hw/run3）。
4. B 上升沿到 A 上升沿 = 提前量 20 µs − `entry` − 输出准备；它的变化就是中断入口的抖动（被等待吸收）。B 的宽度 = 中断执行时间，预期约 65–75 µs（推断）；每秒有一次略长（关窗口，几 µs）。
5. 和内部统计对照：`isr:` 行的 `per`、`start`、`isr` 应与示波器一致（内部时间戳本身有约 0.5 µs 的读取开销）。
6. DC 版（`ecat_cm_isr_dc`）：A 的平均周期跟着参考时钟（F28P65 的晶振）走，和无 DC 时（跟着 28388 的晶振）之比 ≈ 1 + `iterm` × 10⁻⁶（`dc:` 行的 `iterm`，ns/周期 = ppm）。用示波器的频率测量比较两次运行，可以独立验证 PI 的积分项（§16.7 第 4 步）。

### 16.5 对已上板验证镜像的影响（本次实测比较）

开工前把 `out/` 里所有 .out 存了副本，改完用 `--strict` 重新构建后逐个比较 ELF 里所有装载段（名字、地址、大小、内容，不比调试信息；比较脚本用 `ecat_cm_slaveinfo` 对 `ecat_cm_master` 做过反例，确认能报出差异）：
- `ecat_cpu1`（RAM/FLASH）、`ecat_cpu1_esc`（RAM/FLASH）、`ecat_cpu1_esc_pd`、`ecat_cm_probe`（RAM/FLASH）、`ecat_cm_slaveinfo`、`ecat_cm_slaveinfo_only`、`ecat_cm_master`、`ecat_cm_pd`：**装载内容全部相同**。
- .out 文件的 SHA-256 变了：调试信息里的行号变了（`cpu1_main.c`、`ecat_ipc.h`、`ecat_app.c/.h`、`osal*.c/h`、胶水、`cm_time.c` 加了 `#if` 段和注释），而且 CM 的 .out 本来就不是逐字节可重现的（§16.7 的说明）。新的 SHA-256 见 §16.7。

### 16.6 主机测试（LubanCat，2026-12-09，实际运行）

运行方式：源码（`soem_port`、`cm_slaveinfo`、`cpu1`、`common`）tar 到 `/root/ecat/impl3_isr/src/`，`BASE=/root/ecat/impl3_isr NSM=i3m NSS=i3s IF_M=i3m0 IF_S=i3s0 bash src/soem_port/test/host/run_host_tests.sh`。私有 netns `i3m`/`i3s` + veth `i3m0`/`i3s0`，结束时删除；没有碰 end0、ecsim/ecigh、IgH 和别人的目录。跑完后测试用的 19 个源文件和 PC 上 md5 一致（之后只改了 `run_host_tests.sh` 注释里的两处 SOEM 行号）；日志拷回 PC 后 `/root/ecat/impl3_isr` 已删除（抓包约 105 MB 没有保留，重跑脚本即可）。

T10 的“中断”：`main_host.c` 里一个线程先睡到编程时刻前约 60 µs，再在应用的时钟上忙等到编程时刻，然后持有 `s_cpu` 调 `ecat_app_isr()`；`app_isr_lock()` 也拿 `s_cpu`，模拟 BASEPRI。这个线程是 SCHED_FIFO 80，和主线程绑在同一个 CPU（7）上，esc_sim 用 `taskset` 放在 0–6，所以“中断”运行时主循环不运行，和 CM 单核一样。主机测试用 `APP_ISR_SPIN_US=100`（Linux 唤醒抖动比 CM 大）、`APP_ISR_HIST_LOG_S=2`。SCHED_FIFO 需要 RT 带宽：这台 LubanCat 的内核是 `CONFIG_RT_GROUP_SCHED` + cgroup v2，ssh 会话的 scope 没有 RT 带宽（`sched_setscheduler` 返回 EPERM），而且 `ip netns exec` 里看不到 `/sys/fs/cgroup`，所以 T10 开头把测试脚本自己的 shell 写进根 cgroup 的 `cgroup.procs`（子进程继承；只在脚本运行期间有效，不改任何持久配置；第一次没这么做时 FIFO 被拒绝，T4/SDO 两个用例的 overrun 和 WKC 错误明显变多，所以加了“FIFO 且已绑核”这项检查）。

最后一次完整运行（摘要 `soem_port/test/host/results/logs/summary_isr.txt`，日志 `results/logs_isr/`）：**T0–T6、T8、T9、T10 PASS，T1b PASS；T7 有 1 项 FAIL**，是 §15.8 记录过的那个模拟器冻结用例（见本表最后一行）。

| 测试 | 内容 | 结果 |
|---|---|---|
| T1b | `test_osal.c` 用 `-DOSAL_F2838X_CM_LOCK_BASEPRI=0x20` 再编译一次（假 BASEPRI、假 VECTACTIVE）：线程模式加锁屏蔽、跨 mutex 嵌套、内层解锁不放开、最外层恢复；锁内读时间不动 BASEPRI/PRIMASK；中断里加锁不写 BASEPRI；“中断里发现 mutex 被持有”和“线程模式重复加锁”各计一次误用；原有 BASEPRI 0xE0 被恢复；`irq_lock` 嵌套、和 mutex 交叉嵌套 | 0 失败（27 次 BASEPRI 写，2 次故意的误用都被计数）；原来的 T1（默认构建）也 0 失败 |
| T10 回显 | `APP_ISR=1` + 回显检查，esc_sim 2 个从站，5000 个周期 | rc 0：WKC 全对，0 overrun；5000 个周期全部在“中断”里（`runs` = `calls` = 5000，`early 0`、`late 0`）；三个直方图各计 5000；两个测试点各 5000 个上升沿和下降沿；每站 `ok 4999 + warmup 1`，lag 全为 1；主循环照常运行（`bg_runs 49`、每秒 `cyc`/`isr:` 行、每 2 s 三行直方图，`win_timeouts 0`）。主机上的 `start` 0..579 ns、`per` −535..340 ns（Linux 的数字，不代表 CM） |
| T10 DC | 同上 + `APP_DC=1`，应用时钟 +200 ppm，10000 个周期 | 静态漂移补偿 15000 帧、两站 SYNC0、0x092C 读 999 次 0 失败（主循环里读，不再受余量限制）；PI 在中断里：积分项 **199 ns/周期**（理论 200），粗调 1 次（启动），10000 个样本全部用上（`slow 0 jumps 0`），最后一秒平均相位误差 29 ns；0 WKC 错误、0 overrun。同一次运行里轮询版 T7（+200 ppm）：积分项 200、`jumps 6`。两者在主机上都只是时有时无地锁定（最后 `locked 0`，`losses` 2 / 4），主机上的锁定没有参考意义（§14.5） |
| T10 PD | 同上 + `APP_PD=1` + CPU1 演示线程（1 ms 定时器，3.5 s 时“停住” 300 ms） | rc 0；takeovers 2、losses 1、torn 0、lay_mism 0；CPU1 回显 `ok 4696 stale 0 mismatch 0`，frame lag 全为 1；CPU1 停住期间主站自己的回显恢复（`ok 580`、mismatch 0） |
| T10 掉站 | 8000 个周期，约 3 s 时停掉模拟器、1 s 后启动新的（从站回 INIT、丢站地址） | 检测到 1648 次 WKC 错误；主循环里 `check_state()` 恢复了 2 次，最后 WKC = 6；**中断一直在跑：overrun 0**（同一次运行里轮询版 T4 是 1124 个 overrun，因为 `check_state` 阻塞了周期） |
| T10 邮箱 | 回显 + 主循环每 10 ms 读一次从站 1 的 SDO 0x1000:00（超时 50 ms） | rc 0：0 WKC 错误、0 overrun、回显全部 lag 1。esc_sim 没有 CoE，用邮箱错误应答；SOEM v2.0.1 把它变成 wkc 0（`src/ec_main.c:1777-1783`），再按“邮箱丢失”走重发请求协议直到超时（`:1834-1850`），所以 100 次 SDO 都在约 50 ms 后失败（最长 50 375 µs）、每次的邮箱写都上了线（抓包 FPWR 0x1000 = 100），主循环在约 5 s 的周期运行期间发了约 47 万个 FPRD/FPWR（抓包：FPRD 388 669、FPWR 77 809）。这是“主循环大量收发 + 中断周期”的压力测试，不是 SDO 功能测试 |
| T7 `app_dc_stall_cm8` | 轮询版（`APP_ISR=0`），实现者 1 的模拟器冻结用例 | **FAIL 1 项**：回显 mismatch 86（每站，lag > 8 的格 88），发生在一次 15.9 ms 冻结所在的那一秒，此后一直正常。这个用例在 §15.8 里已经偶发失败过（实现者 2 的第二次完整运行，mismatch 88）。本次对轮询代码没有任何改动（`APP_ISR=0` 时 `#if` 之外的代码一字未改，CM 镜像装载内容逐字节相同），原因仍未查清；日志 `results/logs_isr/app_dc_stall_cm8_FAIL_polled.log`（第二阶段评审查清并修复，§17） |

ISR 镜像的体积（-O2 map，B 阶段当时的数字；第二阶段评审修复之后 `ecat_cm_isr` `.text` 66 312 B，SECTOR4 满、溢出 776 B 到 SECTOR5，`ecat_cm_isr_dc` 71 292 B、溢出 5 756 B，`g_ecat` 2 592 B，见 §17.5）：`ecat_cm_isr` `.text` 64 700 B（SECTOR4 99 %），`ecat_cm_isr_dc` 69 072 B（溢出 3 536 B 到 SECTOR5，`cm_soem_flash.cmd` 允许）；`g_ecat` 从 1 720 B 变为 2 544 B，`g_isr_cm` 60 B，SxRAM 42 472 / 63 480 B；C0RAM 1 010 B（多了 320 B 的 `vectorTableRAM`）。`ecat_app_isr()` 1 468 B，`cyclic_isr()` 1 056 B，`ecat_isr_cm.obj` 1 652 B。

### 16.7 上板测试计划（给主会话；本次没有运行任何一步）

> **注（2026-12-09 之后）**：这个计划已经在板子上跑过，结果见 `hw/run4/RESULTS.md`（s0、s4、s5，第 5 步是 s6）和本文 §18（示波器那几步和第 3 步 `APP_ISR_SPIN_US=0` 的对比没有做）。下面的文字保持写计划时的原样。

前提和 hw/run3 相同：J4 只接链头（28388 J4 → F28P65 P0/P1 → 28388 J5），**绝不接局域网**；运行前和正在用板子的会话确认过。镜像（第二阶段评审修复之后最后一次 `--rebuild --strict`，§17.5）：

| 镜像 | SHA-256 |
|---|---|
| `out/ecat_cpu1_esc_scope/CPU1_FLASH/ecat_cpu1_esc_scope.out` | `1bbc40c321ac958392ef762ac9c1ecbb23ff0a31fc699ea5ceb265e428312de5` |
| `out/ecat_cm_isr/CM_FLASH/ecat_cm_isr.out` | `83d62136ecc321c723dc9f131ee5a93cb2640894bc640770738e7219c79ad3c3` |
| `out/ecat_cm_isr_dc/CM_FLASH/ecat_cm_isr_dc.out` | `a4ae5cff03bcbffec8d3d68b3a5a11b3dbb31b01e2e4c06b012594b7e4990e29` |

其余镜像的当前哈希见 §17.5。下面这一段是 B 阶段当时的完整哈希（已过时，留作记录）：`ecat_cpu1_esc` CPU1_FLASH `bbb929ae6750f7041c9348b576d0c180825ef7d92c8d7210833b622a2b60a09f`，`ecat_cpu1_esc_pd` `148ba6264830231e1dc8e8b250950b83dda6455cb5cc8a61d7a8b99ce834b134`，`ecat_cm_slaveinfo` `f45558c9f9423cdfbf60f7cc608d00729d83020063bd1940a7e05949360aa523`，`ecat_cm_slaveinfo_only` `181c60eb1641c98000bd911257800d30fa2d202c36dcb206a25ddbb842d439a9`，`ecat_cm_master` `841a7d9fa000d7349f56c28107df0c98ba719072cc395b873f75d955974a93f7`，`ecat_cm_pd` `8d8ef2bec6a631bb4055e1b0375d43bd5c0c60a842c343f31d1ba6c0805a5f5a`，`ecat_cm_probe` CM_FLASH `a2253fa602bb5837192605eecd8c5f186c39236467c52951213849a24e7cc7e7`。§14.6、§15.10 里写的旧哈希已经过时（装载内容相同）。注意：CM 的 .out 不是逐字节可重现的——同一份源码连续两次 `--rebuild`，`ecat_cm_isr.out` 有 644 个字节不同、SHA-256 也不同，装载内容（ELF 装载段）完全相同（本次实测），差别在调试信息里。所以核对镜像时比较装载内容，文件哈希只说明“是不是这一次构建的那个文件”。

**第 0 步（必做，先于第 1 步和 §15.10 的任何一步）：回归已上板验证的镜像。** CPU1 `ecat_cpu1_esc` + CM `ecat_cm_slaveinfo`（都是当前 `out/`），然后再跑一次 CM `ecat_cm_slaveinfo_only`。`ecat_cpu1_esc`（CPU1_FLASH/RAM）和 `ecat_cm_probe` 的装载内容和 hw/run3 上板的版本相同；**`ecat_cm_slaveinfo`、`ecat_cm_slaveinfo_only` 的 CM 镜像已经变了**：§14 加了身份检查、回显从站识别、日志调度改写和 summary；§15 加了 `echo_restart()`；第二阶段评审修复（§17）又改了 port 的 nicdrv（应答必须和同下标的请求对得上）、状态检查（破坏性的重配置要连续两次检查确认）、回显检查的 OP 门控和结束时的 summary。装载段的变化见 §17.5。这些改动都没有在 CM 上运行过。
```bash
cd E:/C2000
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc E:/C2000/ecat_master/cm/out/ecat_cm_slaveinfo \
    --board f28388d --any-out --baud 115200 --uart-seconds 40 \
    --expect "identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok" \
    --expect "all slaves OP" --expect "cyclic loop" --expect "cyc "
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc E:/C2000/ecat_master/cm/out/ecat_cm_slaveinfo_only \
    --board f28388d --any-out --baud 115200 --uart-seconds 30 \
    --expect "2 slave(s), expected WKC 3" --expect "slaveinfo done" --expect "summary:"
```
预期（和 §14.6 第 8 条相同）：和 hw/run3 一样（`cyc ... wkc 3/3`，err 只在进 OP 后的头几十 ms 增长——run3 的 75 个很可能是在等 2 Hz 的旧回显第一次写 SM1，当前 CPU1 约 1 ms 回显一次，预计接近 0，推断，见 `PLAN.zh-CN.md` 4.4——lat/exec/per 和 hw/run3 同量级：0–1.8 µs、37–41 µs、±1.7 µs），只多出 `options:`、`identity check: ... ok`、`echo check: slave 2 "C2K_ESC_TEST" ... off`；`_only` 结束时多两行 `summary:`，第二行应为 `summary: state checks 0 recoveries 0 deferred 0 | echo not-OP 0 | dc recovered 0 | port: replies not matching their request 0`（`ecat_cm_slaveinfo` 一直跑到调试器写 `g_ecat.ctrl.stop`，直接断电就看不到它的 summary）。周期里出现 `state check: slave N AL status ...: reconfigure only if the next check sees it again` 说明状态检查推迟了一次重配置（§17.1 第 3 条），在这条链上不应出现。

不对时的退路：hw/run3 上板过的二进制（`hw/run3/ecat_cm_slaveinfo/CM_FLASH/ecat_cm_slaveinfo.out` sha256 `3f695f7a710f90574ee7aa08d987b0bef4ef8896b62a0929af442da43e95e75d`，`hw/run3/ecat_cm_slaveinfo_only/CM_FLASH/ecat_cm_slaveinfo_only.out` `5fdf0e475ffd1c8bc0ef85d48ef5aa4fa8e42588bc138e39059e865e67ba10e7`，CPU1 `hw/run3/ecat_cpu1_esc/CPU1_FLASH/ecat_cpu1_esc.out` `34fce9c391cf912d50f6d2f60ff3a23c7cade5654fb6334a205c745e0a3aa911`）。注意 CPU1 这个文件是 run3 之后修复回显频率（`esc_cpu1_poll()` 从 500 ms 分支挪到 1 ms 主循环）的版本，只和 Zynq 主站一起上过板；CM 的 48 000 周期那次按 `hw/run3/RESULTS.md` 的镜像表用的是修复前的 `fdc9ac0e…`（回显 2 Hz；`E:\C2000` 下按哈希已找不到）。所以“hw/run3 的 CM 二进制 + 这个 CPU1”的组合本身也没在 CM 主站下跑过；回显频率不影响 WKC。核对镜像时比较 ELF 装载段，不比较文件哈希（CM 的 .out 不是逐字节可重现的，见下）。用 hw/run3 的二进制正常而当前的不正常时，按改动分段排查：先 `-D OSHW_F2838X_CM_RX_MATCH=0`（关掉 nicdrv 的请求匹配，§17.1），再 `-D APP_ID_POLICY=0`（关掉身份检查）。

**第 1 步：中断周期 + 主站回显（不接示波器）。**
```bash
cd E:/C2000
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc_scope E:/C2000/ecat_master/cm/out/ecat_cm_isr \
    --board f28388d --any-out --baud 115200 --uart-seconds 45 \
    --expect "C1: ESC init flags" --expect "cycle interrupt: CPU timer 0 at" --expect "all slaves OP" \
    --expect "cycle interrupt: on" --expect "isr: entry" --expect "echo s2: ok"
```
（第二阶段评审修复之后，中断镜像的定时器校准和 `cycle interrupt: CPU timer 0 at ...` 在 `all slaves OP` **之前**，§17.2；`--expect` 按出现顺序做子串匹配，`c2k.py:1055-1071`。）
预期（数值都是推断）：
- CPU1：`C1: ENETCLK=100MHz, J4 MII pinmux, PHY reset pulsed, flags=0x00BF; booting CM from flash sector 0`（0x80 = 测试点已交给 CM）。
- CM 开头：`options: identity policy 1 (2 table entries), echo check 1, DC 0`、`options: cycle in a timer interrupt (APP_ISR), wake-up 20 us before the deadline, PD 1, mailbox test 0 ms`；先听 10 s 后从站列表、`identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok`、`echo check: slave 2 "C2K_ESC_TEST" ... on`。
- 进 OP 之前（`isr_prepare()`，§17.2）：`cyclic loop: period 1000 us, rx timeout 500 us, expected WKC 3`、`pd: layout 0x...: 2 slave(s), O 4 I 4 bytes, ...`、`pd: slave 2: out off 0 bits 32.0, in off 0 bits 32.0`、`cycle interrupt: CPU timer 0 at 125000000 Hz (measured ≈125000000), NVIC level 1 (read back 1), BASEPRI lock 0x20, VTOR 0x1fffe800, PRIMASK was 0`、`scope: GPIO27 = J2-7 ..., GPIO9 = J2-3 ...: pins handed over by CPU1`。这条链是 1 段、没有 BlockLRW，所以没有 `rx timeout limited ...` 行。
- 然后 `all slaves OP`，紧接着（同一毫秒内 arm 中断）`cycle interrupt: on, wake-up 20000 ns before each deadline, then wait; main loop: state check, log`。
- 每秒：
  - `cyc N wkc 3/3 err E noframe 0 overrun 0 lat a..b ns exec c..d ns per e..f ns`：E 只在进 OP 后的头几十 ms 增长（hw/run3：CPU1 第一次写 SM1 之前）；`exec` 37–42 µs（hw/run3 37.3–41.5 µs）；`lat` 亚 µs 到 1.5 µs（等待循环的粒度 + 一次读时间的开销）；`per` 约 ±1 µs 以内（hw/run3 轮询版 −1.5…+1.7 µs）。
  - `isr: entry a..b start c..d isr e..f exec g..h ns per i..j ns load x % (n 1000) | late 0 early 0 checks k bg n`：`entry` 典型约 1–2 µs（中断延迟 + `app_isr_arm` 的固定偏移），偶尔到十几 µs（主循环屏蔽中断，例如 `check_state` 或每 100 ms 的 `nic_service`）；`start` 同 `lat`；`isr` 约 60–75 µs；`load` 6–8 %；`late 0`、`early 0`；`checks` 只在开始时有几次。
  - `echo s2: ok ~1000 stale 0 mism 0 ... | lag 1:… 2:…`（CPU1 的 PDI 回显约每 1 ms 一次、与主站不同步，lag 1–2，同 §14.6）；`pd: owner app ... c1 absent ...`（这个 CPU1 镜像没有 PD 演示；`notify-busy` 每周期加 1，无害）。
- 每 10 s 三行 `isr hist start (ns): ...`、`isr hist entry (ns): ...`、`isr hist isr (us): ...`。
- 不对时：
  | 现象 | 说明 |
  |---|---|
  | `cycle interrupt: on` 之后没有 `cyc` 行，或 `cyc` 不增长 | 中断没进来：看调试器里 `g_ecat.isr_calls`、`g_isr_cm.arms`、`g_isr_cm.vtor`（应为 0x1FFFE800）、NVIC ISER/IPR；`PRIMASK was 1` 说明之前全局关中断 |
  | CM 日志完全停住 | 可能进了 fault（`startup_cm.c` 的 `faultISR` 死循环）；连调试器看 PC |
  | `measured` 偏离 125 MHz 很多 | CMCLK 不是 125 MHz，或者 CPU timer 不是 CMCLK 计数；代码会改用实测值，记下这个数 |
  | `scope: ... NOT handed over` | CPU1 不是 `ecat_cpu1_esc_scope`（flags 没有 0x80） |
  | `osal: N mutex misuse(s)` | 中断优先级和 BASEPRI 锁不一致，或者 SOEM 被重入：报告 |
  | `late` 增长、`entry` 最大值 > 20 µs | 主循环屏蔽中断的时间比提前量长：记下 `isr hist entry`，以后加大 `APP_ISR_SPIN_US` |
  | `overrun` 增长 | 中断超过一个周期（多半是丢帧时等满 `rx_timeout`）：看 `noframe` |
  | `win-timeouts`（结束时的 `isr summary`）> 0 | 中断有超过 3 个周期没回应关窗口请求 |
- 停止：只能用调试器写 `g_ecat.ctrl.stop = 1`（连调试器会经 GEL 复位核，所以一般直接断电）。结束时 CM 打印 `cycle interrupt: off after ...`、`isr summary: ...`。

**第 2 步：示波器（先问用户能不能接探头、接在哪里）。** 同第 1 步的镜像。按 §16.4：CH1 → J2-7（地 J2-8），CH2 → J2-3（地 J2-4），≥ 100 MS/s，以 CH1 上升沿触发。记录：CH1 周期（平均值和峰峰抖动，几千个周期的统计）、CH1 高电平宽度（预期 37–42 µs）、CH2 上升沿 → CH1 上升沿的延迟分布（预期约 15–19 µs：20 µs 提前量减去 `entry` 和输出准备）、CH2 宽度（预期 60–75 µs，每秒一次稍长）。和同一时间的 `isr:` 行对照。

**第 3 步：不等待的对比（可选）。** `python build.py ecat_cm_isr -D APP_ISR_SPIN_US=0 --strict`，同样运行。预期：`start` ≈ `entry` + 输出准备（几 µs，分布更宽），CH1 上升沿抖动变大，CH2→CH1 只剩输出准备的几 µs。这一步量出“中断本身”的时序，第 1/2 步是“中断 + 等待”的结果。做完用默认选项重新构建：`python build.py ecat_cm_isr --strict`。

**第 4 步：DC 的 PI 在中断里。**
```bash
python c2k.py run E:/C2000/ecat_master/cm/out/ecat_cpu1_esc_scope E:/C2000/ecat_master/cm/out/ecat_cm_isr_dc \
    --board f28388d --any-out --baud 115200 --uart-seconds 50 \
    --expect "identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok" \
    --expect "DC: static drift compensation done" --expect "cycle interrupt: on" --expect "dc: err" --expect "dc diff s2:"
```
预期：DC 部分同 §14.6（静态漂移补偿 15000 帧、两行 SYNC0、`dc:` 行几秒后 `lock 1`、`iterm` ≈ 两块板晶振的频差 ppm、`dc diff s2:`），另加本节的 `isr:` 行。用示波器时：有 DC 时 CH1 的周期按主站自己的时钟算是 1 ms + `iterm` ns（主站时钟比参考时钟快时 iterm > 0），也就是跟着参考时钟（F28P65 的晶振）走；没有 DC 时跟着 28388 自己的晶振。示波器自身的时基也有几十 ppm 误差，所以比较周期之比而不是绝对值：第 4 步的 CH1 平均周期 / 第 1 步的 ≈ 1 + `iterm` × 10⁻⁶（`iterm` 的单位 ns/周期 = ppm）。

**第 5 步：CPU1 控制环 + 中断周期。** CPU1 `ecat_cpu1_esc_pd`（没有测试点信号）+ CM `ecat_cm_isr`，`--expect "pd: owner cpu1" --expect "C1: pd echo s2 ok" --expect "isr: entry"`。预期同 §15.10 第 1 步（`pd: owner cpu1 ...`、CPU1 的两行），另加 `isr:` 行；`isr`/`exec` 比第 1 步多 `pd_cm_outputs/inputs` 的几 µs（`pd:` 行的 `cost`）。要同时看测试点：`python build.py ecat_cpu1_esc_pd -D ECAT_CPU1_SCOPE_PINS=1 --strict`（覆盖 `out/ecat_cpu1_esc_pd`，做完用默认选项重新构建）。

**第 6 步：回归。** 已移到最前面，必做，见第 0 步（以前这里写“装载内容未变”，是拿 B 阶段开工前的构建比的，不是 hw/run3 上板的镜像）。

调试器（可选，连接会经 GEL 复位核）：CM `g_ecat.isr_*`（直方图 `isr_hist_start/entry/time`）、`g_isr_cm`、`g_pd`；CPU1 `g_cpu1_flags`（应含 0x80）。

### 16.8 没有验证的 / 风险

- **CM 上一行都没运行过。** 定时器频率、NVIC 优先级、BASEPRI 屏蔽、向量表切换、中断延迟、GPIO 交接、flash 等待对中断时序的影响，全部只是编译 + 读源码 + 反汇编。
- 主机测试里 SOEM 的 mutex 是上游 linux 的 pthread mutex，不是 port 的 BASEPRI 版；BASEPRI 版只有单元测试（T1b，假的 BASEPRI/VECTACTIVE）。“BASEPRI 足以保护主循环和中断之间的 SOEM 状态”是按 research/02 §7.3 的论证和本次对 nicdrv.c 的核对推断的。
- 主循环屏蔽中断的最长时间（推断 ≤ 15 µs）和 20 µs 的提前量是否够，要看板上 `entry` 直方图和 `late` 计数。不够时加大 `APP_ISR_SPIN_US`。
- 中断里的代码在 flash 里执行（约 1.5 KB 的 `ecat_app_isr` 加 SOEM/NIC 函数）；flash 预取/缓存未命中会增加中断入口和执行时间的抖动。需要时可以把关键函数放进 RAM（`.TI.ramfunc`），本次没做。
- 一个周期在中断里约 65–75 µs（推断），其中约 40 µs 是等应答的忙等；丢帧时中断会忙等到 `rx_timeout`——SOEM 是**每一帧**各等一次（`src/ec_main.c:2716-2747`），一个周期发 k 帧（段数，BlockLRW 时再加 1）就最多等 k × `rx_timeout`。第二阶段评审修复后按帧限制：k × rx + 提前量 + 100 µs 放不进周期时，rx 取 (周期 − 提前量) / (2k)，中断里每个周期也按同样的上限截一次（调试器后来写的大值也算），§17.1 第 1 条。默认（1 ms、500 µs、k = 1）不受影响。
- 中断的 `entry` 里包含 `app_isr_arm()` 自身的固定偏移（约 1 µs，推断），所以 `APP_ISR_SPIN_US=0` 时 `start`/`entry` 的绝对值偏大，抖动不受影响。
- 邮箱：硬件上没有测过 OP 中的 SDO（链上从站的 CoE 支持没核实）；主机上 esc_sim 没有 CoE，只测了“主循环的阻塞邮箱事务 + 大量帧”不影响中断（§16.6）。
- `ecx_mbxhandler()`（v2 的 cyclic 邮箱）没有接进中断，原因见 §16.2 第 8 条。
- 单核假设：主循环和中断都在 CM 上；CPU1 的控制环（§15）不受影响，它只看 MSGRAM 和 IPC 计数器。
- 许可：同 §11.7（SOEM GPLv3 / 商业）。

## 17. 第二阶段评审修复记录（2026-12-09，编译 + 主机测试，未上板）

范围：第二轮评审确认的 5 条，以及评审没有独立核实的 11 条（逐条对照源码核过，全部成立，其中 1 条只部分修复）。改动的文件：`cm_slaveinfo/`（`ecat_app.c/.h`、`ecat_pd_cm.c/.h`、`main_cm.c`、`ecat_isr_cm.c`）、`common/ecat_pd_ipc.h`、`cpu1/ecat_pd_cpu1.c/.h`、`cpu1/ecat_pd_demo.c/.h`、`soem_port/oshw/f2838x_cm/nicdrv.c/.h`、主机测试（`main_host.c`、`test_pd.c`、`run_host_tests.sh`、`pcap_dgrams.py`）和文档（本文、`soem_port/UPSTREAM.md` §4.4 第 6 条）。`third_party/SOEM` 仍是 v2.0.1，`git status` 为空，0 个 patch；C2000Ware、板子、调试器、COM 口都没碰。

### 17.1 评审确认的问题

| # | 问题 | 修复 | 验证 |
|---|---|---|---|
| 1 | 中断版的接收超时限制按一帧算，SOEM 却是每帧各等一次（`src/ec_main.c:2716-2747`；port `nicdrv.c` 的 `ecx_waitinframe()` 每次调用都新起一个计时器）。BlockLRW 或多段时，丢帧周期 = 提前量 + k × rx，主循环几乎拿不到 CPU；调试器后来写的值也不受限 | `isr_prepare()`：k = 段数 +（BlockLRW ? 1 : 0），至少 1；k × rx + 提前量 + 100 µs 放不进周期时，rx = (周期 − 提前量) / (2k)，日志 `rx timeout limited to N us per frame (k frame(s) per cycle, ...)`，低于 `APP_RX_MIN_US`(60) 时告警；中断里每个周期再按上限 max((周期 − 提前量 − 100 µs) / k, 上面的值) 截一次（`g_ecat.isr_rx_clamped`、`isr_rx_max_us`、`isr_frames`）。k = 1 时和以前的规则逐位相同（默认 1 ms / 500 µs 不触发） | T10 新用例 `app_isr_lost_cm8`，加旧代码对照（§17.4） |
| 2 | 回显检查和 `ECAT_PD_IF_VALID` 把 SAFE-OP 周期当作有效：SAFE-OP 下输出 SM 是开的，WKC 完整，但从站不应用输出（esc_sim 回显安全值 0）。这就是 T7 偶发 `mism 86/88` 的机理 | `check_state()` 入口不再清 `docheckstate`，结束时置为“这次检查有从站不在 OP”（发现时立即置真）；两个循环里 `docheckstate` 为真时不评估回显、计 `notop`（每秒的 `echo s2:` 行和 `=== echo` 汇总），确认 OP 后走已有的 `echo_restart()` + 预热。PD：新标志 `ECAT_PD_IF_OP`（上一次检查确认全部 OP），`VALID` 含义不变（SAFE-OP 下输入有效）；CPU1 演示只在 `VALID` + `OP` + `OUT_CPU1` 时检查回显，否则计 `notop` 并重新预热；新 API `ecat_pd_cpu1_outputs_applied()`。没有改用 `slavelist[i].state`：`check_state()` 写 OP 之前就先把它设成 OP 了 | T6、T7、T9、T10 |
| 3 | `check_state()` 凭一次 AL 状态读就把在 OP 的从站送回 INIT（`ecx_reconfig_slave()` 第一步写 INIT，`src/ec_config.c:1689`）；那次读可能是按下标配上的旧应答（`src/ec_base.c:193-197`、`323-326`，`ec_main.c:942-948` 不查命令和地址）。这是 T7 的触发原因 | (a) port `nicdrv.c`：应答必须答的是同下标发送缓冲里的请求（EtherCAT 长度、第一个数据报的命令、ADO、长度），否则丢弃、继续等，计 `port->rx_stale` / `ecx_f2838x_cm_rx_stale()`；port 选项 `OSHW_F2838X_CM_RX_MATCH`（`nicdrv.h`，默认 1）。(b) 应用：破坏性的重配置只对合法的 AL 状态（`(st & 0xFFC0) == 0`，低 4 位是 1/2/3/4/8）、并且连续两次检查看到同一状态时才做，否则计 `recover_deferred`，日志一行 `state check: slave N AL status 0x....: reconfigure only if the next check sees it again`（同一状态只打一次）；确认之后重配置失败的，下一次检查直接重试 | T2（帧比较仍相同）、T4、T7 冻结用例 2 × 20 次、T10 |
| 4 | §15.10 第 1–3 步的 `--expect` 顺序反了：c2k 按顺序匹配（`c2k.py:1055-1063`），`pd: layout 0x` 在 `all slaves OP` 之后才打印（`ecat_app.c` `request_op()` → `cyclic_loop()` → `pd_setup()`） | 改为 `"C1: process-data demo" "all slaves OP" "cyclic loop" "pd: layout 0x" "pd: owner cpu1" "C1: pd echo s2 ok"`，第 2、3 步沿用 | 读代码和主机日志核对（`results/logs_pd/app_pd_sync_cm8.log`） |
| 5 | README 把已上板的 CM 镜像写成“装载内容未变”、回归写成可选；实际 `ecat_cm_slaveinfo`/`_only` 从 §14 起就和 hw/run3 上板的版本不同，本节又改了它们 | §16.7 新增必做的第 0 步（命令、预期、hw/run3 二进制的 sha256 作为退路、出问题时按改动排查）；§14.6 第 8 条、§15.10 第 5 步、§16.7 第 6 步、开头两条“更新”改写 | 装载段比较（§17.5） |

### 17.2 评审未独立核实的意见（逐条对照源码核过）

| 意见 | 核对 | 处理 |
|---|---|---|
| 中断版的 `t_send` 在等待之前打，比实际发送早约 15–19 µs | 成立：`ecat_app_isr()` 先 `pd_cm_outputs()`，后 `app_isr_spin()` | 新函数 `pd_cm_mark_send()`，两个循环都在 `ecx_send_processdata()` 之前调用（中断版在等待之后），输出年龄也在这里算。CPU1 在等待期间发布的映像仍赶不上这一帧（没改） |
| HOLD 和“重用”依赖 IOmap 里保留着 CPU1 的映像，而 SOEM 每帧把返回的 LRW 段整段拷回输出区 | 成立：`src/ec_main.c:2679`（压栈的数据指针是输出区）、`2729`、`2738` | CM 保存最后接受的映像，归 cpu1/hold 时每个周期拷进 IOmap，归 zero 时每个周期清 0（最多 256 B）；T8 加了两项检查 |
| `APP_ID_POLICY=2` 仍让被拒的从站进 SAFE-OP | 成立：映射末尾 SOEM 自己请求 SAFE-OP（`src/ec_config.c:1336-1345`），DC 版又广播一次 | 拒绝时映射用 `manualstatechange`，不请求 SAFE-OP，从站留在 PRE-OP 后写回 INIT（只在周期版；仅 slaveinfo 的镜像仍只报告）。T5：线上没有 AL control 0x04（以前每个从站一次） |
| 重配置/恢复后 DC 设置不恢复，`dcsync0` 仍报 1 | 成立：`ecx_reconfig_slave()`/`ecx_recover_slave()` 只恢复 SM、FMMU、站地址（`src/ec_config.c:1620-1735`） | **部分修复**：重配置成功后读回 0x0981，更新 `dc_sync0_mask` 和 `slave[n].dcsync0`，计 `dc_recovered`，日志明说 DC 设置没有恢复。逐从站的 DC 重新初始化（0x0920 偏移、0x0928 延时、0x0930、SYNC0）**没有实现** |
| 中断版进 OP 后要 80–200 ms 才发第一个周期帧（日志、2 ms 定时器校准、`app_log_flush(200)` 都在 OP 之后），从站的过程数据 watchdog（默认 100 ms）可能超时 | 按代码成立（CM 上没测） | `isr_prepare()` 把这些挪到 OP 请求之前，进 OP 后立即 arm，然后才打 `cycle interrupt: on`。中断镜像的日志顺序因此变了（§16.7 第 1 步已改）。轮询版没改：它在 OP 后只多写一行再 flush，而且是已上板验证的行为 |
| `APP_DC_SYNC0_SHIFT_NS` 不改变主站的目标相位 | 成立 | `APP_DC_MASTER_OFFSET_NS` 默认 = (shift + 半个周期) mod 周期（shift 0 时值不变，现有镜像的这个常数不变）；`dc: PI on` 行打印 `SYNC0 shift S ns: frame D ns after SYNC0` |
| 连续 ≥ 4 个无效周期之后，回显的计数器 `jump` 误报 | 成立 | 允许的步长 = (中间没评估的周期数 + 1) × `APP_ECHO_CNT_MAX_STEP` |
| §15.10 第 2 步的 `foreign ~290`、`ok ~290` 不对 | 成立：暂停时演示不读输入，CPU1 的行是每秒增量；CM 的 `echo` 行是累计值 | 改为 `foreign 1–2`、`ok` 在暂停期间增加约 290 |
| 中断镜像每 10 s 日志环溢出，丢 `dc`/`dc diff` 行 | 按代码和行长估计成立（没测） | 主循环只在日志环里至少还有 `APP_ISR_LOG_ROOM`(256) 字节空位时才写下一行（新平台钩子 `app_log_room()`，CM 上 = 1024 − `cm_log_pending()`），没写的行留到后面；`isr summary` 行打印 `log dropped` |
| MSGRAM 里残留的 CPU1 PD 块让 CM 报 `c1 attached` | 成立：块是 NOINIT，只看 magic/version/ctrl | CPU1 的 `heartbeat` 或 `out_seq` 在 `APP_PD_TIMEOUT_US` 内动过才算挂接（其余周期计 `g_pd.c1_stale`）；T8 加了检查 |
| T7 冻结用例偶发失败，硬件上的故障提示可能归错原因 | 成立，原因就是上表第 2、3 条 | 已修（§17.4），§14.6 的故障表补了说明 |

### 17.3 没做的 / 剩下的风险

- 评审建议的可选安全网（中断结束时离下一个截止时刻太近就跳过它，而不是 2 µs 后再进）没做。按帧限制之后，即使每帧都丢，主循环在触发限制时还有约 (周期 − 提前量) / 2 − 开销，没触发时还有 100 µs − 开销。
- 被重配置的 DC 从站不重新做 DC 初始化（上表）：它的 SYNC0 关着、偏移丢了；参考时钟本身断电重启时，整条链的 DC 都失效。
- 同类型的旧应答仍会被收下：旧 LRW 配给同一组的新 LRW（回显计 `stale`，计数器可能计 `jump`），旧的 AL 状态读配给新的（数据旧但真实）。
- 从站自己离开 OP 而 WKC 仍完整（例如 SM watchdog → SAFE-OP+ERR；esc_sim 在 SAFE-OP 下所有 SM 都开着）时，主站不触发状态检查，`docheckstate` 保持为假，回显 mismatch 是唯一的症状。以前就是这样，simple_ng 也一样。
- 一次 AL 状态读没有应答（状态读成 0）也会让回显检查暂停约一个检查周期（主机 T7 里 `notop` 每次 0–178）：宁可少查，不误报。
- 轮询版进 OP 后仍先 `app_log_flush(200)` 再发第一个周期帧（已上板验证的行为，没动）。
- **全部没有上板**；`ecat_cm_slaveinfo`/`_only` 的回归（§16.7 第 0 步）是下一次上板的第一步。

### 17.4 实际运行的验证

- **构建**（PC）：`build.py ecat_cpu1 ecat_cpu1_esc ecat_cpu1_esc_pd ecat_cpu1_esc_scope ecat_cm_probe soem_layout_check ecat_cm_slaveinfo ecat_cm_slaveinfo_only ecat_cm_master ecat_cm_pd ecat_cm_isr ecat_cm_isr_dc --rebuild --strict`：16 个配置全部 OK，我们的文件 0 warning / 0 error（`soem_layout_check` 的 5 个 warning 和以前一样全在上游 SOEM 文件里），地址检查全部通过；`git -C third_party/SOEM status --porcelain` 为空。
- **主机测试**（LubanCat，目录 `/root/ecat/rv2fix`，私有 netns `rvm`/`rvs` + veth `rvm0`/`rvs0`，`STALL_REPEAT=20`，结束时删除；没有碰 end0、ecsim/ecigh、IgH 和别人的目录）。完整的 T0–T10 跑了两次，日志在 `soem_port/test/host/results/logs_review2/`：
  - 第一次（`check_state()` 最后两处小改动之前：同一状态只记一次日志、确认之后重配置失败的下次直接重试）：T0–T9 PASS；T10 有 1 个用例 FAIL：`app_isr_sdo_cm8`（主循环邮箱压测）连续 3 个周期没有应答（`noframe 3`，rc 1）。这次运行里 `rx_stale 0`、`deferred 0`，新加的两个检查都没有动作；按现象是模拟器在邮箱压测下停了约 1.5 ms 以上（推断，没有查到确切原因）。日志 `run1_app_isr_sdo_cm8_FAIL.log`。
  - 第二次（最终代码）：**T0–T10 全部 PASS**（`summary_final.txt`），T1b PASS，所有 gcc 构建 0 warning；`app_isr_sdo_cm8` 这次 rc 0、0 个 WKC 错误。和 PC 上的源码一致（两次运行前都重新 tar 上传）。
  - T7 冻结用例，两次运行各重复 20 次（共 40 次）：每次都是 recoveries 0、回显 mismatch 0、粗调 ≤ 1、积分项 196–206 ns/周期（理论 200）；port 拒收的旧应答（`rx_stale`）每次 0–7 个；应用层推迟重配置 0 次（旧应答在 nicdrv 就被挡住了，应用层的保护在这个用例里没有用上）；`notop` 每次 0–178 个周期（一次 AL 状态读没有应答之后，回显暂停到下一次检查确认 OP）。修复前这个用例大约每 3 次失败 1 次（评审实测 11 次中 4 次、8 次中 3 次；§15.8、§16.6 各 1 次）。
  - T5：5 个拒绝用例的线上 AL control 只有 0x01/0x11/0x12，没有 0x04。修复前映射末尾每个从站一次 0x04（同一个统计对仅 slaveinfo 的 `app_info_cm8`：`alctl: 04=2 11=3 12=2`）。
  - T8：功能检查 83 项 0 失败（加上压力测试共 88 项）（新增或加强的：IOmap 被覆盖后按 CM 的副本重写、zero 每周期清 0、旧 CPU1 块不算挂接）；双线程压力测试 0 个不一致。
  - T9：CPU1 暂停 300 ms 期间 `c1_stale` 291（心跳不动、超过 10 ms 的周期），接管 2 次、丢失 1 次，和以前一样；CPU1 回显 mismatch 0。
  - T10 新用例 `app_isr_lost_cm8`：`rx timeout limited to 475 us per frame (2 frame(s) per cycle, period 2000 us)`；veth 断开 2 s 期间每秒的中断负载 50.5–52.6 %（两次运行；其余秒 9–14 %），0 overrun、0 late、0 窗口超时；之后回到 WKC 6；回显 mismatch 0（`notop` 1096：从断线到再次确认全部 OP 的这段被跳过）。
  - **旧代码对照**（同一场景，`results/logs_review2/baseline_lost.sh`，私有 netns `rbm`/`rbs`，用完删除）：旧代码把 rx 限到 950 µs（按一帧算），断线期间中断占满周期，主机上由 Linux 的 RT 限流兜底（这台 LubanCat 是 `sched_rt_runtime_us` 950000 / `sched_rt_period_us` 1000000；把下面的现象归到限流是推断）：中断入口迟到最多 37.7 ms，有一秒一个周期都没完成（`n 0`），2 次窗口超时，51 个 overrun；恢复后回显 mismatch 126（SAFE-OP 周期，第 2 条）。新代码同一场景：负载 52.6 %，0 overrun，mismatch 0。主机上主循环没有完全饿死只是因为 RT 限流；CM 上没有这个限流（推断）。

### 17.5 对镜像的影响（ELF 装载段比较，实测）

- 和本节开工前的构建（`out/` 的副本）比：`ecat_cpu1`、`ecat_cpu1_esc`、`ecat_cpu1_esc_scope`（RAM/FLASH）、`ecat_cm_probe`（RAM/FLASH）装载内容**完全相同**；`ecat_cpu1_esc_pd`（演示）和全部 SOEM 的 CM 镜像不同。
- 和 hw/run3 上板的镜像比：`ecat_cpu1_esc`（RAM/FLASH）、`ecat_cm_probe`（RAM/FLASH）相同；`ecat_cm_slaveinfo` `.text` 52 280 → 56 384 B、`.bss` 39 228 → 40 268 B；`ecat_cm_slaveinfo_only` `.text` 47 884 → 50 308 B、`.bss` 39 228 → 40 236 B（§16.7 第 0 步）。
- 本节造成的变化（`.text` / `.bss`，B，修复前 → 修复后）：`ecat_cm_slaveinfo` 55 524 → 56 384 / 40 204 → 40 268；`_only` 49 952 → 50 308 / 40 192 → 40 236；`ecat_cm_master` 59 916 → 61 392 / 40 512 → 40 576；`ecat_cm_pd` 59 188 → 60 236 / 41 188 → 41 532（256 B 是 CPU1 映像的副本）；`ecat_cm_isr` 64 700 → 66 312 / 42 216 → 42 576（SECTOR4 满，776 B 溢出到 SECTOR5，`cm_soem_flash.cmd` 允许，和 `ecat_cm_isr_dc` 一样）；`ecat_cm_isr_dc` 69 072 → 71 292 / 42 520 → 42 880。
- 最终构建的 SHA-256（文件哈希只说明是不是这一次构建的文件，核对用装载段，§16.7）：`ecat_cm_slaveinfo` `9e679f6c7dd73fbefc905480a96f581163420081de823dc9e6f1f069e7041194`，`ecat_cm_slaveinfo_only` `da03f3cfe45be1fc5334401d51ff5dc5d38571e47fc251e96d81e7953a2cb187`，`ecat_cm_master` `0a0dcc7f33c2391d6abf775f90a9c9c2c20d185fa23730011de4bfcbe3ca006c`，`ecat_cm_pd` `70bca1fcf52201bc4666fdd2d6bf47e6387aa0ff897bb848ad9a218e7a99df0e`，`ecat_cm_isr` `83d62136ecc321c723dc9f131ee5a93cb2640894bc640770738e7219c79ad3c3`，`ecat_cm_isr_dc` `a4ae5cff03bcbffec8d3d68b3a5a11b3dbb31b01e2e4c06b012594b7e4990e29`，`ecat_cpu1_esc_pd` `81dc18e990f2a31d4df9b98d3f5f69cfa7f3b138e0934b5fd0491b514bb531f4`；没变的 `ecat_cpu1_esc` CPU1_FLASH `bbb929ae6750f7041c9348b576d0c180825ef7d92c8d7210833b622a2b60a09f`，`ecat_cpu1_esc_scope` CPU1_FLASH `1bbc40c321ac958392ef762ac9c1ecbb23ff0a31fc699ea5ceb265e428312de5`。


## 18. CPU1 中断驱动的过程数据回显 与 第二阶段上板结果（2026-12-09）

§14–§17 当时都是“编译 + 主机测试，未上板”。同一天它们都在板子上跑了，同时 CPU1 的回显从主循环轮询改成了中断驱动。完整的数字、镜像哈希和日志文件名在 `hw/run4/RESULTS.md`，这里只写设计和摘要。run4 的回显镜像是代码评审之前的版本；评审后的五处修复（F1–F5）和板上复测见 §18.4 与 `hw/run5/RESULTS.md`，下面的 §18.2 已按修复后的代码写。

### 18.1 为什么改

hw/run3 的回显是 `esc_cpu1_poll()` 在 CPU1 的 ~1 ms 主循环里做的，和主站周期不同步：主站复测时计数器在约 1.2 % 的周期里不加（+0），回显滞后 1 或 2 个周期。要做到“每个周期恰好一次”，回显必须由从站这一侧的事件触发。

### 18.2 设计（`cpu1_esc/esc_cpu1.c`、`esc_cpu1.h`；`cpu1/cpu1_main.c`）

`ESC_CPU1_ECHO_TRIG` 选触发源（`esc_cpu1.h`）：

| 值 | 名字 | 触发 |
|---|---|---|
| 0 | `ESC_CPU1_TRIG_POLL` | 和以前一样，`esc_cpu1_poll()` 轮询（约 1 ms 主循环） |
| 1 | `ESC_CPU1_TRIG_SM` | SM0 写事件的 PDI 中断（`INT_ECAT`）：每个写输出的主站帧一次。AL Event Mask（0x0204）= 0x0100；需要 SM0 控制字节的 bit 5（“interrupt in AL Event Request”），测试用 SII 里是 0x24 |
| 2（默认） | `ESC_CPU1_TRIG_SYNC0` | 主站在这个从站上跑 SYNC0 时用 SYNC0 中断（`INT_ECATSYNC0`），否则退回 SM0 中断 |

- **中断接线**：`esc_cpu1_start_irq()` 在 `Interrupt_initModule()`/`Interrupt_initVectorTable()` 和 `esc_cpu1_init()` 之后调用（`cpu1_main.c`），登记 `INT_ECAT`（PIE 1.12）和 `INT_ECATSYNC0`（PIE 1.11，只在 TRIG_SYNC0），SYNC0 用 `ESCSS_configureSync0Connections()` 接到 PIE，打开 ESCSS 的相应中断掩码，把 0x0204 写成 0x0100，返回实际使用的触发源。
- **SM0 中断的应答**：ISR 里读 SM0 缓冲的第一个字节（`esc_cpu1_echo()` 通过 `esc_sm0_take()` 取 SM0；不能回显的布局也照样读第一个和最后一个字节，见 §18.4 F2）会清掉 0x0220[8]，ESC 的 IRQ 随之撤销，然后才清 ESCSS 的标志和 PIE 应答（ESC 手册 sec. II 表 92：SM 状态 0x0805[0] “Interrupt Write” 在缓冲的第一个字节被读后清零；表 47：0x0220[8] 就是 SM0 的这个中断，`research/esc_datasheet/sec2.txt:3864-3870`、`2705-2708`）。
- **SYNC0 的应答方式**：测试 SII 里 SYNC 脉宽 = 0（“acknowledge mode”：SYNC0 保持有效，直到 PDI 读 0x098E），所以 SYNC0 ISR 先读 0x098E，再清 ESCSS 标志（ESC 手册 sec. II 表 111、表 113，`sec2.txt:4504-4512`、`4554-4567`；sec. I 9.2.3.3，`sec1.txt:4930-4937`）。
- **模式切换**（TRIG_SYNC0）：主循环（约 1 ms 一次，`esc_cpu1_poll()` 里调用）统计 SYNC0 中断；SYNC0 ISR 在第一次进来时自己置 `sync0_live = 1`，并把 0x0204 写成 0（屏蔽 SM0 事件，只让 SYNC0 回显，也避免同一周期回显两次；不等主循环，所以 LRW 已经在循环时再开 SYNC0 也不会有周期得到第二次回显）。主循环（约 1 ms 一次，`esc_cpu1_poll()` 里调用）只做 live 1 → 0：`ESC_CPU1_SYNC0_LIVE_MS`（默认 3）个主循环（约 3 ms）内没有 SYNC0 中断，就在关中断下置 `sync0_live = 0` 并把 0x0204 写回 0x0100，然后这一遍直接返回，让刚解除屏蔽的 SM0 中断先来（这个时间必须大于 SYNC0 周期：默认值适合 ≤ 约 2 ms 的周期）。每次切换 `mask_changes` 加 1。
- **回退**（TRIG_SM 和 TRIG_SYNC0 的主循环都带；SYNC0 live 时两种都不做）。两种回退的每个决定都在关中断下、紧挨着回显之前做；有回显中断挂着（`esc_irq_pending()`：ESCSS INTR_MIS 的 IRQ/SYNC0 位）或 `echo_irq` 在这期间变了就跳过，所以 ISR 不会在“测试”和“回显”之间插进来多回显一次：
  1. rescue：SM0 事件挂着（0x0220[8]）、至少 2 个主循环（约 2 ms）没有中断回显时，主循环补一次回显（`echo_rescue`，只在确实写了 SM1 时才计）。
  2. free-run：没有挂着的 SM0 事件、`ESC_CPU1_FREERUN_MS`（默认 10）ms 没有中断回显，并且 SM0 没激活，或激活后主站还没写过 SM0（SM0 状态 0x0805[5:4] = 11，“没有写入过缓冲”；PDI 读 0x0805 没有副作用）时，主循环每 ~1 ms 回显一次，像 TRIG_POLL（`echo_freerun`）；用于主站不写输出、或启动时 SYNC0 还没开始的情况。主站已经写过 SM0 的，不管多慢，只由 SM0 中断回显。
- **计数器**（`g_esc`，`esc_cpu1_state_t`）：`trig`、`sync0_live`、`irq_pdi`（INT_ECAT 进入次数）、`irq_pdi_noirq`（其中 ESCSS 的 INTR_MIS 没有 IRQ 的次数）、`irq_sync0`、`echo_irq`（在中断里做的回显）、`echo_rescue`、`echo_freerun`、`echo_isr_max`（最长的一次中断回显，单位 IPC 计数器 tick = SYSCLK 200 MHz）、`mask_changes`、`sm0_skipped`（取走但不能回显的 SM0 缓冲次数）。
- **日志行**：没有 PD 演示、触发源不是 TRIG_POLL 的 CPU1 镜像约每 10 s 打一行（在两条 CM 日志行之间；`esc_cpu1_log_stats()`，打印期间阻塞约 10 ms，回显在中断里照常运行；各字段取自关中断下拍的一份快照，所以彼此一致）：
  ```
  C1: echo w <回显总数> irq <中断回显> resc <rescue> free <free-run> | pdi <irq_pdi>/<noirq> s0 <irq_sync0> live <sync0_live> mchg <mask_changes> | max <ticks> t
  ```
  字符串刻意写得很短：CPU1_RAM 配置的 `.const` 已经接近 0x800 字。带 PD 演示的镜像（`ecat_cpu1_esc_pd`）用自己的 `C1: pd …` 行，不打这一行。
- **选择模式**：编译选项，例如
  ```bash
  cd E:/C2000/ecat_master/cm/build
  C:/Python314/python build.py ecat_cpu1_esc                              # 默认 = TRIG_SYNC0
  C:/Python314/python build.py ecat_cpu1_esc -D ESC_CPU1_ECHO_TRIG=0      # 回到轮询
  C:/Python314/python build.py ecat_cpu1_esc -D ESC_CPU1_ECHO_TRIG=1      # 只用 SM0 事件
  C:/Python314/python build.py ecat_cpu1_esc -D ESC_CPU1_FREERUN_MS=20    # free-run 的等待时间
  ```
  `ESC_CPU1_ECHO=0` 完全关掉回显。同一个 target 换选项会覆盖 `out/<target>/` 里的输出，要保留就先拷走。注意：当前源码下 `ecat_cpu1_esc` 的默认构建就是新的中断回显，hw/run4 里 `ecat_cpu1_esc`（轮询）是 2026-12-09 中断回显之前的构建，`ecat_cpu1_esc_irq`、`_pd`、`_scope` 是评审之前的中断回显（§18.4），评审后的构建在 hw/run5；`ecat_cpu1_esc_irq` 是新回显（这是 hw/run4 的目录名，不是 build.py 的 target：里面是 `ecat_cpu1_esc` target 的 `ecat_cpu1_esc.out`）。
- 工具：`hw/tools/elfload.py`（比较 ELF 装载段摘要，CM 的 .out 不是逐字节可重现的）、`hw/tools/uartlog.py`（完整串口采集；c2k 只保留最后 1500 个字符，所以采集时 c2k 带 `--no-uart`）。

### 18.3 上板结果摘要（详见 `hw/run4/RESULTS.md`）

拓扑：28388 J4 → F28P65 ESC（站 1，无过程数据）→ 28388 J5（站 2 `C2K_ESC_TEST`，CPU1 回显）。以下数字都来自 `hw/run4/logs/`。

| 测试 | 结果 |
|---|---|
| s0 回归（`ecat_cm_slaveinfo` + 轮询 `ecat_cpu1_esc`） | 33 000 周期 WKC 3/3，err 0，noframe 0，overrun 0；lat 0..1945 ns，exec 38.6..42.3 µs，per −1.80..+1.78 µs。进 OP 时 err 为 0（run3 是 75，来自旧的 2 Hz 回显）。`slaveinfo_only` 的 summary 全 0 |
| s1 `ecat_cm_master`（身份策略 2、回显检查、DC）+ 轮询回显 | 64 位 DC；15 000 个 FRMW 0x0910 用 615 ms、0 无应答；两站 0x0981 = 0x03；PI 约 3 s 锁定（这四项取自 s2 日志的启动段：同一个 CM 镜像，s1 的串口采集没有覆盖启动段）；iterm 7 ns/周期（晶振差约 7 ppm，推断）；dc err 约 −4.6..+1.6 µs，0x092C 差 −2..+2 ns（都不算进 OP 后的第一个窗口）；61 000 周期 echo mism 0。轮询回显：计数器 +1 约 98.8 %，滞后 1 约 98.3 %、滞后 2 约 1.7 % |
| s2 同上 + 中断回显（SYNC0 模式） | 66 000 周期：计数器每周期 +1，滞后恒为 1，mism 0；`INT_ECAT` 从没有被 SYNC0 引起（noirq 0）；710 次 free-run 回显都在 SYNC0 开始前（推断：从第一条非零统计行起不再增长）；中断里的一次回显最长 6.6 µs（`echo_isr_max`，不含进出中断） |
| s3 `ecat_cm_pd` + `ecat_cpu1_esc_pd`（轮询周期） | owner cpu1，out new 1000/s，reuse/skip/torn 0；age 751..753 µs；cost o/i 7.97/4.87 µs；CPU1 miss 0 busy 0；frame lag 1，echo lag 2。启动阶段的采集丢失 |
| s4 `ecat_cm_isr` + `ecat_cpu1_esc_scope`（SM 模式） | 周期误差 −0.425..+0.430 µs（轮询约 ±1.8 µs）；start/lat 2.2..2.65 µs，是常数偏移（推断：等待之后的 64 位 `now_ns()` 换算约 2 µs，没有用示波器核对）；isr 76..81 µs，负载 8.0 %；late 0 early 0；echo lag 1 |
| s5 `ecat_cm_isr_dc` + `ecat_cpu1_esc_scope`（稳态） | 229 000 周期 WKC 3/3，err 0，overrun 0；echo lag 1 全部、计数器每周期 +1；DC lock 1，iterm 7（45 个窗口里有 2 个是 6），0x092C −3..+2 ns；中断周期误差每秒窗口多数在 ±0.5 µs 内（一个窗口 −0.96..+1.02 µs）；isr 多数 83..88 µs，负载 8.7 %；CPU1 回显是 SYNC0 模式（最终代码：`pdi 0/0 s0 220892 live 1 mchg 1`，resc 0） |
| s6 `ecat_cm_isr` + `ecat_cpu1_esc_pd`（定时器触发） | owner cpu1，torn 0，age 967 µs 恒定；frame lag 2，echo lag 3（CPU1 定时器相位落在 CM 周期附近，§15.7：随机，每次启动不同） |
| s7 同上，同步触发 + CPU1 暂停 300 个 tick | frame lag 1；pub->read 4..5 µs，send->read 50..55 µs；暂停时 CM 在 10 ms 超时后收回输出（age 最大 10 938 µs），自己的回显检查恢复（ok 289，mism 0）；CPU1 看到 foreign 1，之后重新拥有输出（chg 3 lost 1，torn 0） |
| s8 `ecat_cpu1_esc_irq` + `ecat_cm_slaveinfo`（留在板子上） | SM 模式，18 090 次中断回显，rescue 0，掩码切换 0 |

没做：J2 测试点的示波器测量（§16.4）、`APP_ISR_SPIN_US=0` 对比、SDO/CoE（两个从站没有邮箱）。待办：用示波器核对 ~2.2 µs 的 lat 偏移。（新回显的 Zynq 主站复测已在评审修复之后做了，见 §18.4。）s2 烧的 CPU1 镜像是 `ecat_cpu1_esc_irq` 的一个早期构建（sha256 `a7efbb62…`），和 `SHA256SUMS.txt` 里的不是同一个文件，见 `hw/run4/RESULTS.md`。两者只差 `s_sync0_idle_ms` 的启动初值（最终代码是 0xFFFF；早期构建没有初值，启动时多切换两次掩码，所以 s2 第一条统计行是 `live 0 mchg 2`，之后 `mchg 3`）；最终代码的 SYNC0 模式在 s5 里跑过（`mchg 1`），SM 模式在 s4、s8 里跑过。

### 18.4 评审修复（F1–F5）与 run5 上板

run4 之后评审了中断驱动回显（`cpu1_esc/esc_cpu1.c`、`esc_cpu1.h`、`cpu1/cpu1_main.c`），修了五处；§18.2 已按修复后的代码写。

- **F1（回退的竞态）**：主循环的两个回退（rescue、free-run）以前是开中断测试、关中断回显，中间 ISR 可能已经回显，结果是多一次回显或 rescue 计数虚增。现在每个决定都在关中断下、紧挨着回显之前做；有回显中断挂着（新函数 `esc_irq_pending()`：ESCSS INTR_MIS 的 IRQ/SYNC0 位）或 `echo_irq` 变了就跳过。把 AL 事件掩码切回去（SYNC0 不再 live）之后看门函数直接返回，让刚解除屏蔽的 SM0 中断先来。
- **F2（不能回显的 SM0 布局）**：新函数 `esc_sm0_take()` 在 SM0 激活时总是取走缓冲（读第一个和最后一个字节），即使它不能回显（起始或长度为奇数、长于 64 字节）。以前这种布局会让 0x0220[8] 和 PDI IRQ 一直置位。计入新计数器 `g_esc.sm0_skipped`；SM0 现在在检查 SM1 之前取。
- **F3（`sync0_live` 的设置位置）**：SYNC0 ISR 第一次进来时自己置 `sync0_live = 1` 并写 0x0204 = 0，所以 LRW 已经在循环时再开 SYNC0 也不会有周期得到第二次（SM0）回显。主循环只做 live 1 → 0 的切换（在关中断下，`ESC_CPU1_SYNC0_LIVE_MS` 个主循环内没有 SYNC0 中断）。
- **F4（统计行）**：`C1: echo w …` 从关中断下的快照打印，各字段一致。run4 里 pdi 减 irq 差 3 是打印错位，不是丢中断。
- **F5（free-run 条件）**：free-run 只在 SM0 未激活，或主站激活后还没写过 SM0（0x0805[5:4] = 11，PDI 读它没有副作用，ESC 手册 sec. I：PDI 读到的是实际值）时才做；慢主站（周期 > `ESC_CPU1_FREERUN_MS`）因此不会再得到多余的回显。Rescue 的条件没变。

**run5 上板**（2026-12-09，链路和 run4 相同；CPU1 是修复后的 `ecat_cpu1_esc` CPU1_FLASH，CM 镜像是 run4 的拷贝；数字都在 `hw/run5/logs/*.log`，镜像哈希在 `hw/run5/SHA256SUMS.txt`）：

| 测试 | 结果 |
|---|---|
| t1 `ecat_cm_master`（DC，两站开 SYNC0）→ SYNC0 模式 | 到 cyc 27 000，每个周期计数器 +1、echo lag 1，mism 0，WKC 3/3，err 0；DC lock 1，iterm 7；CPU1 `resc 0 free 702`（启动阶段、SYNC0 之前）`pdi 2/0 live 1 mchg 1`，回显中断最长 1319 计数 = 6.6 µs |
| t2 `ecat_cm_isr`（定时器中断周期，无 DC）→ SM0 事件模式 | 每个周期计数器 +1、echo lag 1；CPU1 `resc 0 free 116`，pdi 等于 irq |
| t3 t2 的延续，然后交还 | 延续到 cyc 152 000，resc 0，pdi 等于 irq（150 262）；留在板子上的是修复后的 CPU1 + `ecat_cm_slaveinfo`（轮询，无回显检查）：WKC 3/3，err 0，resc 0（`t3_handback_listen.log`，到 cyc 113 000） |

没测：F3 的场景（这个 CM 主站在进 OP 之前就开 SYNC0）、F2 的布局（测试 SII 的 SM 都是 4 字节）、帧正好落在 SYNC0 前后几 µs 内的情况。

另一个主站（Zynq‑7015 PS 上的裸机 SOEM，1 ms，两站都开 SYNC0，帧相对 SYNC0 以约 8 ppm 漂移）用修复后的 CPU1（`bebcbdcd…`）复测了 10 000 个周期：计数器 9999 次全部 +1，回显滞后全部是 1，WKC 全是 3，丢帧 0，跑完后站 2 的 DC 差 0 ns；这次帧没有落到 SYNC0 附近，所以没有出现滞后 0 或 2（结果由 Zynq 会话转来，见 `hw/run5/RESULTS.md` t4）。完整内容见 `hw/run5/RESULTS.md`。
