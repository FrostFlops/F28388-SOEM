# F28388D CM EtherCAT 主站：构建系统、CPU1 伴随固件、NIC 驱动、SOEM 移植与应用

状态（2026-12-09）：固件在真实硬件上运行过（见 §13、§14）。测试链是 28388 J4（CM EMAC，SOEM 主站）-> F28P65 ESC（站 1，无过程数据）-> 28388 J5（片上 ESC，站 2 `C2K_ESC_TEST`，由 CPU1 做 PDI 仿真和过程数据回显）。这是研究/测试项目，不是产品。

本文说明：怎么构建、怎么烧写和运行、固件各部分的设计、应用选项、板上实测结果，以及没有验证的东西和限制。SOEM 移植层与上游的分离方式、接口契约和升级步骤在 `soem_port/UPSTREAM.md`。

另外：port 中与 SOEM 打交道的部分和应用逻辑还在 Linux 上对着一个软件 ESC 模拟器测过（和上游 Linux SOEM 逐帧比较、掉站恢复、身份/回显/DC 检查、CPU1 接口、定时器中断周期）；这些测试和模拟器不在本公开仓库里。时序数字以板上结果为准。

**安全：J4 绝不能接到局域网。** 主站镜像启动后会往线上发 EtherCAT 帧（EtherType 0x88A4），并向应答的设备写寄存器。镜像里的“先听 10 s，收到任何帧就不发”只是启发式的辅助判断，一个恰好安静 10 s 的局域网仍会被当成直连。安全只能靠接线：EtherCAT 链和局域网分开，换别的 CM 镜像之前不要接别的东西。

## 目录

```
cm/
  build/build.py          构建引擎（只用 Python 标准库，逐个文件顺序编译，不并行）
  build/targets.py        工具链 profile（照抄 C2000Ware 工程选项）+ 各 target 定义
  common/ecat_ipc.h       CPU1 与 CM 共用的 MSGRAM 数据结构（两个核都 include）
  common/ecat_pd_ipc.h    CPU1 <-> CM 过程数据接口的两个共享块和协议（§10）
  cpu1/                   CPU1 伴随固件：ecat_cpu1.c（可复用函数）+ cpu1_main.c（独立 main）；
                          ecat_pd_cpu1.c（过程数据 API）+ ecat_pd_demo.c（演示控制环）只在 ecat_cpu1_esc_pd 里编译
  cpu1_esc/               CPU1 上的 ESC 初始化、PDI 仿真和过程数据回显（esc_cpu1.c/.h，§12）
  cm_common/              CM 公共：cm_log（MSGRAM 日志环 + 迷你 printf）、cm_time（IPC 计数器时基）
  nic/                    nic_cm.c/.h：CM EMAC + DP83822 的轮询网卡层（不依赖 SOEM）
  cm_probe/               CM 原始 EtherCAT 探针（probe_main.c、probe.h）
  soem_port/              SOEM v2.0.1 的 CM 移植（osal/f2838x_cm、oshw/f2838x_cm、选项、工具），见 soem_port/UPSTREAM.md
  cm_slaveinfo/           SOEM 应用：从站列表 -> SAFE-OP -> OP -> 周期（ecat_app.c 与平台无关，main_cm.c 是 CM 入口）；
                          ecat_pd_cm.c/.h（CPU1 过程数据接口，§10）、ecat_isr_cm.c/.h（周期中断，§11）
  link/                   附加链接命令文件（cm_soem_flash.cmd 是 SOEM 镜像的完整 .cmd，派生自 C2000Ware 的 combined_sxram 版）
  out/                    构建输出（全部生成，可删）
```

## 1. 构建

Windows 上没有 GNU make，所以用 Python 脚本。需要的东西（路径是 `build/targets.py` 和 `build.py` 里的默认值，可以用环境变量改）：

| 项 | 默认路径 | 环境变量 |
|---|---|---|
| TI Arm C/C++ 编译器 armcl v20.2.7.LTS（CM 用） | `C:/ti/ti-cgt-arm_20.2.7.LTS` | `CGT_ARM` |
| TI C2000 编译器 cl2000 v25.11.1.LTS（CPU1 用） | `D:/ccs21/ccs/tools/compiler/ti-cgt-c2000_25.11.1.LTS` | `CGT_C2000` |
| C2000Ware 26.02.00.00（就地只读引用，不拷贝） | `C:/ti/C2000Ware_26_02_00_00` | `C2000WARE_ROOT` |

另外要 Python 3（只用标准库）和 PATH 上的 git（SOEM 镜像的构建用它检查子模块）。

```bash
cd cm/build
python build.py --list                       # target、源文件、每组的 include 顺序
python build.py                              # 默认 target：ecat_cpu1 + ecat_cm_probe（RAM + FLASH）和全部 ecat_cm_* SOEM 镜像（FLASH）
python build.py ecat_cm_probe --config CM_FLASH
python build.py --rebuild                    # 忽略增量判断，全部重编
python build.py --clean                      # 删除 out/<target>/<config>
python build.py ecat_cpu1_esc ecat_cm_master --strict      # CPU1 ESC + 回显，CM 主站带身份检查、回显检查、DC
python build.py ecat_cm_isr_dc ecat_cpu1_esc_scope --strict # 定时器中断周期 + DC
python build.py ecat_cm_slaveinfo --opt off  # 调试变体（默认 -O2）
python build.py ecat_cpu1_esc -D ESC_CPU1_ECHO_TRIG=0   # CPU1 的回显改为轮询（选项见 §12）
```

选项：`--opt 2`（覆盖优化级别）、`-D NAME=VAL`（给每个源文件加宏；值里有引号时整体作为一个参数传）、`--driverlib Release`（默认 Debug，与 C2000Ware 工程一致）、`--strict`（自己的源文件有 warning 就失败；C2000Ware 和 SOEM 组不算。没有重编的对象和链接，用上次编译时存在 `.diag.json` 里的诊断计数，所以增量构建也算数）、`--stock-cmd`（不用 target 的 cmd 覆盖，见 §4.1、§4.2）、`-v`（打印完整命令行）。退出码：全部成功（含链接后的符号检查）为 0，否则 1。`--config` 只在 target 自己的 `configs` 里选：没指定 target 时跳过没有该配置的 target，指定了 target 却给了它没有的配置就报错退出。

### 1.1 target

| target | 核 | 内容 | 配置 | 默认构建 |
|---|---|---|---|---|
| `ecat_cpu1` | CPU1 | 伴随固件：时钟、引脚、PHY 复位、启动 CM、日志转发。不初始化 ESC | RAM + FLASH | 是 |
| `ecat_cpu1_esc` | CPU1 | 同上 + `cpu1_esc/` 的 ESC 初始化、PDI 仿真、过程数据回显（默认中断驱动，§12）。28388 自己的 ESC 才会作为从站出现 | RAM + FLASH | 否 |
| `ecat_cpu1_esc_pd` | CPU1 | `ecat_cpu1_esc` + CPU1 控制环演示（§10.6） | 只有 FLASH（RAM 配置的 `.const` 放不下） | 否 |
| `ecat_cpu1_esc_scope` | CPU1 | `ecat_cpu1_esc` + `ECAT_CPU1_SCOPE_PINS=1`（示波器测试点引脚交给 CM，§11.4） | RAM + FLASH | 否 |
| `ecat_cm_probe` | CM | 原始 EtherCAT 探针（§7） | RAM + FLASH | 是 |
| `ecat_cm_slaveinfo` | CM | SOEM：从站列表 -> SAFE-OP -> OP -> 1 ms 轮询周期，统计在 `g_ecat` | 只有 FLASH | 是 |
| `ecat_cm_slaveinfo_only` | CM | 同上，加 `CM_SLAVEINFO_ONLY=1`：只列出从站，不进 OP | 只有 FLASH | 是 |
| `ecat_cm_master` | CM | `ecat_cm_slaveinfo` + `APP_ID_POLICY=2 APP_ECHO_CHECK=1 APP_DC=1`：身份不符拒绝 OP、回显检查、DC（轮询周期） | 只有 FLASH | 是 |
| `ecat_cm_pd` | CM | 轮询主站 + 回显检查 + CPU1 过程数据接口（`APP_PD=1`） | 只有 FLASH | 是 |
| `ecat_cm_isr` | CM | `ecat_cm_pd` 的选项 + 周期放进定时器中断（`APP_ISR=1`） | 只有 FLASH | 是 |
| `ecat_cm_isr_dc` | CM | `ecat_cm_isr` + `APP_ID_POLICY=2 APP_DC=1`（DC 的 PI 在中断里） | 只有 FLASH | 是 |

- SOEM 镜像没有 CM_RAM 配置：代码（-O2 约 51 KB 以上）、SOEM 上下文（约 32 KB）、IOmap（4 KB）、NIC 缓冲（15 KB）、栈（4 KB）加起来超过 CM 全部约 94 KB RAM。
- 常用的 `-D` 变体（覆盖同一个 `out/` 目录，要保留先拷走）：`ecat_cm_isr_dc -D APP_CYCLE_US=500`（或 250、125）改周期；`ecat_cm_isr -D APP_ISR_SPIN_US=0`（中断一来就发，不等待）；`ecat_cpu1_esc_pd -D ECAT_PD_DEMO_TRIGGER=1`（CPU1 由 IPC 标志触发）；`-D ECAT_PD_DEMO_PAUSE_AT=25000`（演示在第 25000 个 tick 起停 300 个 tick）；`ecat_cm_pd -D APP_PD_LOSS_POLICY=1`；`ecat_cpu1_esc -D ECAT_CPU1_ESC_RESET_TEST_S=45`（测试钩子，§14）。
- 与 C2000Ware 工程的偏差（都写在 `build/targets.py`）：SOEM 镜像 `--opt_level=2`（C2000Ware 是 off）；SOEM、port、应用三组加 `--c11`；只对上游那一组压制 #190、#515（上游 4 条已知的无害 warning）；栈 4096、heap 0；链接文件用 `link/cm_soem_flash.cmd`；探针栈 2048。**没有定义 `USE_20MHZ_XTAL`**：这块 controlCARD 是 25 MHz 晶振（`cpu1_main.c` 里定义它会直接 `#error`；C2000Ware 3.2.0.0 之前的 C2000 软件默认按 20 MHz 写，移植时要核对时钟设置）。
- 每个 SOEM 镜像的构建都会先运行 `soem_port/tools/gen_ec_options.py`：检查 `third_party/SOEM` 在钉住的 commit（v2.0.1）上、没有本地改动，否则构建失败；然后从上游模板生成 `out/<target>/CM_FLASH/gen/soem/ec_options.h`，生效的选项值和上游 commit 记进 `build_manifest.json`。
- 输出在 `out/<target>/<config>/`：`obj/<组名>/*.obj`（另有 `.d` 依赖文件、`.cmd.json` 命令签名和 `.diag.json` 诊断计数，用于增量构建）、`gen/`（生成的头文件）、`<target>.out`、`.map`、`_linkInfo.xml`、`build.log`、`build_manifest.json`（编译器版本、实际用到的 .cmd、C2000Ware 输入文件的 SHA-256、内存占用、符号检查结果、.out 的 SHA-256、`compiled`/`reused` 等）。
- 每个镜像 target 链接成功后还会在 `out/<target>/` 写 `.project` 和 `.cproject` 两个小文件。它们是给另一个烧写命令行工具用的描述文件桩，**不是 CCS 工程**，可以忽略，不要导入 CCS。
- CM 的 .out 不是逐字节可重现的：同一份源码连续两次 `--rebuild`，.out 文件有几百个字节不同、SHA-256 也不同，差别在调试信息里，ELF 装载段完全相同。核对两个镜像是不是同一份代码时用 `hw/tools/elfload.py`（§3.3）比较装载段，不要比较文件哈希。

## 2. 构建系统设计

### 2.1 C2000Ware 文件：就地只读引用，不拷贝

| 用途 | 文件 |
|---|---|
| CM 启动/器件 | `device_support/f2838x/common/source/cm.c`、`startup_cm.c`；头文件目录 `device_support/f2838x/common/include` |
| CPU1 启动/器件 | `device_support/f2838x/common/source/device.c`、`f2838x_codestartbranch.asm` |
| driverlib | `driverlib/f2838x/driverlib_cm/ccs/Debug/driverlib_cm.lib`、`driverlib/f2838x/driverlib/ccs/Debug/driverlib.lib` |
| 链接命令 | CM_RAM：`2838x_RAM_lnk_cm.cmd`；CM_FLASH：`link/cm_probe_flash.cmd`（探针）或 `link/cm_soem_flash.cmd`（SOEM）；CPU1：`2838x_RAM_lnk_cpu1.cmd` / `2838x_FLASH_lnk_cpu1.cmd` |

### 2.2 编译/链接选项从哪来

`build/targets.py` 的 `PROFILES` 照抄 C2000Ware 的 `ethernet_ex2_phy_loopback.projectspec`（CM）和 `ethernet_c28x_config.projectspec`（CPU1）：

- CM：`--opt_level=off --define=DEBUG --float_support=none -mv7M4 -me --diag_warning=225 [--define=_FLASH]`；链接 `--stack_size=1024 --heap_size=1024 --library=libc.a [--define RAM]`；再加 CCS 为 Cortex-M 工程自动加的选项（`--code_state=16 --diag_wrap=off --display_error_number --gen_func_subsections=on`，链接 `--reread_libs --warn_sections --rom_model --xml_link_info`）。
- CPU1：`-v28 -ml -mt --cla_support=cla2 --float_support=fpu64 --tmu_support=tmu0 --define=DEBUG --define=CPU1 [--define RAM | --define=_FLASH] --diag_warning=225 --diag_suppress=10063`；链接 `--entry_point code_start --stack_size=0x3F8 --heap_size=0x200`；再加 CCS 对 TMS320F28388D 的器件默认值 `--idiv_support=idiv0 --vcu_support=vcrc --abi=eabi`。

### 2.3 源文件组、include 顺序、生成步骤

- **源文件组（groups）**：每组有自己的 `root`（任意目录，例如 `{SOEM}` = `third_party/SOEM`）、`files`（相对 root 的 glob）、`exclude`、组内 `includes` / `defines` / `cflags`（例如 SOEM 组加 `--c11`）、`third_party`（warning 照常显示，但 `--strict` 不因它失败）。对象文件放在 `out/<target>/<config>/obj/<组名>/`，上游目录里不写任何东西。
- **include 搜索顺序（固定）**：组内 `includes` -> `{GEN}`（本 target/配置生成的头文件目录）-> target 的 `includes` -> C2000Ware 的 device_support include 和 driverlib 目录 -> 编译器自带 include。`python build.py --list` 会把每组的实际顺序打印出来。
- **生成步骤（gen）**：编译前运行；`{'cmd': [...], 'inputs': [...], 'outputs': [...]}` 运行外部命令，按输入时间戳和命令签名判断是否需要重跑（`always` 表示每次都跑，`record` 表示把生成器的 JSON 记进 manifest）；`{'builtin': 'build_info'}` 给探针和所有 SOEM 镜像生成 `ecat_build_info.h`（target、配置、编译器版本、C2000Ware 版本（取自目录名）、driverlib 变体，启动日志第一行打印前四项；不含时间戳，内容不变就不重写，所以只在换编译器、C2000Ware 或 `--driverlib` 时变化）。
- **链接命令文件**：profile 的 C2000Ware .cmd（可用 `cmd_override` 按配置替换）+ target 的 `link_cmds`（追加我们自己的 `SECTIONS`；TI 链接器接受第二个文件里的第二个 `SECTIONS` 块）。
- **链接后检查**：`symbol_checks` 从 .map 的符号表核对共享内存对象的地址；`symbol_ranges` 核对符号落在给定范围内（`vectorTableFlash` 必须在 C0RAM，§4.3）；内存区占用写进 build.log 和 manifest。
- 工具（`soem_port/tools/`）：`gen_ec_options.py`（选项生成）、`map_budget.py`（`python -I soem_port/tools/map_budget.py out/ecat_cm_slaveinfo/CM_FLASH/ecat_cm_slaveinfo.map`，打印 RAM/flash 预算）、`test_upstream_candidate.py`（把 port 放进上游 `git archive` 导出的副本，用上游 CMake + Ninja + armcl 构建，见 `soem_port/UPSTREAM.md` §8）。

## 3. 烧写、启动和串口输出

### 3.1 烧写

CPU1 镜像（`out/<target>/CPU1_FLASH/*.out`）烧给 CPU1，CM 镜像（`out/<target>/CM_FLASH/*.out`）烧给 CM。用 TI 的工具（CCS 或 UniFlash），经 controlCARD 上的 XDS100v2；MCU 要单独供电（J3 或扩展坞）。配对：

| CPU1 镜像 | CM 镜像 | 用途 |
|---|---|---|
| `ecat_cpu1` | `ecat_cm_probe` | 探针，不带 ESC；预期超时 |
| `ecat_cpu1_esc` | `ecat_cm_probe` | 探针，ESC 应答（WKC 1） |
| `ecat_cpu1_esc` | `ecat_cm_slaveinfo_only` / `ecat_cm_slaveinfo` / `ecat_cm_master` | 从站列表 / 1 ms 周期 / 加身份检查、回显检查、DC |
| `ecat_cpu1_esc` | `ecat_cm_isr` / `ecat_cm_isr_dc` | 定时器中断周期（+ DC），没有示波器测试点（CM 日志 `scope: ... NOT handed over`，无害）。§13.3、§14 的中断主站结果都用这个组合 |
| `ecat_cpu1_esc_scope` | `ecat_cm_isr` / `ecat_cm_isr_dc` | 同上，另把示波器测试点引脚交给 CM（§11.4） |
| `ecat_cpu1_esc_pd` | `ecat_cm_pd` / `ecat_cm_isr` | CPU1 控制环使用主站过程数据 |

说明：本项目的板上运行都是用另一个命令行烧写工具完成的；经 CCS / UniFlash 烧写这条路径本身在这里没有跑过。

### 3.2 启动过程

- 上电或复位后 CPU1 从自己的 flash 启动（boot 开关要选 flash）。CPU1 先配好时钟（SYSCLK 200 MHz，AUXPLL 125 MHz -> CMCLK）、以太网时钟、J4 的 MII/MDIO 引脚复用、PHY 掉电脚和复位脚（并脉冲 PHY 复位），再调用 `Device_bootCM()`：把 `BOOT_KEY | CM_BOOT_FREQ_125MHZ | mode` 写进 IPC boot mode 寄存器、置 IPC FLAG0、释放 CM 复位。CM 的 boot ROM 据此跳转：`BOOTMODE_BOOT_TO_FLASH_SECTOR0`（0x03）-> 0x00200000，即 CM_FLASH 镜像的 `.resetisr`；`BOOTMODE_BOOT_TO_S0RAM`（0x05）-> 0x20000800，即 CM_RAM 镜像。
- 默认配对：CPU1_FLASH + CM_FLASH，CPU1_RAM + CM_RAM；`-D ECAT_CM_BOOT_FROM_FLASH=0/1` 可以混搭。CM 的 RAM 镜像必须事先由调试器装进 S0..S3/E0，CPU1 才启动 CM。掉电重启后能脱离调试器运行的只有 FLASH 组合。只有探针有 CM_RAM 配置。
- CM 起来以后先检查 CPU1 的握手块（§6.2），通过才碰 EMAC；然后 `nic_open()`、等链路、先听 10 s，再往下走（只有探针把这几步写进日志；SOEM 镜像在 `ecx_init()` 里做，期间不打印，见 §3.4）。
- 如果 CPU1 单独重启而 CM 还在运行：CPU1 检测到 CM 已经出了复位，不再脉冲 PHY 复位，沿用握手块（保留 nonce、heartbeat、日志读指针），并打印一行 `C1: WARNING: CM already out of reset ...`；仍然调用 `Device_bootCM()`（CM 可能还停在 boot ROM 里等 FLAG0，对已经在运行的 CM 它没有可见影响）。要换 CM 镜像得复位整个芯片。

### 3.3 串口输出和日志工具

- 串口：controlCARD 上 XDS100v2 的虚拟串口接 MCU 的 GPIO28/29（SCIA，115200 8N1）。CM 的 UART 引脚没有接到这个串口，所以 CM 的输出经 MSGRAM 日志环由 CPU1 从 SCIA 发出（§6.1）。CM 的行以 `CM <秒>.<毫秒> ` 开头，CPU1 自己的行以 `C1: ` 开头（时间来自两核共享的 IPC 计数器）。
- `hw/tools/uartlog.py COMx 115200 SECONDS OUTFILE`：把串口完整记到文件（需要 pyserial；去掉回车和非可打印字符）。
- `hw/tools/logsum.py LOG [--from SECONDS]`：汇总一份 CM 主站串口日志：最后一次启动的 `cyc` 行总数，每秒窗口的周期误差、迟到量、中断时间和负载、DC 误差、0x092C，回显检查和 CPU1 回显统计。
- `hw/tools/logthin.py IN OUT [EVERY_S] [EDGE_S]`：把很长的日志抽稀（周期性状态行只保留首尾各 EDGE_S 秒和中间每 EVERY_S 秒一个窗口，其余行全留；计数器是累计值，所以抽稀后的最后几行仍带整次运行的总数）。
- `hw/tools/elfload.py sum FILE...` / `cmp A.out B.out`：ELF 装载段摘要和比较。

### 3.4 预期的串口输出和常见故障

CPU1 先打印 `C1: ecat_cpu1 companion, SYSCLK=200000000 CMCLK=125000000 config=FLASH`、`... flags=0x....; booting CM from flash sector 0`、`C1: CM released from reset`。CM 第一行是 `CM 0.00x <镜像名> CM_FLASH built with TI ARM ... v20.2.7.LTS, C2000Ware 26.02.00.00`，然后是 `cpu1: flags=... sysclk=200000000 cmclk=125000000 enetclk=100000000 ... (heartbeat advancing)`（探针的这一行还带 `bootmode=N`）。之后探针和 SOEM 镜像不同。

探针（`ecat_cm_probe`），按顺序：

1. `nic_open: MII, phy_addr=1 ...`
2. `phy(open) ...`（PHY 寄存器）
3. `nic up, waiting for link`
4. `link up 100 Mbit/s full duplex, AN complete`，接着 `phy(link) ...`
5. `listening 10000 ms before TX (tx_mode=N)`
6. `quiet for 10000 ms: sending one BRD every 100 ms`
7. 之后是 `reply ...` / `timeout ...` 和状态行。

SOEM 镜像，按顺序：

1. `SOEM slaveinfo + cyclic: ecx_init("emac0"), ...`（`ecat_cm_slaveinfo_only` 是 `SOEM slaveinfo-only: ...`）
2. `options: identity policy ...`；中断镜像还有第二行 `options: cycle in a timer interrupt ...`
3. 约 10–12 s 没有 CM 输出：等链路和先听 10 s 都在 `ecx_init()` 里做，不打印（正常，不是死机；CPU1 的 `C1:` 行仍可能出现）
4. `identity check: N slave(s) ...`
5. `DC: ...` 若干行（只有带 DC 的镜像）
6. `N slave(s), expected WKC ...` 和从站列表
7. 结尾取决于镜像：
   - 轮询主站（`ecat_cm_master` 等）：`all slaves OP`，然后 `cyclic loop: ...`
   - 中断镜像（`ecat_cm_isr*`）：先 `cyclic loop: ...`，再 `all slaves OP`
   - `ecat_cm_slaveinfo_only`：以 `slaveinfo done` 结束
8. 之后每秒一组统计行（§8.4）。

| 现象 | 说明 |
|---|---|
| 串口没有任何输出 | CPU1 没跑或波特率不对 |
| CPU1 打印 `no CM log after 3 s` | CM 没启动：flash 里没有 CM 镜像，或启动方式不配对 |
| `EMAC not touched: no CPU1 handshake / stale CPU1 handshake / CPU1 clocks differ` | CPU1 镜像不对、还没运行、停在断点上，或时钟配置与本构建不一致；CM 不碰 EMAC，约每秒复查 |
| 探针：`nic_open failed rc=-9` / `-10` / `-11`；SOEM 镜像：`ecx_init failed (no MAC / no link / TX guard)`，接着 `emac: state 1 nic_rc -9` / `-10` / `-11` | -9：DMA 软复位 20 ms 内没完成，没有 MII 时钟（PHY/引脚）；-10：TSINIT 没完成，ENETCLK 没开；-11：promiscuous 位没写进去 |
| `rc -4`（SOEM 镜像里是 `emac: state 1 nic_rc -4`），PHY id 全 FFFF | PHY 地址不是 1、PHY 还在复位/掉电，或 MDIO 没复用 |
| `state 2`（`emac:` 行） | 6 s 内没有链路 |
| `state 3` | 链路不是 100M 全双工（对端只通告了 10M 或半双工） |
| 探针：`TX stopped`；SOEM 镜像：`state 6 guard 1 (quiet rx N)` | 先听期间收到了帧：J4 在局域网上，或者有别的主站。不要设 `force_tx` |
| `state 7 ... dma_error 1/2` | DMA 致命总线错误 / TX 卡住；发送已停，要复位 CM |
| `no slaves found` | ESC 没有初始化（CPU1 用的是不带 ESC 的镜像），或链路中断 |
| Man/ID 为 0xFFFFFFFF，从站停在 INIT 或 PRE-OP | SII EEPROM 是空白的 |
| `process data does not fit ...` / `process data needs N frames per cycle ...` | 过程数据超过 `EC_MAXIOSEGMENTS` 段，或每周期帧数超过 `EC_MAXBUF`；应用停下 |
| `identity: slave N MISMATCH ...` + `OP refused` | 链上的从站和身份表不符（§9.1）；看 found/expected 两行，用 `-D "APP_ID_TABLE=..."` 改表，或临时用 `-D APP_ID_POLICY=1` 只警告 |
| `DC: SYNC0 slave N: ... (NOT ACTIVE)` | ESC 没接受 SYNC0（0x0981 读回不是 3，或周期不对） |
| 探针只有 `timeout idx=...`、`wkc=0` | 预期：CPU1 用的是不带 ESC 的镜像 |

各应用镜像的常见故障（`ecat_cm_master`、`ecat_cm_pd`、`ecat_cm_isr*`）：

| 现象 | 说明 |
|---|---|
| `dc:` 行 `lock 0` 一直不变，`coarse` 或 `rej` 增长，`iterm` 停在 ±20000（`APP_DC_TOFF_MAX_NS`） | PI 不收敛（§9.3）。先看 `slow` / `jump` / `skip` 是否在增长（样本被过滤）；再看启动日志有没有 `32-bit DC - WARNING`（参考时钟只有 32 位） |
| `dc:` 行的 `band N` 增长，`lock 1` 不变（轮询 `ecat_cm_master` 常见，误差负尾部约 -5.0 µs） | 预期：锁定期间超过 5 µs 但没有超过 10 µs、也没有连续 10 个的样本被迟滞容忍（§9.3），不是故障 |
| `dc:` 行的 `lost K` 增长 | 真的失锁：一个样本 \|误差\| > `APP_DC_UNLOCK_NS`（默认 10 µs），或连续 `APP_DC_UNLOCK_CYCLES`（默认 10）个样本 > `APP_DC_LOCK_NS`；看同一时刻有没有从站复位、拔线或参考时钟跳变 |
| `echo s2:` 里 `stall` > 0 或 `stale` 增长 | CPU1 回显没在跑（CPU1 不是 `ecat_cpu1_esc*` 镜像，或停在断点上）（§9.2） |
| `echo s2:` 里 `mism` > 0 | 回显值不是主站写的：从站可能在 WKC 完整的情况下离开了 OP（SM watchdog -> SAFE-OP+ERR），或丢帧后收下了同类型的旧应答（§15、§16）；看 `notop`、`cyc` 行的 err 和最后的 `summary:` |
| CPU1 一直是 `no master layout yet` | CM 没进周期状态，或 CM 镜像不带过程数据接口（只有 `ecat_cm_pd`、`ecat_cm_isr`、`ecat_cm_isr_dc` 有） |
| `pd:` 行 `c1 absent` | CPU1 不是 `ecat_cpu1_esc_pd`，或演示没找到它的从站（CPU1 行 `slave 0`）（§10.6） |
| `pd:` 行 `torn`，或 CPU1 的 `busy` 持续增长 | MSGRAM 32 位对齐访问是一次总线访问的假设（§10.3、§16）在这块板上不成立，请报告 |
| `lay-mism` 增长 | CPU1 用的是旧布局；只应在 CM 重启后出现一次 |
| `reuse` / `skip` 成对增长 | 两核时钟相位（§10.7），不是错误；需要固定延迟时用同步触发 |
| CPU1 的 `inval` 增长 | WKC 不对（对照 `cyc` 行的 err） |
| `cycle interrupt: on` 但没有 `cyc` 行，或 `cyc` 不增长 | 中断没有到来。先看前面的 `cycle interrupt: CPU timer 0 ... VTOR 0x..., PRIMASK was N` 行：VTOR 应为 0x1FFFE800；`PRIMASK was 1` 表示之前中断被全局关闭。调试器里看 `g_ecat.isr_calls`、`g_isr_cm.arms` 和 NVIC ISER/IPR |
| CM 日志完全停了 | 多半是异常（`startup_cm.c` 的 `faultISR`），用调试器看 PC |
| `measured` 的定时器频率远离 125 MHz | CMCLK 不对；代码用实测值 |
| `scope: ... NOT handed over` | CPU1 不是 `ecat_cpu1_esc_scope`（无害，§11.4） |
| `osal: N mutex misuse(s)` | 中断优先级和 BASEPRI 锁不匹配，或 SOEM 被重入，请报告 |
| `isr:` 行 `late` 增长，或 `entry` 最大值超过 `APP_ISR_SPIN_US`（20 µs） | 主循环屏蔽中断的时间比提前量长；板上最大是 14.4 µs（§14.6）。用更大的 `-D APP_ISR_SPIN_US=...` 重新构建 |
| `overrun` 增长 | 一次中断超过了一个周期，通常是丢帧后等满接收超时；看 `noframe` |
| `isr summary` 里 `win-timeouts` > 0 | 中断超过 3 个周期 + 1 ms 没有回应关窗口请求（§11.2） |
| `g_nic_mmc.rxCRCErrorPackets` 增长（只能用调试器看，日志里不打印） | 可以试试用 `-D ECAT_MII_QUAL_ASYNC=1` 重新构建 CPU1（§5.1，开放问题） |

调试器里可看的变量：`g_ecat`（`state`、`slavecount`、`slave[1..]`、统计）、`g_oshw_mac_emac`（`state`、`guard_why`、`quiet_rx`、`link_*`）、`g_nic_stats`、`g_nic_mmc`、`g_probe`；日志环在 CM 地址 0x20082000（CPU1 地址 0x038000）。连调试器会经 GEL 复位核，所以一般直接断电；用调试器暂停 CM 会让周期中断，处于 OP 的从站会因 SM watchdog 进入 SAFE-OP+ERR，恢复后状态检查会 ACK 并重新请求 OP。

## 4. CM 的 flash 链接文件

### 4.1 为什么不用 C2000Ware 的 `2838x_FLASH_lnk_cm.cmd`

用它链接探针会失败（`python build.py ecat_cm_probe --config CM_FLASH --stock-cmd` 可复现）：`error #10099-D: program will not fit into available memory ... placement with alignment fails for section ".cinit"`。原因：该文件里 `.text : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1`，`.cinit : > CMBANK0_SECTOR0`；`--opt_level=off` 时 `.text` 约 20.7 KB，拆分分配先把 16 KB 的 SECTOR0 填满，`.cinit` 就放不下了。TI 自带的 `2838x_FLASH_lnk_shared_cm.cmd`（TI 的 CM USB 例程用它）只在这几点不同：`.text/.const >> SECTOR0..2`、`.cinit > SECTOR2`、RAM 区长度各少 1 字节、多两个 DCSM 段。

### 4.2 `cm_probe_flash.cmd` 与 `cm_soem_flash.cmd`

- `link/cm_probe_flash.cmd` = 上面那个 shared 文件的拷贝，只把 `.vftable` 改放 C0RAM。
- `link/cm_soem_flash.cmd`：SOEM 镜像的完整 .cmd，派生自 `2838x_FLASH_combined_sxram_lnk_cm.cmd`（改动及原因写在文件头）：`.bss` 放 S0–S3 合并区（SOEM 上下文约 32 KB 超过 S3 的 16 KB），`.text` 在 SECTOR4 放不下时允许溢出到 SECTOR5，`.vftable` 放 C0RAM。
- 两者都由 `targets.py` 的 `cmd_override` 接上，再追加 `link/cm_ecat_sections.cmd`（把共享内存对象绑到固定地址，§6.2）。

### 4.3 flash 向量表

CM_FLASH 的 `startup_cm.c` 里 `vectorTableFlash` 不是 const，链接后 `.vftable`（0x00200400，0x140 B）在 `__TI_cinit_table` 里是“从 SECTOR2 解压复制到 0x00200400”的记录，即运行时往 flash 里“复制”，而 flash 中这块不会被编程（从 map 推断，TI 例程的 map 里完全一样）。`CM_init()` 把 VTOR 指向这里，所以 flash 里的向量表在 FLASH 镜像中是擦除值。处理办法：两个 .cmd 都把 `.vftable` 放进 C0RAM，由同一条 cinit 记录在 `main()` 之前把表建好，`build.py` 的 `symbol_ranges` 检查 `vectorTableFlash` 落在 C0RAM（构建中为 0x1FFFE400）。这样 fault 至少能进到 `startup_cm.c` 的 `faultISR`；是否真能进到 `faultISR` 没有在板上验证。DEBUG 构建里 driverlib 的 ASSERT 失败会进 `__error__()` 执行 `bkpt #0`，不接调试器时升级成 HardFault。

## 5. CPU1 伴随固件（`cpu1/`）

### 5.1 做什么（`cpu1_main.c` + `ecat_cpu1.c`）

1. `Device_init()`：C2000Ware 26.02 的 25 MHz 默认分支，SYSCLK 200 MHz，AUXPLL 125 MHz -> CMCLK；内部已调 `Device_initGPIO()`，按 C2000Ware 以太网 CPU1 配置（`cm_common_config_c28x.c`）再调一次（幂等）。
2. LED1（GPIO31）归 CPU1，每 500 ms 翻转；LED2（GPIO34）设成输出后交给 CM（`GPIO_setControllerCore(34, GPIO_CORE_CM)`）。
3. SCIA（GPIO28/29，115200 8N1）。
4. 以太网（`ecat_cpu1_enet_setup()`）：`SysCtl_setEnetClk(DIV_2, SYSPLL)` -> PTP 参考时钟 100 MHz；17 根 MII/MDIO 引脚复用与 TI 的 `cm_common_config_c28x.c` 完全相同；PHY 掉电脚 GPIO108 = 1、复位脚 GPIO119 = 1；等 10 ms。**EMAC 是 CM 独占外设，没有 `SysCtl_allocateSharedPeripheral`**（可分配列表只有 USB、ETHERCAT、CAN_A/B、MCAN_A）。
5. 在 CPU1->CM MSGRAM 写握手块（`ecat_c1_to_cm`：magic、标志位、SYSCLK/CMCLK/ENETCLK、CM 启动方式、nonce、心跳、日志读指针），然后 `Device_bootCM()`。
6. 主循环：转发 CM 日志到 SCIA、LED1、心跳。`ecat_cpu1_esc` 系列镜像里还有 ESC 初始化和回显（§12）。

与 TI 配置的有意差异：

- **先配好时钟、引脚、PHY，再启动 CM。** TI 是先 bootCM 后复用引脚；而 CM 的 `Ethernet_initInterface()` 里 DMA 软复位无超时忙等，需要 PHY 的 MII 时钟，PTP 设置函数无超时忙等 ENETCLK。
- PHY 控制脚先写输出锁存器再设成输出（TI 先设方向再写 1，可能有短暂低电平），并默认把 RESET_N 拉低 100 µs 再释放（`ECAT_PHY_RESET_PULSE=1`，DP83822 要求 >= 10 µs），这样 CPU1 在 CM 还处于复位时启动（上电、整片复位），PHY 都从 strap 重新开始；如果 CM 已经出了复位（例如 CPU1 单独重启），就不脉冲，以免断掉正在使用的链路（§3.2）。
- 可选 `ECAT_MII_QUAL_ASYNC=1`：给 MII 输入脚设 `GPIO_QUAL_ASYNC`（TI 的 ESC 引脚设了，以太网引脚没设）；默认 0 = 与 TI 相同。是否需要是开放问题（板上直连时没有看到问题）。

## 6. CM 的文本输出与共享数据

### 6.1 为什么不用 CM UART

XDS100v2 的虚拟串口接 MCU 的 GPIO28（MCU 接收）和 GPIO29（MCU 发送），这两个脚的复用里只有 SCIA（C28x 外设）。CM 的 UART0 只能复用到 GPIO42/43（本卡接 USB D-/D+）或 GPIO84/85（HSEC 插针，板上没有 USB 转串口）。所以 CM 把日志写进 CM->CPU1 MSGRAM 的环形缓冲 `ecat_cm_log`，CPU1 读出来从 SCIA 发出（`\n` -> `\r\n`）。调试器随时可以直接读这块 RAM。

### 6.2 共享对象和地址（`common/ecat_ipc.h`）

| 对象 | 写者 | CM 地址 | CPU1 地址 | 大小 |
|---|---|---|---|---|
| `ecat_c1_to_cm`（段 `ecat_ipc_c1`） | CPU1 | 0x20080000 | 0x039000 | 64 B |
| `ecat_cm_log`（段 `ecat_ipc_log`） | CM | 0x20082000 | 0x038000 | 32 B 头 + 1024 B 环 |

两个段由 `link/cm_ecat_sections.cmd` 和 `link/cpu1_ecat_sections.cmd` 绑定到 MSGRAM0 起始地址，`type = NOINIT`。不用 C2000Ware 的 `MSGRAM_CPU1_TO_CM` 等段名：CM 侧 `IPC_getCounter()` 会把 driverlib 的 ipc.obj 拉进来，它自己的消息队列也放在这些段里，两核偏移不同就会错位（构建的符号检查会报出来）。driverlib 的 ipc.obj 会在 4 块 MSGRAM0 里各占 272 B。

日志协议：`head`（CM 写）/`log_tail`（CPU1 写）都是自由增长的字节计数；CPU1 宣告了 `ECAT_C1F_LOG_PUMP` 时，放不下的整条消息丢弃并计入 `dropped`；`nonce`（CPU1 启动时的 IPC 计数器低 32 位）防止 CPU1 把上一次运行残留的环当成新数据。握手块在 NOINIT 的 MSGRAM 里，除上电外的复位都不清它，所以 CM 不把 magic/version 当作 CPU1 正在运行的证据：`cm_log_cpu1_alive()` 要求 `heartbeat` 在 1.5 s 内变化过；`cm_log_cpu1_check()` 依次检查握手块有效、心跳在走、三个标志（ENETCLK、MII 引脚、PHY 已释放）齐全、`cmclk_hz == CM_CLK_FREQ`（125 MHz）、`enetclk_hz == NIC_PTP_REF_HZ`（100 MHz）、`sysclk_hz` 在 10–400 MHz（时基按它换算，不要求正好 200 MHz）。任何一项不满足都不碰 EMAC，约每秒复查一次、每 5 次记一行原因（CPU1 停在断点上时，恢复运行后 CM 自己继续）。心跳确认之后才打开日志泵。

## 7. NIC 驱动（`nic/`）与原始探针（`cm_probe/`）

### 7.1 `nic_cm.c`：CM EMAC + DP83822 的轮询网卡层

不依赖 SOEM，探针和 SOEM 胶水共用。基于 C2000Ware 的 `driverlib_cm` 以太网驱动。要点：

- `nic_open()`：先用有超时的方式做一次和驱动相同的 DMA 软复位（证明 MII TX/RX 时钟在），失败返回 `NIC_ERR_NO_MII_CLK`(-9)；PTP 设置前同样先有超时地等一次 TSINIT（证明 ENETCLK 在），失败返回 `NIC_ERR_NO_PTP_CLK`(-10)，这样驱动里那几处无超时的忙等只会在时钟已经证明存在之后才执行（各 20 ms，`NIC_CLK_PROBE_US`）。
- RX 地址过滤设为 promiscuous（`MAC_PACKET_FILTER.PR`，读回核对，不对返回 `NIC_ERR_FILTER`(-11)；开关是 `nic_config_t.rx_promisc`，默认 1）：线上每一帧都进 RX 环并被计数，交给调用者的仍只有 EtherType 0x88A4 的完整无错帧，其余按原因计数（`rx_filtered` 等）。驱动默认的过滤器只放行广播和 DA = 地址 0 的单播，组播和发给别的 MAC 的单播在进 DMA 之前就被丢掉，没有任何计数。
- 之后：EMAC MII、单通道、RBSZ = 1536、自有 RX/TX 回调，MDIO CR = 5（CSR/124，125 MHz 时约 1.0 MHz，与 TI 例程相同；驱动默认留下的是 CSR/4 = 31.25 MHz，超过 DP83822 的 25 MHz），PHY 地址 1，网卡 MAC 地址 02:00:00:00:28:38（只影响目的地址过滤），PTP 系统时间（默认粗调，SSINC 10 ns；`ptp_fine_update=1` 可改为细调 SSINC 20 ns + addend 2^31），等 PHY ID（0x2000 / 0xA24x），只通告 100BASE-TX 全双工（ANAR = 0x0101）并重启自协商。
- 每 100 ms 读 PHYSTS；链路变化时按 PHY 结果设 MAC 的 FES/DM，并开 CST（剥除 Type 帧的 FCS）。`nic_link_update()` 先读 BMSR 再读 PHYSTS：DP83822 的 PHYSTS.0 是 BMSR 锁存低 link 位的副本，读 PHYSTS 不清锁存，自协商重启后不读 BMSR 就永远看不到 link（板上发现并修复）。不是 100M 全双工就不发。
- 发送：描述符 memset，flags = SOP|EOP|SA_NO_INS|CRC_PAD_INS（+ TTSE），MAC 补齐到 60 字节并加 FCS；TX 两个槽。接收：每次轮询写 RX 描述符尾指针；RBU 与 AIS 必须一起清；有 TSA 时驱动会吃掉下一个 context 描述符，调用前自己读 RDES3 判 FD/LD/ES/CTXT。`nic_tx_result()` 比较票据里 28 位序号的低 28 位。
- 读时间用秒/ns/秒三读（PTP 读时间跨秒可能回退）。MMC 计数器读清，累加到全局 `g_nic_mmc`。

### 7.2 原始探针（`ecat_cm_probe`）

流程（单上下文、全轮询、不开中断）：

1. `CM_init()`；时基 = IPC 自由计数器（SYSCLK 200 MHz，两核共享）；日志环初始化；检查 CPU1 握手块（§6.2）。不满足就停在 `PROBE_ST_NO_CPU1`。
2. `nic_open()`、等链路、**发送安全门**：ESC 会把任何 EtherCAT 广播帧反射回网络，主站和第一个从站之间不能有非网管交换机。链路起来后先只听 10 s（`PROBE_QUIET_MS`）；这段时间收到任何一帧（含非 EtherCAT 帧、组播、发给别的 MAC 的单播，也含 RX 环满或 MTL/DMA 丢掉的帧）就不自动发送。发送中出现非 EtherCAT 帧，或一个周期内 EtherCAT 帧超过 8 个，立即停发。`g_probe.ctrl.tx_mode`：0 只听，1 自动（默认），2 强制；改完写 `g_probe.ctrl.rearm=1` 重新开始。
3. 每 100 ms 发一帧：DA ff:ff:ff:ff:ff:ff、EtherType 0x88A4、一个 BRD 数据报（cmd 0x07、ADO 0x0000、长度 2），共 30 字节。请求 TTSE 硬件发送时间戳。
4. 收：NIC 层只交 0x88A4 的完整无错帧，探针再按 SA、type=1、cmd=BRD、ADO=0、长度=2、index 匹配。WKC = 处理过该 BRD 的从站数；ADP 和数据（ESC 0x0000/0x0001 = Type/Revision，各从站按位或）也记录。超时 20 ms。
5. 往返时间：软件 RTT、硬件 RTT（TTSE 发送时间戳 -> 轮询看到回帧；TTSE 是否给普通帧打时间戳没有核实，`tx_ts=none`/`tx_ts_missing` 增长就只用软件 RTT），再用 IPC 计数器测一次作交叉检查；每 10 s 比较 PTP 时间和 IPC 计数器的走速（`ptp_vs_ipc_ppm`）。
6. 统计在 `volatile probe_t g_probe`、`g_nic_stats`、`g_nic_mmc`；每秒一行摘要，否则每 5 s 一行。探针默认 `PROBE_TX_MODE=1`（自动发送，受安全门限制）。

### 7.3 内存（探针和 CPU1 镜像，字节；CPU1 为 16 位字）

| 镜像 | 代码/常量 | RAM |
|---|---|---|
| 探针 CM_FLASH | 约 22.5 KB（SECTOR0 16 350、SECTOR1 6 024、SECTOR2 96） | C1 2 048（栈）、C0 690（.TI.ramfunc 370 + .vftable 320）、S3 4 208（.bss 4 112 + .data 96）、E0 15 360 / 16 383（NIC 缓冲：RX 8 x 1536 + TX 2 x 1536）、MSGRAM CM->CPU1 1 328、CPU1->CM 336 |
| `ecat_cpu1` CPU1_FLASH | 约 7 802 字（BEGIN 2、FLASH1 5 740、FLASH3 290、FLASH4 28、FLASH5 1 742） | M1 1 016（栈，满）、LS0 290、MSGRAM CM->CPU 664、CPU->CM 168 |

CPU1_RAM 的 D0/D1 基本已满，CM_RAM 的 S0RAM 默认已 100 %；继续加代码时 RAM 配置会先满。

## 8. SOEM v2.0.1 移植与应用 `cm_slaveinfo`

上游分离、接口契约和升级步骤见 `soem_port/UPSTREAM.md`。`third_party/SOEM` 是钉在 v2.0.1 的子模块，一个字节都不改，patch 数量为 0；移植层在 `soem_port/`（port 名 `f2838x_cm`），目录结构和上游 port 一样。

### 8.1 设计

```
cm_slaveinfo/ecat_app.c (平台无关) --ecx_*--> third_party/SOEM/src (原样)
        |                                    +-osal.h--> soem_port/osal/f2838x_cm/osal.c --> IPC 计数器 (driverlib_cm)
        |                                    +-nicdrv.h-> soem_port/oshw/f2838x_cm/nicdrv.c
        |                                                  +-oshw_mac.h-> oshw_mac_f2838x_emac.c --> nic/nic_cm.c --> EMAC + DP83822 (J4)
cm_slaveinfo/main_cm.c (CM_init、CPU1 握手、日志环、LED2、EMAC 维护)
```

- **时基**：64 位 IPC 计数器（SYSCLK）。`main_cm.c` 用 CPU1 在握手块里写的 `sysclk_hz` 调 `osal_f2838x_cm_set_counter_hz()`；这之前先做 `cm_log_cpu1_check()`（§6.2）。
- **轮询版（默认）是单上下文、全轮询、不开中断**：所有 SOEM 调用都在 `main()` 里，osal 的 mutex 是空操作。周期放进中断的版本见 §11。mutex 误用（在异常/中断上下文里加锁，或对已持有的 mutex 再加锁）会被计数（`osal_f2838x_cm_mutex_misuse()`），后台记一行日志，只计数不阻止。
- **EMAC 胶水**（`soem_port/oshw/f2838x_cm/oshw_mac_f2838x_emac.c`）：
  - `oshw_mac_init()`：调 `nic_open()`；等链路，最多 6 s，必须 100M 全双工；**先听 10 s**（promiscuous）：期间收到任何帧就拒绝发送，`ecx_init` 失败。这只是启发式判断，防不住恰好安静的局域网；运行守卫也拦不住 `ecx_config_init` 开头几毫秒内的那串广播写，真正起作用的只有这个先听窗口和接线。
  - 链路建立后读一次 PHY ANLPAR，记在 `g_oshw_mac_emac.phy_anlpar`（只记录不判断）；运行中收到任何非 EtherCAT 帧立即停止发送（守卫）。
  - TX 两个槽都忙时最多等 500 µs；连续 4 次等不到空槽，或出现 DMA 致命总线错误（`g_nic_stats.dma_fbe`），进入 `OSHW_MAC_ST_DMA_ERROR`（`dma_error` 1 = FBE，2 = TX 卡住），之后每次发送立即失败。没有自动恢复（要重新 `nic_open()` 并重新先听），需要复位 CM。
  - 帧里的源 MAC 是 SOEM 的 `EC_PRIMARY_MAC`（01:01:01:01:01:01），和 Linux 版 SOEM 相同。状态和控制在 `g_oshw_mac_emac`；`force_tx=1` 会跳过两道检查，接在局域网上时绝对不要用。
- **选项和 RAM**：`EC_MAXSLAVE 9`（含虚拟的 0 号从站，即最多 8 个从站）、`EC_MAXGROUP 1`、`EC_MAXBUF 4`、`EC_MBXPOOLSIZE 4`、`EC_MAXIOSEGMENTS 3`、`EC_MAXELIST 16`、`EC_MAXEEPDO 0x40`、`EC_MAXLEN_ADAPTERNAME 16`，其余保持上游默认（见 `soem_port/config/f2838x_cm_options.cmake`）。`EC_MAXIOSEGMENTS` 取 3 是因为有 BlockLRW 从站时一个周期要 nsegments+1 帧，必须 <= `EC_MAXBUF`；3 段最多装 4 438 B，仍大于 4 KB 的 IOmap。每增加一个从站 `EC_MAXSLAVE` +1 约 408 B；`EC_MAXBUF` +1 约 3 KB；`EC_MBXPOOLSIZE` +1 约 1.5 KB。
- **应用流程**（`g_ecat.state`）：
  1. INIT：`ecx_init("emac0")`；
  2. CONFIG：`ecx_config_init`；身份检查（§9.1）；`ecx_config_map_group` 映射到 4 KB 的 IOmap（返回值大于 IOmap 就停下，因为 SOEM 自己不检查越界；`nsegments == 0`，即过程数据放不进 `EC_MAXIOSEGMENTS` 个帧，也停下；每周期需要的帧数超过 `EC_MAXBUF` 也停下）；`ecx_configdc`（`APP_DC=1` 时见 §9.3）；
  3. SAFEOP：`ecx_statecheck(SAFE_OP, ...)`；
  4. LISTED：打印从站列表（名字、Man/ID/Rev、状态和 AL 状态码文本、输出/输入位数、DC、传播延迟、站地址、端口、邮箱），复制进 `g_ecat.slave[1..8]`；
  5. 仅 slaveinfo 模式：`ecx_close` 后结束。完整模式：一次过程数据往返 -> 写 OP -> 最多 10 轮（往返 + statecheck）；
  6. CYCLIC：进入周期循环；`g_ecat.ctrl.stop=1` 时全部写 INIT、statecheck、`ecx_close`。
- **轮询周期**：在固定的时间网格上忙等截止时刻，到点后 `ecx_send_processdata` -> `ecx_receive_processdata`（接收超时默认 500 µs）。统计：WKC 错误、连续错误最大长度、丢帧（wkc<0）、错过的截止时刻（overrun，跳过并计数，不累积漂移）、起点相对截止时刻的迟到量（`lat`，min/avg/max + 对数直方图）、相邻周期间隔与周期的偏差（`per`）、发送+接收耗时（`exec`，近似 RTT）、DC 时间。后台工作（NIC 维护、LED2、每秒一行日志）只在离截止时刻还有 >= 400 µs（`APP_BG_SLACK_US`）时才做。`g_ecat.ctrl.write_outputs=1` 会把一个 16 位计数器写到输出字节 0..1，只能对测试从站用。
- **日志**：通过 MSGRAM 日志环，由 CPU1 从 SCIA 发出。打印从站列表这类突发输出时，`app_log_flush()` 最多等 300 ms，让 CPU1 读走。
- 许可：SOEM 是 GPLv3 或商业许可。只要镜像里链接了 SOEM，对外分发时整个 CM 固件都受此约束。

### 8.2 RAM / flash 用量

`ecat_cm_slaveinfo`（CM_FLASH，-O2；第二轮评审之前的 .map，`map_budget.py` 可以重新生成）：

| 区域 | 用量 / 容量（字节） | 内容 |
|---|---|---|
| SxRAM（S0–S3 合并） | 39 452 / 63 480 | `.bss` 39 228：SOEM 上下文 `s_ctx` 31 816、IOmap 4 096、`g_ecat`、driverlib `Ethernet_device_struct` 612 + 描述符 512、NIC 包描述符等 |
| E0RAM | 15 360 / 16 383 | EMAC DMA 缓冲：RX 8 x 1536 + TX 2 x 1536（NIC 只有 2 个 TX 槽） |
| C1RAM | 4 096 / 8 191 | 栈 |
| C0RAM | 690 / 8 191 | `.TI.ramfunc` 370 + `.vftable` 320 |
| flash | `.text` 52 044、`.const` 20 876 | 合计约 73 KB / 512 KB |

按模块（代码 / 只读 / 读写，字节）：SOEM 上游 22 749 / 20 474（`ec_print` 的字符串表）/ 144；port 2 874 / 6 / 212；应用 5 155 / 0 / 36 688；NIC + 日志 4 194 / 0 / 17 651；C2000Ware 9 458 / 136 / 2 624；TI RTS 8 295 / 257 / 4。上游的 `ec_eoe`、`ec_foe` 代码一个字节都没进来；`ec_soe` 进来 898 B（`ecx_config_init` 会对 SoE 从站调 `ecx_readIDNmap`）。

之后加功能的镜像（第二轮评审后的构建，之后的改动没有重新统计）`.text` / `.bss`（字节）：`ecat_cm_slaveinfo` 56 384 / 40 268，`ecat_cm_slaveinfo_only` 50 308 / 40 236，`ecat_cm_master` 61 392 / 40 576，`ecat_cm_pd` 60 236 / 41 532，`ecat_cm_isr` 66 312 / 42 576（SECTOR4 满，776 B 溢出到 SECTOR5，`cm_soem_flash.cmd` 允许），`ecat_cm_isr_dc` 71 292 / 42 880（溢出 5 756 B）。

### 8.3 与上游 Linux SOEM 的帧对比（Linux 上做过）

port 的 nicdrv 与上游 linux nicdrv 对同一个模拟从站发出的请求帧，在合并时序相关的重复轮询之后逐个相同（slaveinfo 的 342 个不同请求帧）。原始序列有时逐帧相同；不同时只差在 EEPROM busy / AL 状态的轮询次数，因为 port 是忙等轮询、上游每次 `ppoll` 50 µs。CM 镜像发出的帧和用同一组选项构建的 Linux SOEM 发出的应当逐字节相同，唯一的区别是 CM 的 EMAC 会把短帧补到 60 字节并加 FCS。数据报的 index 字节就是 SOEM 的缓冲下标：`EC_MAXBUF` 为 4 时是 1、2、3、0。

### 8.4 每秒的统计行

```
cyc N wkc 3/3 err E noframe 0 overrun 0 lat a..b ns exec c..d ns per e..f ns
```

`cyc` 是周期数，`wkc` 是本周期的实际 / 期望 WKC，`err` WKC 错误总数，`noframe` 丢帧，`overrun` 错过的截止时刻，`lat` 周期起点迟到量，`exec` 发送+接收耗时，`per` 相邻周期间隔与周期的偏差（有 DC 时包含 PI 的校正；启动时的一步对齐会让它出现一次几百 µs 的值）。其余行见 §9 和 §11。

## 9. 应用功能：身份检查、回显检查、DC、状态检查与恢复

`ecat_app.c` 的三项功能都是编译选项。默认镜像（`ecat_cm_slaveinfo`、`_only`）里身份检查只警告，回显检查和 DC 关闭：

| 选项（`ecat_app.h`） | `ecat_cm_slaveinfo`、`_only`（默认值） | `ecat_cm_pd`、`ecat_cm_isr` | `ecat_cm_master`、`ecat_cm_isr_dc` |
|---|---|---|---|
| `APP_ID_POLICY` | 1 = 只警告 | 1 | 2 = 不符就拒绝 OP |
| `APP_ECHO_CHECK`（`g_ecat.ctrl.echo_check` 的初值） | 0 = 关（回显从站照样识别并打印一行；调试器写 1 可在运行中打开） | 1 | 1 |
| `APP_DC` | 0 = 只调 `ecx_configdc` | 0 | 1 |

### 9.1 从站数量/身份检查

- 时机：`ecx_config_init()` 之后、映射之前（只用 SOEM 已读出的 SII：`eep_man/eep_id/eep_rev/name`）。
- 期望表 `APP_ID_TABLE`：`{vendor, product, revision, name}` 的列表，第 n 项对应 SOEM 第 n 个从站（自增地址顺序 = 接线顺序）。`APP_ID_ANY`（0xFFFFFFFF）表示该字段不查；name 为 0 或 "" 不查，否则要求完全相同。默认表 = 测试链：站 1 `0x59D / 0x10003201 rev 1`（F28P65，TI SII），站 2 `0x59D / 0x10003201 rev 0x100`（28388，`C2K_ESC_TEST`）。`APP_ID_COUNT`：期望的从站数，-1 = 表的项数（默认），0 = 不查数量；多出的从站标 `extra`，少的报 `MISSING`。
- 策略：0 关；1 只写日志和 `g_ecat`；2 拒绝 OP：照常映射（为了打印过程数据，映射时 `manualstatechange = 1`，不请求 SAFE-OP），从站留在 PRE-OP，打印从站列表，然后全部写回 INIT、关网卡，`ecat_app_run()` 返回 `APP_ERR_IDENTITY`(-6)，`g_ecat.state = 9`。`APP_DC=1` 时检查失败会跳过 DC 设置。仅 slaveinfo 的镜像只报告。
- 结果：`g_ecat.id_*`，每个从站 `g_ecat.slave[n].idres`（bit0 已比较，bit1 vendor，bit2 product，bit3 revision，bit4 name，bit5 extra）。日志：期望表里有对应项的从站不符时两行（找到的、期望的）；数量不对、缺少的从站（`MISSING`）、超出期望表的多余从站（`extra`）各一行；最后一行汇总，例如 `identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok`。
- 用 `-D` 改表的例子：`-D "APP_ID_TABLE={0x59D,0x10003201,APP_ID_ANY,0},{APP_ID_ANY,APP_ID_ANY,APP_ID_ANY,\"C2K_ESC_TEST\"}"`。

### 9.2 过程数据回显检查

- 适用的从站：过程数据正好是 `APP_ECHO_OBITS` 输出 / `APP_ECHO_IBITS` 输入（默认 32/32，字节对齐），名字以 `APP_ECHO_NAME` 开头（默认 `"C2K_ESC_TEST"`；"" = 任何 32/32 位的从站，只能用于测试从站）。最多 4 个，`g_ecat.echo[]`。
- 每个周期发送前：输出字 `APP_ECHO_OUT_WORD`(0) = 本周期号低 16 位，`APP_ECHO_OUT_INV_WORD`(1) = 它的反码（-1 = 不写）。
- 接收后（只在 WKC 等于期望值、并且上一次状态检查确认所有从站都在 OP 的周期评估，否则计 `skipped` / `notop`；确认 OP 后从预热重新开始）：
  - 计数器字 `APP_ECHO_IN_CNT_WORD`(0)：和上一个有效周期比，+1..`APP_ECHO_CNT_MAX_STEP`(4) 计 `cnt_adv`，没变计 `cnt_same`，连续 `APP_ECHO_STALL_CYCLES`(3) 个有效周期没变计一次 `counter_stalls`，跳得更多或倒退计 `counter_jumps`。两个有效周期之间隔了 K 个没评估的周期时，允许的步长是 (K+1) x `APP_ECHO_CNT_MAX_STEP`。
  - 回显字 `APP_ECHO_IN_ECHO_WORD`(1)：写出去的是周期号，所以 `lag = (本周期写的值 - 回显值) mod 2^16` 直接就是“几个周期以前写的”。1..`APP_ECHO_MAX_LAG`(8) 计 `ok` 并记进 `lag_hist[lag]`；更老（到 `APP_ECHO_STALE_MAX` = 1000）计 `stale`；lag 0 或根本没写过的值计 `mismatch`。打开检查后的前 `APP_ECHO_WARMUP`(200) 个周期里、第一次 `ok` 之前的计 `warmup`（不算错）。检查暂停后再打开（调试器改 `g_ecat.ctrl.echo_check`、CPU1 拿走过输出、从站被重新确认 OP）时 `echo_restart()` 让它重新预热。
- 日志每秒每个回显从站一行（计数都是累计值）：`echo s2: ok 999 stale 0 mism 0 skip 0 warm 1 notop 0 | cnt +999 =0 stall 0 jump 0 run 0 | lag 1:999`（`run` = 最长的“计数器不变”连续周期数）。
- 测试从站（CPU1 的回显，§12）的字布局：SM1 = {CPU1 计数器, SM0 字 0, ...}。

### 9.3 DC

顺序（`APP_DC=1`，`ecat_app_run()` 里）：

1. `ecx_config_map_group()` 之前置 `ctx.manualstatechange = 1`，映射完不自动请求 SAFE-OP，之后恢复 0。
2. `ecx_configdc()`（传播延时、偏移）。
3. 读参考时钟（第一个 DC 从站，`slavelist[0].DCnext`）的 0x0008，记录是不是 64 位 DC。PI 用 64 位 `ctx.DCtime` 算相位，假定参考时钟是 64 位。32 位参考时钟每 2^32 ns（约 4.29 s）回绕一次，这不是周期的整数倍，所以 PI 看到的相位每次回绕都会跳（1 ms 周期时约 32.7 µs，按计算）。代码只在日志里写 `32-bit DC - WARNING: the PI assumes a 64-bit reference clock`，不拒绝、也不关 PI；出现这条警告时 PI 的结果（帧相位、`dc_locked`）不可信。没有用 32 位参考时钟测过。
4. 复位时间控制环：每个 DC 从站的 0x0930 读出来原值写回。
5. 静态漂移补偿：`APP_DC_STATIC_FRAMES`（15000）个单独的 FRMW，读参考时钟的 0x0910（8 字节）并写给其它 DC 从站（ESC 数据手册 sec. I 9.1.3.3 / 9.1.3.6，“e.g. 15,000”）。SOEM v2.0.1 自带的 samples 里没有这一步（只有主站 PI），这里依据的是数据手册。之后读一次每个非参考 DC 从站的 0x092C 写进日志。
6. SYNC0：对 `APP_DC_SYNC0_MASK` 里的 DC 从站调 `ecx_dcsync0(slave, TRUE, 周期, APP_DC_SYNC0_SHIFT_NS)`，第一个脉冲大约在 100 ms 之后。然后读回 0x0981、0x09A0、0x0990、0x0910，0x0981 = 0x03 且周期一致才算激活（`g_ecat.dc_sync0_mask`、`slave[n].dcsync0`），日志 `DC: SYNC0 slave N: 0x0981=0x03 cycle 1000000 ns shift 0 ns, start - now ~100000 us`，没激活会写 `(NOT ACTIVE)`。
7. 广播写 SAFE-OP，之后和以前一样 statecheck、列表、请求 OP、进周期。
8. 停止时先对激活过的从站 `ecx_dcsync0(..., FALSE, 0, 0)` 关 SYNC0，再写 INIT。

周期里的主站 PI（`dc_pi()`，仿 SOEM `samples/ec_sample` 的 `ec_sync()`，整数增益，CM 没有 FPU）：

- 误差 = 过程数据帧经过参考时钟时的 DC 时间（`ctx.DCtime`，SOEM 每帧带的 FRMW）减去目标相位 `g_ecat.ctrl.dc_offset_ns`（默认 = (`APP_DC_SYNC0_SHIFT_NS` + 半个周期) mod 周期，即帧在两个 SYNC0 正中间经过；调试器可以改），对周期取模并折到 +-周期/2。> 0 表示帧晚了。
- 校正下一个周期的起点：`next += period + toff`，`toff = -err/APP_DC_KP_DIV(100) + iterm`，`iterm = 积分/APP_DC_KI_DIV(50000)`，`|toff| <= APP_DC_TOFF_MAX_NS`(20 µs)。稳态下 `iterm`（ns/周期）就是主站时钟和参考时钟的频率差：+1 ns/ms = 主站快 1 ppm。
- 样本过滤：无帧（`EC_NOFRAME`，`dc_skipped`）；这一周期 send+receive 超过 `APP_DC_EXEC_MAX_US`（`dc_slow`；默认 max(周期/4, 100 µs)）；一致性门：相邻两个样本之间 DC 时间的增量必须和主站发送时刻的增量相差不超过 `APP_DC_JUMP_NS`（20 µs，`dc_jumps`），挡住“接收队列里已经在等的旧回帧”；周期起点迟到超过 `APP_DC_LATE_MAX_US`（20 µs，`dc_late`）。没有可用样本的周期里 PI 保持当前速率（§14.4）。
- 大误差：|误差| > `APP_DC_COARSE_NS`(100 µs) 时只用 P（误差截到 +-100 µs，不积分）；连续 `APP_DC_COARSE_CYCLES`(20) 个这样的样本、且它们之间的离散 <= 50 µs，才一步把周期起点挪过去（`dc_coarse_steps`；离散太大不挪，`dc_coarse_rejected`）。正常只在启动时（初始相位随机）或参考时钟真的跳变后发生一次。
- 锁定：|误差| <= `APP_DC_LOCK_NS`(5 µs) 连续 `APP_DC_LOCK_CYCLES`(1000) 个样本 -> `dc_locked = 1`。
- 失锁（迟滞）：锁定之后，一个样本 |误差| > `APP_DC_UNLOCK_NS`（默认 2 x `APP_DC_LOCK_NS` = 10 µs），或连续 `APP_DC_UNLOCK_CYCLES`(10) 个样本 > `APP_DC_LOCK_NS`，才清 `dc_locked`（计 `dc_lock_losses`）；其余超过 `APP_DC_LOCK_NS` 的样本保持锁定，计 `dc_lock_band`。PI 不用的周期（无帧、slow、jump、late，见 §14.4）不参与，也不打断连续计数。`APP_DC_UNLOCK_NS` 不能大于 `APP_DC_COARSE_NS`（编译时检查）。`ECAT_PD_IF_DC_LOCKED`（传给 CPU1）就是这个标志。启动时的 `dc: PI on` 行写出规则：`lock <= 5000 ns x 1000, unlock > 10000 ns or > 5000 ns x 10`。
- 每秒一行：`dc: err min/avg/max ns (of n) toff a..b ns iterm N ns coarse C (rej R) lock L (lost K) skip S slow W jump J band B`（`band` = 锁定期间被迟滞容忍的样本累计数）；窗口值也在 `g_ecat.dc_sec_*`。
- 0x092C（System Time Difference）：在周期循环的空闲时间里（轮询版离截止时刻 >= 400 µs，中断版在主循环里），每 `APP_DC_DIFF_MS`(10 ms) 用一次 FPRD 读一个非参考 DC 从站（轮流），超时 `APP_DC_DIFF_TIMEOUT_US`(300 µs)。符号按数据手册（sec. II 表 103）换成有符号数：> 0 = 本地系统时间副本超前于收到的系统时间。每个从站 `g_ecat.slave[n].dcdiff_*`；每秒一行 `dc diff sN: min/avg/max ns (of n) fail F`。
- 每个周期的开销：一次 64 位取模、一次 64 位除法和几个比较，在接收之后做，不影响本周期的发送时刻。

### 9.4 状态检查与恢复（`check_state()`）

WKC 不对（或中断版要求）时运行，沿用 SOEM `simple_ng` / `ec_sample` 的逻辑，并按下面几点加固。它是**阻塞**的，可能要几百 ms 到几 s：轮询版里周期停止、计入 overrun；中断版里由主循环做，周期照常。

- ACK SAFE-OP+ERR、SAFE-OP -> OP、重配置、恢复丢失的从站。丢失的从站分支是单独的 `if (s->islost)`，不是不在 OP 分支的 `else`（与 `ec_sample` 一致）：丢失的从站一定不在 OP，写成 `else` 时断电重启的从站永远不会被恢复（板上发现并修复，§14.2）。
- 从站断电重启后站地址丢失：先 `ecx_recover_slave`（只在该位置的地址确实不对时才写；先读一次，日志区分 `recovered at position N, station address 0x.... restored` 和 `answers again ... unchanged`），再 `ecx_reconfig_slave`；DC 设置的恢复见 §14.3。
- 破坏性的重配置（`ecx_reconfig_slave()` 第一步写 INIT）只对合法的 AL 状态（`(st & 0xFFC0) == 0`，低 4 位是 1/2/3/4/8）、并且连续两次检查看到同一状态时才做，否则计 `recover_deferred`，日志 `state check: slave N AL status 0x....: reconfigure only if the next check sees it again`。原因：一次 AL 状态读可能是按下标配上的旧应答。
- `check_state()` 结束时置 `docheckstate` 为“这次检查有从站不在 OP”（发现时立即置真）；回显检查和 CPU1 接口据此只在确认全部 OP 的周期评估（SAFE-OP 下输出 SM 是开的、WKC 完整，但从站不应用输出）。
- 计数器：`slaves_lost`、`addr_restores`、`recoveries`、`recover_deferred`、`dc_restored`、`dc_held`、`dc_late`；结束时 `summary:` 行：`summary: state checks N recoveries N deferred N | echo not-OP N | dc recovered N | port: replies not matching their request N`。
- 状态检查循环按 `EC_MAXSLAVE` 限界。

## 10. CPU1 <-> CM 过程数据接口（`APP_PD=1`）

目的：CPU1 上的控制环直接使用 CM 主站的过程数据。CM 每个周期把 CPU1 最新的输出映像放进帧里，把收到的输入映像交给 CPU1，CPU1 知道每个从站的数据在映像里的位置。

### 10.1 文件

| 文件 | 核 | 作用 |
|---|---|---|
| `common/ecat_pd_ipc.h` | 两核 | 两个共享块的布局、地址、常量、seqlock 协议、内存屏障宏 |
| `cm_slaveinfo/ecat_pd_cm.c/.h` | CM | 布局导出、每周期的输出拷贝 / 输入发布、输出所有权和丢失策略、统计 `g_pd`、日志。与平台无关 |
| `cm_slaveinfo/ecat_app.c` | CM | `APP_PD=1` 时的调用点：`pd_cm_init`、`pd_setup`->`pd_cm_layout`、`pd_cm_outputs`（发送前：轮询版在截止时刻后，中断版在中断入口、等待截止时刻之前）、`pd_cm_mark_send`、`pd_cm_inputs`（接收后）、`pd_cm_stop`、每秒一行 `pd:` |
| `cpu1/ecat_pd_cpu1.c/.h` | CPU1 | 控制环 API（§10.5） |
| `cpu1/ecat_pd_demo.c/.h` | CPU1 | 演示控制环（§10.6） |
| `link/cm_pd_sections.cmd`、`link/cpu1_pd_sections.cmd` | 各自 | 把两个块绑定到固定地址（§10.2），只在 PD target 里使用 |

配对：CPU1 `ecat_cpu1_esc_pd` + CM `ecat_cm_pd`（轮询周期）或 `ecat_cm_isr`（中断周期）。`ecat_cm_pd` 在 CPU1 不驱动输出时的行为就是打开了回显检查的 `ecat_cm_slaveinfo`，另加每秒一行 `pd:`。

### 10.2 共享内存：位置、大小

每个核只能写自己方向的 MSGRAM，所以只有两个块，各由一个核写：

| 对象 | 写者 | CM 地址 | CPU1 地址（16 位字） | 大小 |
|---|---|---|---|---|
| `ecat_c1_to_cm` | CPU1 | 0x20080000 | 0x039000 | 64 B |
| `ecat_pd_c1` | CPU1 | 0x20080400 | 0x039200 | 928 B（CPU1TOCMMSGRAM0 的第二个 KB） |
| `ecat_cm_log` | CM | 0x20082000 | 0x038000 | 1056 B |
| `ecat_pd_cm` | CM | 0x20082800 | 0x038400 | 1424 B（CMTOCPU1MSGRAM1） |

CPU1TOCMMSGRAM1（0x20080800）不能用：CM 的 boot ROM 在 IPC-copy 启动时从这里读，所以 `ecat_pd_c1` 放在 MSGRAM0 的后 1 KB（头文件里有静态断言保证不超过 1 KB）；boot ROM 只用 IPC 标志 0 和寄存器，不用 CMTOCPU1MSGRAM1。`build.py` 在两边的 .map 里核对这四个地址。两个块都是 NOINIT：内容在复位后保留，有效性靠块里的字段（magic、`layout_gen`、序号）。

块的内容（全部是 32 位字，两核字节偏移相同）：

- `ecat_pd_cm`（CM 写）：64 B 头（magic、version、`layout_gen`、`state`、`slavecount`、`obytes`、`ibytes`、`cycle_ns`、`expected_wkc`、`ticks_per_us`、`in_seq`、`owner`、`out_seq_used`、`policy`、`timeout_us`、`heartbeat`）+ 从站表 8 x 56 B + 输入映像 3 x 304 B。
- `ecat_pd_c1`（CPU1 写）：64 B 头（magic、version、`ctrl`、`layout_ack`、`out_seq`、`heartbeat`、`in_seq_read`、`period_ns`）+ 输出映像 3 x 288 B。
- 输入缓冲头：`seq_begin`、`cycle`（主站周期号）、`wkc`、`flags`、`out_seq`（这一帧带的是 CPU1 的哪个输出映像）、`t_send`（帧发出前的 IPC 计数器；中断版在等待截止时刻之后、发送之前打）、`t_pub`、DC 时间、`seq_end`，然后 256 B 数据。`flags`：`VALID`（WKC 等于期望值）、`NOFRAME`、`OUT_CPU1`（这一帧带的是 CPU1 的输出）、`CHECK`（上一次状态检查看到有从站不在 OP）、`DC_LOCKED`、`OP`（`ECAT_PD_IF_OP`：上一次状态检查确认所有从站都在 OP，这一帧的输出确实被应用了；SAFE-OP 下 `VALID` 照样置位）。
- 输出缓冲头：`seq_begin`、`tick`、`in_seq`（根据哪个输入映像算出来的）、`nbytes`、`t_write`、`layout`（为哪个 `layout_gen` 构造的）、`seq_end`，然后 256 B 数据。

预算：`ECAT_PD_MAX_BYTES` = 每个方向 256 B。映像更大时 `state = ECAT_PD_ST_TOO_BIG`，接口关闭，主站照常运行。256 + 256 B 一定在一个 LRW 帧里，所以一个输入映像里所有从站的数据来自同一帧。

从站表（项 n-1 = SOEM 从站 n，最多 8 项）：`out_off`/`out_bits`、`in_off`/`in_bits`（字节偏移，相对于本映像；没有数据时 `0xFFFFFFFF`）、`bitpos`（bit 0–2 = 输出起始位 Ostartbit，bit 8–10 = 输入起始位 Istartbit；用于不足 8 位、不按字节对齐的位打包小从站：它的数据从 `out_off`/`in_off` 字节的这一位开始；按字节对齐的从站两者都是 0）、AL 状态、vendor/product/revision、站地址、名字前 16 个字符。偏移取自 SOEM 的映射：非重叠映射里输出从 IOmap 开始、输入从 IOmap + Obytes 开始，`out_off = slave->outputs - grp->outputs`。测试链里：从站 1 无过程数据，从站 2 `out 0 / 32 bit`、`in 0 / 32 bit`，`obytes = ibytes = 4`。

### 10.3 一致性协议和保证

每个映像缓冲是一个 seqlock，两个序号字，三缓冲：

- 写者（只有一个核）：`seq_begin = s` -> 屏障 -> 头和数据 -> 屏障 -> `seq_end = s` -> 屏障 -> 块头里的 `in_seq` / `out_seq = s`。缓冲下标 = `s % 3`，序号从 1 开始，回绕时跳过 0。
- 读者：`s` = 块头序号 -> `e = buf.seq_end` -> 屏障 -> 拷贝头和数据 -> 屏障 -> `b = buf.seq_begin`，只有 `e == b == s` 才用这份拷贝，否则重试（CM 最多 `APP_PD_READ_TRIES` = 3 次，CPU1 最多 `ECAT_PD_CPU1_TRIES` = 3 次），重试不成功就保留上一份（CPU1 返回 `ECAT_PD_RD_BUSY`，CM 计 `out_torn`）。
- 布局：CM 先写 `layout_gen = 0`，再写表，最后写新的 `layout_gen`（每次映射、每次 CM 启动都不同，取自 IPC 计数器，奇数）；CPU1 拷贝前后各读一次，相同且非 0 才接受，然后写 `layout_ack`。CPU1 的每个输出映像都带着它所依据的 `layout_gen`，CM 只用和当前布局相同的映像（`out_layout_mismatch`）。
- 屏障：CM 用 `_dmb()`（CM 的 SRAM/MSGRAM 没有数据缓存）；C28x 不需要（访问都是 volatile，按程序顺序，没有缓存）。共享字段都是 32 位（`MOVL`，偶地址对齐）；映像在 CPU1 本地按 16 位字保存（字节 k = 字 k/2 的低/高字节，与 EtherCAT 线上一致）。

保证：

1. 每个方向的映像要么整个用上，要么完全不用；读到一半被覆盖的拷贝不会交给应用或放进帧。
2. CPU1 一个 tick 内看到的所有输入来自同一个主站周期（同一帧），带周期号、WKC 和 `VALID` 标志。`VALID = 0` 时数据不可信；`NOFRAME` 时是上一次的数据。
3. 一帧里所有从站的输出来自 CPU1 的同一个 tick。
4. 不保证：从站之间在同一时刻生效（要 DC SYNC0）；从站自己的一致性（由三缓冲 SM 负责）。
5. 重启：CM 重启时 `pd_cm_init()` 先撤回布局，CPU1 下一个 tick 得到 `ECAT_PD_RD_NONE`、停止发布，新布局出来后重新接受；按旧布局构造的映像会被 CM 拒绝。CPU1 重启时序号从一个与运行相关的值开始，CM 不会把新映像误认为旧的。块是 NOINIT 的，所以 CM 只有在 CPU1 的 `heartbeat` 或 `out_seq` 在 `APP_PD_TIMEOUT_US` 内动过时才认为它已挂接（残留的块不算，`g_pd.c1_stale`）。

### 10.4 CM 侧：每个周期做什么，谁拥有输出

```
截止时刻（轮询版）/ 中断入口（中断版，等待之前，§11.2） -> pd_cm_outputs(): 读 CPU1 最新的一致映像；决定本帧输出归谁；归 CPU1/hold 时把 CM 保存的映像拷进 IOmap，归 zero 时清 0（每个周期都写）
         -> （只有归 app 时）回显图案 / write_outputs
         -> （中断版：忙等到截止时刻）
         -> pd_cm_mark_send()（t_send、输出年龄）-> ecx_send_processdata -> ecx_receive_processdata
         -> pd_cm_inputs(): IOmap 输入 + 周期号、WKC、标志、时间戳 -> 下一个输入缓冲 -> IPC 标志 4
```

CM 保存最后接受的映像并每周期重写进 IOmap：SOEM 每帧把返回的 LRW 段整段拷回输出区，IOmap 里不会保留 CPU1 的映像。输出所有权（每帧，`g_pd.owner`）：

| owner | 条件 | 帧里的输出 |
|---|---|---|
| `cpu1` | CPU1 已挂接（magic、`ECAT_PD_C1C_OUTPUTS`、心跳或 `out_seq` 在 `APP_PD_TIMEOUT_US` 内动过），并且在 `APP_PD_TIMEOUT_US`（默认 10 ms）之内送来过一个按当前布局构造的完整映像 | CPU1 最新的映像；没有新映像的周期重复上一个（`reuse`）；一个周期内来了多个只用最新的（`skip`）。应用自己的输出关闭 |
| `app` | CPU1 从来没拥有过输出 | 和没有这个接口时完全一样（`ecat_cm_pd` 里是回显检查的图案） |
| 丢失后按 `APP_PD_LOSS_POLICY` | CPU1 拥有过，之后超时、detach 或关掉了 `OUTPUTS` | `2` app（默认）：输出先清 0，然后应用自己的图案恢复（回显检查从预热重新开始）；`1` zero：全部输出保持 0；`0` hold：保持 CPU1 最后一个映像 |

CPU1 关掉输出或 detach 之后，要重新拿回输出必须先送一个新映像；新布局（重新映射）时所有权回到 `app`。选项（`ecat_pd_cm.h`）：`APP_PD`、`APP_PD_LOSS_POLICY`（也是运行时的 `g_pd.policy`）、`APP_PD_TIMEOUT_US`、`APP_PD_NOTIFY`（1 = 每个输入映像之后设 CM->CPU1 IPC 标志 4，`ECAT_PD_IPC_FLAG`；CPU1 侧是 `INT_CMTOCPUXIPC4`）、`APP_PD_READ_TRIES`。统计 `g_pd`：`owner_changes/takeovers/losses`、`out_new/out_reused/out_skipped/out_retries/out_torn/out_layout_mismatch/out_short`、`out_age_*`、`out_exec_max/in_exec_max`、`in_pub`、`notify_busy`、`c1_lag_max`、`c1_stale`。每秒一行：`pd: owner cpu1 (chg 1 lost 0) c1 attached | out new 1000 reuse 0 skip 0 torn 0 | age a/b/c us (cpu1 write -> send) | in pub N c1 behind max 1 notify-busy n | lay-mism 0 | cost o/i ns`。CPU1 不配合（不是 PD 镜像）时 `pd:` 行显示 `c1 absent`，`notify-busy` 每周期加 1（无害）。

### 10.5 CPU1 侧 API（`cpu1/ecat_pd_cpu1.h`）

这是**主站的应用侧**。在这块测试卡上 CPU1 同时也是从站 2 的 PDI 侧（`cpu1_esc/esc_cpu1.c`），两者在代码上完全分开：这个模块和演示只访问两个 MSGRAM 块、IPC 计数器和 IPC 标志，从不访问 ESC 寄存器。

```c
ecat_pd_cpu1_init(1000000UL);                 /* 一次：挂接（输出关闭）              */
/* 每个控制周期（一个上下文，不可重入，例如定时器中断）： */
r = ecat_pd_cpu1_begin();                     /* 心跳、布局、拷贝最新的一致输入映像   */
if (r >= ECAT_PD_RD_SAME) {                   /* 有布局 */
    const ecat_pd_layout_t *lay = ecat_pd_cpu1_layout();
    n = ecat_pd_cpu1_find_slave("C2K_ESC_TEST", 32, 32);       /* 0 = 没找到；或者直接用从站号 */
    if (n != 0U) {
        if (ecat_pd_cpu1_in_valid() && ecat_pd_cpu1_in_age_us() < 2000U)
            x = ecat_pd_cpu1_in_u16(lay->slave[n - 1].in_off + 0);
        ecat_pd_cpu1_out_u16(lay->slave[n - 1].out_off + 0, y);   /* 写本地输出映像 */
        ecat_pd_cpu1_enable_outputs(1);       /* 找到从站后 CPU1 才驱动输出          */
    } else {
        ecat_pd_cpu1_enable_outputs(0);
    }
}
ecat_pd_cpu1_end();                           /* 整个输出映像一次发布               */
```

- `begin()` 返回 `ECAT_PD_RD_NEW`（新映像）、`SAME`（没有新映像）、`NONE`（没有布局：CM 还没进周期、已停止、映像太大）、`BUSY`（3 次都没拿到一致拷贝，保留旧的）。
- 新鲜度：`ecat_pd_cpu1_in_info()`（周期号、WKC、标志、`out_seq`、跳过的映像数 `missed`、时间戳）、`ecat_pd_cpu1_in_valid()`（WKC 对）、`ecat_pd_cpu1_outputs_applied()`（WKC 对并且所有从站已确认在 OP，即 `ECAT_PD_IF_OP`；只有它能说明这一帧的输出被从站应用了）、`ecat_pd_cpu1_in_age_us()`。CM 停了以后 `begin()` 一直返回 `SAME`（`in_age_us` 增长）或 `NONE`，由应用决定故障反应。
- 访问函数 `in_u8/u16/u32`、`out_u8/u16/u32`、`out_get_u16` 的参数是映像里的字节偏移（任意字节偏移都可以）；`in_bit/out_bit` 的参数是位号 = 8 × 字节偏移 + 位（位打包从站的第 k 位：`in_bit(8 × in_off + Istartbit + k)`，输出同理用 `out_off` 和 Ostartbit）。越界的访问被忽略并计入 `g_pd_cpu1.bad_offset`。统计 `g_pd_cpu1`：`rd_new/rd_same/rd_none/rd_busy/retries/missed/layouts/layout_drops/published/not_published/bad_offset`。
- CPU1 上读 IPC 计数器用 `__disable_interrupts()` 保护（读 COUNTERL 会锁存 COUNTERH）。

### 10.6 演示（`ecat_cpu1_esc_pd`）

- 触发：默认 CPU timer 0（周期 1 ms，和主站周期不同步）；`ECAT_PD_DEMO_TRIGGER=1` 时每个输入映像一次（`INT_CMTOCPUXIPC4`），和主站同步。
- 每个 tick：`begin()`；按名字前缀 `ECAT_PD_DEMO_NAME`（默认 `"C2K_ESC_TEST"`）+ 32/32 bit 找演示从站；输出字 0 = tick 号低 16 位，字 1 = 它的反码；找到从站后才打开 CPU1 的输出；`end()`。
- 检查和测量（IPC 计数器，两核同一时基）：`pub->read`、`send->read`、`frame lag`（发布一个输出映像 -> 读到带着它的那一帧的输入映像，单位 tick）、`echo lag`（写出 tick 号 -> 从从站输入字 1 读回，包括从站自己的 PDI 循环）、从站计数器是否前进。回显只在带 `OUT_CPU1` 和 `OP` 的帧上评估；不带 `OUT_CPU1` 的帧让检查重新预热（`foreign`），WKC 对但没有 `OP` 的帧也重新预热（`notop`）。
- `ECAT_PD_DEMO_PAUSE_AT=N`：从第 N 个 tick 起 `ECAT_PD_DEMO_PAUSE_TICKS`（300）个 tick 什么都不做（不读、不发布、没有心跳），模拟挂死的控制环，用来在板上测试主站的丢失处理。ESC 的 PDI 侧照常运行。
- 日志：每秒两行，和 CM 的日志共用 SCI，只在行边界切换，不阻塞：`C1: pd tick N slave 2 | in new a same b miss c busy d inval e c1-frames f | pub->read x..y send->read x..y us exec z us | frame lag 1:a 2:b`；`C1: pd echo s2 ok a stale b mism c warm d foreign e notop f | lag 2:a 3:b | cnt +a =b jump c run d`。CM 还没进周期时：`C1: pd tick N: no master layout yet (CM not cyclic)`。统计在 `g_pd_demo`。

### 10.7 延迟

T = 主站周期，`exec` = 发送 + 接收（板上 37–51 µs，视周期和配置），`c_o`、`c_i` = `pd_cm_outputs` / `pd_cm_inputs` 的耗时（板上 `cost o/i` 约 8 / 5 µs）。

| 路径 | CPU1 用定时器（默认，异步） | CPU1 由 IPC 标志触发（同步） |
|---|---|---|
| CPU1 写完输出映像 -> 帧发出（CM 的 `out age`） | 等到下一个主站周期起点：0 ... 1 个周期，再加 `c_o`；取决于两个时钟的相位 | 约 T - (`exec` + `c_i` + 中断延迟 + 控制计算)，恒定 |
| 帧经过从站 -> CPU1 读到输入（`send->read`） | `exec` + `c_i` + 0 ... 1 个周期 | `exec` + `c_i` + 中断延迟 |
| frame lag | 1 或 2 个 tick | 恒为 1 个 tick |

CPU timer 0 和 IPC 计数器都是 SYSCLK。不开 DC 时 CM 的周期网格就是 SYSCLK 的整数倍，两个 1 kHz 同频、相位固定（由启动时刻决定，每次启动不同）；开 DC 时 CM 的周期跟着参考时钟走，相位会慢慢扫过整个周期，每扫过一次出现一对 `reuse` + `skip`。要确定的延迟用同步触发。

## 11. 定时器中断周期（`APP_ISR=1`）

进 OP 之后，过程数据交换由 CM CPU timer 0 的中断驱动；状态检查和恢复、日志、0x092C、邮箱这类会阻塞的工作放在主循环里，不再让周期停下来。另外加了抖动测量：每周期两个 GPIO 测试点和 `g_ecat.isr_*` 里的统计。`APP_ISR=0` 时轮询循环原样编译。

### 11.1 文件、选项

| 文件 | 说明 |
|---|---|
| `cm_slaveinfo/ecat_app.c/.h` | `ecat_app_isr()`（一个周期，中断里调用）、`cyclic_isr()`（主循环）、`g_ecat.isr_*`、日志行 |
| `cm_slaveinfo/ecat_isr_cm.c/.h` | CM 平台部分：CM CPU timer 0 + NVIC、`app_isr_*` 钩子、测试点、`g_isr_cm`、结束时一行 `isr summary:`。只在 `ecat_cm_isr*` 里编译 |
| `soem_port/osal/f2838x_cm/` | port 选项 `OSAL_F2838X_CM_LOCK_BASEPRI`（默认 0 = 空操作 mutex；`ecat_cm_isr*` 用 0x20：SOEM 的 mutex 用 BASEPRI 屏蔽周期中断，另有 `osal_f2838x_cm_irq_lock/unlock()`） |
| `soem_port/oshw/f2838x_cm/oshw_mac_f2838x_emac.c` | 同一选项打开时，`nic_send()`、`nic_recv()`、`nic_service()` 前后屏蔽周期中断 |
| `cm_common/cm_time.c` | `CM_TIME_IRQ_SAFE=1` 时 `cm_ticks()` 在 PRIMASK 下读 IPC 计数器 |
| `common/ecat_ipc.h`、`cpu1/cpu1_main.c` | 标志 `ECAT_C1F_SCOPE_TO_CM`、测试点引脚号 `ECAT_SCOPE_PIN_CYCLE`(27) / `ECAT_SCOPE_PIN_ISR`(9)；`ECAT_CPU1_SCOPE_PINS=1` 时 CPU1 把两个引脚设成输出（先写 0）后交给 CM |

选项（`ecat_app.h`）：`APP_CYCLE_US`（周期，默认 1000）、`APP_ISR`、`APP_ISR_SPIN_US`（20：中断比截止时刻提前多少 µs 触发，然后在时基上等到截止时刻；0 = 中断一来就发）、`APP_ISR_MIN_ARM_NS`（2000）、`APP_ISR_EARLY_NS`（5000）、`APP_ISR_HIST_LOG_S`（10：每 10 s 打印一次直方图）、`APP_ISR_SDO_MS`（0：关；> 0 时主循环每这么多 ms 读一次从站 `APP_ISR_SDO_SLAVE` 的 SDO 0x1000:00，测试选项）、`APP_ISR_SDO_TIMEOUT_US`、`APP_RX_MIN_US`（60）、`APP_ISR_LOG_ROOM`（256）。

### 11.2 设计

**定时器和时间模型。** CM CPU timer 0（`INT_TIMER0` = 64），计数时钟是 CMCLK（125 MHz）。`app_isr_start()` 先让定时器自由跑 2 ms，对着 IPC 计数器量出实际频率（偏离 125 MHz 超过 0.5 % 就用实测值），日志 `cycle interrupt: CPU timer 0 at ... Hz (measured ...)`。时间网格仍然是轮询版的：绝对截止时刻 `next`（osal 时基，ns），DC 的 PI 照旧在 `next += period + toff` 里移动它。每次中断末尾，`app_isr_arm(next - spin)` 用“目标时刻 - 现在”换算成定时器 tick（Q24 乘法），写 PRD 再启动定时器，每次都相对新读的“现在”编程，误差不累积。**中断入口先停定时器再清中断标志**：定时器在重装之后继续计数，中断体加等待超过定时器延迟时会留下第二个提前的中断挂着（板上 125 µs 周期时每个周期计一次 `isr_early`，§14.5）。

**一个周期（`ecat_app_isr()`）：**

```
中断入口 (GPIO9 = 1, 记 te)
  +- 本帧输出：pd_cm_outputs() / 回显图案 / write_outputs
  +- app_isr_spin(next)：在 IPC 计数器原始值上忙等到截止时刻
  +- t0, GPIO27 = 1 -> pd_cm_mark_send() -> ecx_send_processdata -> ecx_receive_processdata(rx_timeout) -> GPIO27 = 0, t1
  +- 统计、pd_cm_inputs()、回显检查、dc_pi()
  +- next += period + toff；赶不上的截止时刻跳过并计 overrun（下一个截止时刻前进 missed*(period + 速率)）；app_isr_arm(next - spin)
  +- 中断统计和直方图；主循环要求时关闭一秒窗口 (GPIO9 = 0)
```

- 先发后收、都在同一个中断里：第 k 帧带的就是第 k 个周期算出的输出，发送时刻只由等待的结束决定，最确定。代价是中断里忙等约 40 µs 的往返。
- 提前 20 µs 进中断再等：中断入口会被推迟（Cortex-M4 的 12 个周期中断延迟、flash 等待、主循环里屏蔽中断的小段）。等待把这些吸收掉，发送时刻只剩等待循环的粒度。代价：每周期约 20 µs 忙等。一个周期的所有输出在等待之前就写好。
- 进 OP 之前（`isr_prepare()`）做慢的启动工作（`cyclic loop` 等日志行、`pd_setup()`、2 ms 定时器校准、`app_log_flush(200)`），进 OP 后立即 arm 中断，再打 `cycle interrupt: on`：避免从站的过程数据 watchdog（默认 100 ms）在进 OP 后超时。
- 接收超时按帧限制：SOEM 对**每一帧**各等一次，一个周期发 k 帧（k = 段数，BlockLRW 时再加 1，至少 1）就最多等 k x `rx_timeout`。k x rx + 提前量 + 100 µs 放不进周期时，rx 取 (周期 - 提前量) / (2k)，日志 `rx timeout limited to N us per frame (...)`，低于 `APP_RX_MIN_US` 时告警；中断里每个周期再按同样的上限截一次（`g_ecat.isr_rx_clamped`）。默认（1 ms、500 µs、k = 1）不受影响。
- `EC_MAXBUF`：主循环的阻塞调用（状态检查、0x092C、邮箱）可能正好有一帧在路上，所以要求 `nsegments + (BlockLRW ? 1 : 0) + 1 <= EC_MAXBUF`，映射后检查，不满足就停。

**主循环（`cyclic_isr()`）**：每 100 ms `app_background()`（NIC 维护、LED2、MMC、mutex 误用检查），中断要求时 `check_state()`，每秒 `cyc` 行和本节的新行，DC 时每 10 ms 读一个 0x092C，`APP_ISR_SDO_MS` 打开时的 SDO 读。每秒的几行日志一行一行地写，只在日志环里至少还有 `APP_ISR_LOG_ROOM` 字节空位时才写下一行（没写的行留到后面；`isr summary` 打印 `log dropped`）。

**互斥：BASEPRI。** 中断的 NVIC 优先级 = 1（F2838x CM 有 3 个优先级位）。port 的 SOEM mutex（`OSAL_F2838X_CM_LOCK_BASEPRI=0x20`）：线程模式加锁时把 BASEPRI 抬到 0x20，对所有 mutex 计嵌套数，最外层解锁时恢复原值；在中断里（ICSR.VECTACTIVE != 0）加锁什么也不做。误用计数：线程模式对已持有的 mutex 再加锁；或在中断里发现 mutex 被持有（说明锁没有屏蔽住中断）；变化时日志 `osal: N mutex misuse(s)`。成立的理由：主循环持锁的时间都很短（下标分配、一次收帧和拷贝、邮箱池/队列操作）；中断从不等主循环；中断在收自己的帧时拿到主循环的应答，就按下标存进去、标 RCVD，主循环加锁前后各查一次 RCVD。SOEM 的 `ecx_outframe()` 不加锁就调 `oshw_mac_send()`，所以 MAC 胶水自己在 `nic_send()` / `nic_recv()` / `nic_service()` 前后屏蔽中断（NIC 层不可重入）；等 TX 空槽和 `nic_link_update()` 的 MDIO 读不屏蔽。BASEPRI 是否足以保护主循环和中断之间的 SOEM 状态，是按这些论证推断的（没有硬件上的并发压力测试以外的证明）。

**共享数据规则。** `g_ecat` 的计数器由中断写、主循环读（32 位字；64 位的 `cycles` 可能读到撕裂值，只用于日志）。一秒窗口（`isr:`、`dc:`、`pd:`）由中断填、也由中断关：主循环把 `s_win_req` 加 1，中断在下一个周期末尾关窗口并回应，主循环最多等 3 个周期加 1 ms（默认 1 ms 周期下为 4 ms），等不到就屏蔽中断后自己关（计 `win_timeouts`）。中断只置 `s_need_check`，`check_state()` 由主循环做。中断里没有任何日志调用。

**IPC 计数器读。** 读 COUNTERL 会锁存 COUNTERH。主循环在两次读之间被中断打断、而中断也读了计数器的话，会拿到旧的低 32 位配新的高 32 位，所以 ISR 镜像用 `CM_TIME_IRQ_SAFE=1`，在 PRIMASK 下读。

**邮箱。** 中断里不调 `ecx_mbxhandler()`：它的 FPRD/FPWR 每次最多等 `EC_TIMEOUTRET` = 2 ms，丢一帧就会占掉两个周期。邮箱在主循环里用阻塞调用做。

**DC。** `dc_pi()` 原样在中断里调用；0x092C 在主循环里读。

**向量表、PRIMASK、栈。** `Interrupt_registerHandler()` 把当前向量表拷到 driverlib 的 `vectorTableRAM`（段 `.vtable`，也在 C0RAM，构建中为 0x1FFFE800），VTOR 指过去；设置完调 `Interrupt_enableInProcessor()`，之前的 PRIMASK 状态记在日志 `PRIMASK was N`。栈（调用图估算，不含间接调用）：主循环最深约 1.7 KB，中断最深约 0.4 KB，加硬件压栈 32 B，约 2.1 KB < 4 KB。

### 11.3 测量：`g_ecat.isr_*` 和日志

定义（ns，除非注明）：`entry` = 中断入口 - 编程的触发时刻（中断延迟 + 主循环屏蔽中断的时间 + `app_isr_arm()` 自身的固定偏移）；`start` = 发送开始 - 截止时刻（等待的残差；ISR 镜像里轮询版的 `lat` 就是它）；`isr` = 中断入口到出口（含等待）；`exec` = send + receive；`per` = 相邻两次发送的间隔 - 周期。直方图：`isr_hist_start[21]`、`isr_hist_entry[21]`（边界 250 ns ... 1 ms，最后一格 >= 1 ms）、`isr_hist_time[128]`（1 µs 一格）。每秒窗口 `isr_sec_*`。其它：`isr_calls`、`isr_early`（比编程时刻早 5 µs 以上进来的中断，正常为 0）、`isr_late`（进中断时已经过了截止时刻）、`isr_checks_req`、`bg_loops`、`win_timeouts`、`sdo_*`。CM 平台部分在 `g_isr_cm`（实测定时器频率、Q24 系数、优先级读回、VTOR、测试点是否交接、编程次数）。

日志（每秒，在 `cyc` 行之后）：

```
isr: entry a..b start c..d isr e..f exec g..h ns per i..j ns load x.yz % (n 1000) | late 0 early 0 checks k bg n
isr hist start (ns): <500:9990 <750:10        （每 10 s，只列非零格）
isr hist entry (ns): <1500:...
isr hist isr (us): 64:... 65:...
```

结束时 CM 再打一行 `isr summary: ...`。

### 11.4 示波器测试点（controlCARD 上的 J2 “FSI Header”）

J2 是 controlCARD 自己的 2 x 5 针、2 mm 间距排针，不需要底板。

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
| 9 | （无连接，标 KEY） | — | 不接 |
| 10 | 3V3 | — | **不要接地** |

- 奇数针一排、偶数针一排，3<->4、7<->8 正好面对面。1 号针在板上的位置没有核实，接线前要目视确认。
- GPIO9/GPIO27 同时经 0 Ω 电阻（R23、R27）接到 HSEC 金手指；卡插在底板上时要确认底板上没有东西驱动这两个引脚。
- 两个都是 3.3 V 推挽 GPIO 输出。CPU1（`ecat_cpu1_esc_scope`）设好方向和初值后用 `GPIO_setControllerCore(..., GPIO_CORE_CM)` 交给 CM，CM 用自己的 GPIO 数据寄存器写。CPU1 不是 scope 版时 CM 的写对引脚没有影响（日志 `scope: ... NOT handed over`）。这两个引脚与 J4 的 MII 引脚、SCIA、LED、PHY 控制、ESC 引脚（GPIO125–168）都不冲突。
- 28388 ESC 的 SYNC0 在 GPIO127，只到 HSEC，而且 28388 的 SII 让它工作在 ack 模式，看不到周期脉冲。

要测什么：A 的周期和周期抖动（以 A 的上升沿触发，看下一个上升沿的分布，≥ 100 MS/s）、A 的高电平宽度（= send + receive）、B 上升沿到 A 上升沿（= 提前量 - `entry` + `start`；输出准备在这段时间之内，有等待时被等待吸收，否则计入 `start`）、B 的宽度（= 中断执行时间）；DC 版里 A 的平均周期跟着参考时钟（F28P65 的晶振）走，和无 DC 时之比 ≈ 1 + `iterm` x 10^-6。**这些示波器测量没有做**（§16）。

## 12. CPU1 的 ESC 初始化与中断驱动的过程数据回显（`cpu1_esc/`）

`esc_cpu1.c` 把 28388 片上 ESC 初始化成测试从站：用 PDI 仿真（`esc_cpu1_init(1)`），让主站能走 INIT -> PREOP -> SAFEOP -> OP，并把输出过程数据回显到输入。SII 镜像是 `hw/sii/f2838x_esc_test.bin`（`hw/sii/make_sii.py` 生成）。引脚表（GPIO125–168）遵循 TI 的 `ethercat_slave_cpu1_hal.c`，归属见 `LICENSES/BSD-3-Clause-TI.txt`。三缓冲 SM1 激活后必须先由 PDI 写一次，否则主站读输入不计 WKC（ESC 手册 sec. I 8.7；初次激活同样适用是推断，板上 WKC 2 -> 3 与之相符）。

### 12.1 触发源（`ESC_CPU1_ECHO_TRIG`，`esc_cpu1.h`）

| 值 | 名字 | 触发 |
|---|---|---|
| 0 | `ESC_CPU1_TRIG_POLL` | `esc_cpu1_poll()` 在约 1 ms 的 CPU1 主循环里轮询，和主站周期不同步 |
| 1 | `ESC_CPU1_TRIG_SM` | SM0 写事件的 PDI 中断（`INT_ECAT`）：每个写输出的主站帧一次。AL Event Mask（0x0204）= 0x0100；需要 SM0 控制字节的 bit 5（“interrupt in AL Event Request”），测试用 SII 里是 0x24 |
| 2（默认） | `ESC_CPU1_TRIG_SYNC0` | 主站在这个从站上跑 SYNC0 时用 SYNC0 中断（`INT_ECATSYNC0`），否则退回 SM0 中断 |

轮询回显的缺点：和主站周期不同步，计数器在约 1.2 % 的周期里不加，回显滞后 1 或 2 个周期。要“每个周期恰好一次”，回显必须由从站这一侧的事件触发。

### 12.2 设计

- **中断接线**：`esc_cpu1_start_irq()` 在 `Interrupt_initModule()`/`Interrupt_initVectorTable()` 和 `esc_cpu1_init()` 之后调用，登记 `INT_ECAT`（PIE 1.12）和 `INT_ECATSYNC0`（PIE 1.11，只在 TRIG_SYNC0），SYNC0 用 `ESCSS_configureSync0Connections()` 接到 PIE，把 0x0204 写成 0x0100，返回实际使用的触发源。
- **SM0 中断的应答**：ISR 里读 SM0 缓冲的第一个字节会清掉 0x0220[8]，ESC 的 IRQ 随之撤销，然后才清 ESCSS 的标志和 PIE 应答（ESC 手册 sec. II 表 92、表 47）。SM0 激活时总是取走缓冲（读第一个和最后一个字节，`esc_sm0_take()`），即使布局不能回显（起始或长度为奇数、长于 64 字节），否则 0x0220[8] 和 PDI IRQ 会一直置位（计入 `g_esc.sm0_skipped`）。
- **SYNC0 的应答**：测试 SII 里 SYNC 脉宽 = 0（“acknowledge mode”：SYNC0 保持有效，直到 PDI 读 0x098E），所以 SYNC0 ISR 先读 0x098E，再清 ESCSS 标志（ESC 手册 sec. II 表 111、113；sec. I 9.2.3.3）。
- **模式切换**（TRIG_SYNC0）：SYNC0 ISR 在第一次进来时自己置 `sync0_live = 1`，并把 0x0204 写成 0（屏蔽 SM0 事件，只让 SYNC0 回显，也避免同一周期回显两次；不等主循环，所以 LRW 已经在循环时再开 SYNC0 也不会有周期得到第二次回显）。主循环只做 live 1 -> 0：`ESC_CPU1_SYNC0_LIVE_MS`（默认 3）个主循环内没有 SYNC0 中断，就在关中断下置 `sync0_live = 0` 并把 0x0204 写回 0x0100，然后这一遍直接返回，让刚解除屏蔽的 SM0 中断先来（这个时间必须大于 SYNC0 周期：默认值适合 <= 约 2 ms 的周期）。每次切换 `mask_changes` 加 1。
- **回退**（TRIG_SM 和 TRIG_SYNC0 的主循环都带；SYNC0 live 时都不做）。每个决定都在关中断下、紧挨着回显之前做；有回显中断挂着（`esc_irq_pending()`）或 `echo_irq` 在这期间变了就跳过，所以 ISR 不会插进来多回显一次：
  1. rescue：SM0 事件挂着（0x0220[8]）、至少 2 个主循环（约 2 ms）没有中断回显时，主循环补一次回显（`echo_rescue`）。
  2. free-run：没有挂着的 SM0 事件、`ESC_CPU1_FREERUN_MS`（默认 10）ms 没有中断回显，并且 SM0 没激活，或激活后主站还没写过 SM0（SM0 状态 0x0805[5:4] = 11）时，主循环每 ~1 ms 回显一次，像 TRIG_POLL（`echo_freerun`）。主站已经写过 SM0 的，不管多慢，只由 SM0 中断回显。
- **计数器**（`g_esc`）：`trig`、`sync0_live`、`irq_pdi`、`irq_pdi_noirq`、`irq_sync0`、`echo_irq`、`echo_rescue`、`echo_freerun`、`echo_isr_max`（最长的一次中断回显，IPC 计数器 tick = 200 MHz）、`mask_changes`、`sm0_skipped`、`test_resets`。
- **日志行**：没有 PD 演示、触发源不是 TRIG_POLL 的 CPU1 镜像约每 10 s 打一行（在两条 CM 日志行之间，从关中断下拍的快照打印，字段彼此一致）：`C1: echo w <回显总数> irq <中断回显> resc <rescue> free <free-run> | pdi <irq_pdi>/<noirq> s0 <irq_sync0> live <sync0_live> mchg <mask_changes> | max <ticks> t`。带 PD 演示的镜像用自己的 `C1: pd ...` 行。
- **选择模式**：编译选项，例如 `python build.py ecat_cpu1_esc`（默认 = TRIG_SYNC0）、`-D ESC_CPU1_ECHO_TRIG=0`（回到轮询）、`-D ESC_CPU1_ECHO_TRIG=1`（只用 SM0 事件）、`-D ESC_CPU1_FREERUN_MS=20`；`ESC_CPU1_ECHO=0` 完全关掉回显。
- **测试钩子 `ECAT_CPU1_ESC_RESET_TEST_S`**（`cpu1_main.c`，默认 0 = 关）：见 §14.1。

## 13. 上板结果（2026-12-09）

拓扑：28388 J4 -> F28P65 ESC（站 1，站地址 0x1001，DC 参考时钟，无过程数据）-> 28388 J5（站 2 `C2K_ESC_TEST`，站地址 0x1002，CPU1 回显）。J4 从未接到局域网。没有用示波器。下面是实测事实，不是预期。

### 13.1 第一批：探针、slaveinfo、1 kHz 轮询周期

- 探针（CPU1 带 ESC）：WKC = 2；SOEM slaveinfo 列出 2 个从站（站 2 `C2K_ESC_TEST`，32/32 位，传播延时 640 ns）。
- OP 后 1 kHz 轮询周期跑了 48 000 个周期（那次 CPU1 的回显还是旧的 2 Hz 版本）：WKC 3/3，零丢帧，发送时刻偏差 0–1.8 µs，send+receive 37–41 µs；进 OP 后头几十 ms 有 75 个 WKC 错误（推断：在等旧的 2 Hz 回显第一次写 SM1）。
- 回显频率修复（`esc_cpu1_poll()` 从 500 ms 分支挪进约 1 ms 的主循环）之后，轮询周期复测：33 000 个周期 WKC 3/3，err 0，noframe 0，overrun 0；`lat` 0..1945 ns，`exec` 38.6..42.3 µs，`per` -1.80..+1.78 µs；进 OP 时 err 为 0。`slaveinfo_only` 的 summary 全 0。

### 13.2 第二批：身份/回显/DC、CPU1 接口、中断周期、中断回显

这一批用的 CPU1 回显代码是评审之前的版本（§13.3 用修复后的代码复测）。

| 测试 | 结果 |
|---|---|
| `ecat_cm_master`（身份策略 2、回显检查、DC）+ 轮询回显 | 64 位 DC；15 000 个 FRMW 0x0910 用 615 ms、0 无应答；两站 0x0981 = 0x03；PI 约 3 s 锁定；iterm 7 ns/周期（晶振差约 7 ppm，推断）；DC err 约 -4.6..+1.6 µs，0x092C 差 -2..+2 ns（都不算进 OP 后的第一个窗口）；61 000 周期回显 mism 0。轮询回显：计数器 +1 约 98.8 %，滞后 1 约 98.3 %、滞后 2 约 1.7 % |
| 同上 + 中断回显（SYNC0 模式） | 66 000 周期：计数器每周期 +1，滞后恒为 1，mism 0；`INT_ECAT` 从没有被 SYNC0 引起（noirq 0）；中断里的一次回显最长 6.6 µs（`echo_isr_max`，不含进出中断） |
| `ecat_cm_pd` + `ecat_cpu1_esc_pd`（轮询周期，定时器触发） | owner cpu1，out new 1000/s，reuse/skip/torn 0；age 751..753 µs；cost o/i 7.97/4.87 µs；CPU1 miss 0 busy 0；frame lag 1，echo lag 2 |
| `ecat_cm_isr` + `ecat_cpu1_esc_scope`（SM 模式，无 DC） | 周期误差 -0.425..+0.430 µs（轮询约 +-1.8 µs）；`start`/`lat` 2.2..2.65 µs，是常数偏移（推断：等待之后的 64 位 `now_ns()` 换算约 2 µs，没有用示波器核对）；isr 76..81 µs，负载 8.0 %；late 0 early 0；echo lag 1 |
| `ecat_cm_isr_dc` + `ecat_cpu1_esc_scope`（稳态） | 229 000 周期 WKC 3/3，err 0，overrun 0；echo lag 1 全部、计数器每周期 +1；DC lock 1，iterm 7（45 个窗口里有 2 个是 6），0x092C -3..+2 ns；中断周期误差每秒窗口多数在 +-0.5 µs 内（一个窗口 -0.96..+1.02 µs）；isr 多数 83..88 µs，负载 8.7 %；CPU1 回显是 SYNC0 模式（`pdi 0/0 s0 220892 live 1 mchg 1`，resc 0） |
| `ecat_cm_isr` + `ecat_cpu1_esc_pd`（定时器触发） | owner cpu1，torn 0，age 967 µs 恒定；frame lag 2，echo lag 3（CPU1 定时器相位落在 CM 周期附近，每次启动不同） |
| 同上，同步触发 + CPU1 暂停 300 个 tick | frame lag 1；pub->read 4..5 µs，send->read 50..55 µs；暂停时 CM 在 10 ms 超时后收回输出（age 最大 10 938 µs），自己的回显检查恢复（ok 289，mism 0）；CPU1 看到 foreign 1，之后重新拥有输出（chg 3 lost 1，torn 0） |
| `ecat_cpu1_esc`（SM 模式）+ `ecat_cm_slaveinfo` | 18 090 次中断回显，rescue 0，掩码切换 0 |

（SYNC0 模式那一条用的 CPU1 是这一批里一个较早的构建，与这一批后来的构建只差 `s_sync0_idle_ms` 的启动初值：较早的构建启动时多切换两次掩码，所以第一条统计行是 `live 0 mchg 2`，之后 `mchg 3`。后来的构建的 SYNC0 模式在稳态那一条里跑过，`mchg 1`；两者都是 F1–F5 之前的回显。修复后的代码在 SYNC0 模式下也是 `mchg 1`（§13.3）。）

### 13.3 回显代码评审后的复测（五处修复 F1–F5，§15）

CPU1 是修复后的 `ecat_cpu1_esc`：

| 测试 | 结果 |
|---|---|
| `ecat_cm_master`（DC，两站开 SYNC0）-> SYNC0 模式 | 27 000 个周期，每个周期计数器 +1、echo lag 1，mism 0，WKC 3/3，err 0，rescue 0；DC lock 1，iterm 7；CPU1 `resc 0 free 702`（启动阶段、SYNC0 之前）`pdi 2/0 live 1 mchg 1`，回显中断最长 1319 计数 = 6.6 µs |
| `ecat_cm_isr`（定时器中断周期，无 DC）-> SM0 事件模式 | 17 000 个周期，每个周期计数器 +1、echo lag 1；CPU1 `resc 0 free 116`，pdi 等于 irq；同一次运行延续到 152 000 个周期，resc 0，pdi 等于 irq（150 262） |
| 交还：修复后的 CPU1 + `ecat_cm_slaveinfo`（轮询，无回显检查） | 到 113 000 个周期：WKC 3/3，err 0，resc 0 |

另一个主站（Zynq-7015 PS 上的裸机 SOEM，1 ms 周期，两站都开 SYNC0，帧相对 SYNC0 以约 8 ppm 漂移）用修复后的 CPU1 复测了 10 000 个周期：计数器 9999 次全部 +1，第一个周期之后回显滞后全部是 1（第一个周期还没有回显），WKC 全是 3，丢帧 0，跑完后站 2 的 DC 差 0 ns。这次帧没有落到 SYNC0 附近，所以没有出现滞后 0 或 2。这个结果由那个主站报告，它的日志不在本仓库里。

没测：SYNC0 在过程数据已经在循环时才打开的场景、SM 为奇数大小的布局（测试 SII 的 SM 都是 4 字节）、帧正好落在 SYNC0 前后几 µs 内的情况（预计会出现回显滞后 0 或 2）。

## 14. 2026-12-09 晚：故障恢复、DC 恢复、DC PI 改动、短周期、4 小时运行

这一批测试在上面的链上做（拓扑同 §13，CPU1 回显同 §13.3 的最终代码，源码在这一批里没有变）。**代码有两个状态，下面的结果分开写：**

- **开发代码**（先做的一批）：已含 §15 第二轮评审和 F1–F5 的修复；在最后一轮评审（对本节这些改动的评审，§15 “2026-12-09 晚”）之前，已有恢复修复、漂移补偿 burst、125 µs 的两处修复，但还没有 §14.3、§14.4 里评审之后的改动。故障恢复、短周期和 4 小时运行的第一次结果来自这批。
- **最终代码**（最后一轮评审之后）：DC 恢复挪进 PRE-OP 钩子，DC PI 保持速率和迟到门，等等。这里重做了从站断电重启恢复（§14.2，中断主站和轮询主站）、125 µs 周期的短时间检查（§14.5）、约 14.5 min 的 1 ms 稳态运行和 66 000 个周期的轮询 1 ms 运行（`ecat_cm_slaveinfo`，§14.6）；缆线拔插、500/250 µs 周期和 4 小时运行没有重做。

### 14.1 测试钩子：CPU1 复位自己的 ESC

`ECAT_CPU1_ESC_RESET_TEST_S`（`cpu1/cpu1_main.c`，默认 0 = 关；测试镜像用 `python build.py ecat_cpu1_esc -D ECAT_CPU1_ESC_RESET_TEST_S=45`）：每 N 秒（第一次在 N 秒后，且 CPU1 的日志正好在行首时）CPU1 调 `esc_cpu1_test_reset()`，重新跑 `esc_cpu1_init()`：ESC 经 SysCtl 外设软复位（`SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_ECAT)`）复位，同时经 ESC_PHY_RESETN 复位它的 PHY，释放后重新装载 SII，站地址、SM、FMMU、DC 寄存器全回到默认值，AL 状态回到 INIT，等价于从站断电重启；然后重新登记中断，并打印 `C1: TEST ESC reset, flags=0x000F`。默认镜像不带这个测试宏（已检查）。

### 14.2 故障恢复

**缆线拔插**（开发代码，恢复修复之前；这里没有从站离开 OP，所以修复与否无关）：

- 拔 J5 侧的线（F28P65 与 28388 J5 之间）约 6 s：6082 个周期 WKC 0/3，noframe 0（帧仍经 F28P65 回来），overrun 0。两个从站都没有离开 OP，不需要重配置。DC：`skip` 6082（没有站 2 数据的周期 PI 被跳过），锁定丢失 1 次，1 s 内重新锁定；拔线期间 0x092C 最大 -367 ns，之后恢复正常。回显：mism 0、stale 0；拔线期间的周期计入 `notop`；重新接上后计数器 +1、lag 1，全部 602 822 次回显检查 lag 都是 1。CPU1 在自己的 SYNC0 上继续回显（live 1，resc 0）。每个 1 s 窗口的 ISR 周期误差在 -1220..+1240 ns 以内，late 0、early 0。
- 拔 J4 侧的链头线约 7 s：7263 个周期没有帧（noframe 7263）。断线期间每个周期等满 500 µs 接收超时（exec 最大 528 µs，负载升到约 55 %），周期仍在 +-0.42 µs 以内，late 0、overrun 0；`early` 计数每个断线周期加 1（共 7262），无害（长等待之后 ISR 重新进入）。重新接上后 1 s 内所有从站回到 OP，DC 重新锁定。

**从站断电重启（CPU1 复位 ESC，每 45 s 一次）：**

- *恢复修复之前的开发代码*：做了 11 次复位（到 `cyc` 497 000，即 CM 时间 510 s），站 2 一次都没恢复：从第一次复位起 WKC 一直 0/3（`cyc` 497 000 时 err 464 476），没有任何状态检查信息。原因：`check_state()` 里丢失分支写成了不在 OP 分支的 `else`，一次检查里被标成丢失的从站再也没有机会被恢复。修复：改成单独的 `if (s->islost)`（SOEM 的 `ec_sample.c` 也这么写）。
- *修复之后的开发代码*：每次复位：`state check: slave 2 lost`，约 1.5–1.6 s 后 `recovered at position 2, station address 0x1002 restored`，然后重配置（回到 SAFE-OP）时 `DC set-up restored (offset ..., delay 640 ns), 0x0981 0x03, SYNC0 active`，之后的状态检查再把从站送回 OP。日志里有记到的 5 次恢复都完整（日志中间有一段缺失，第 132 s 到第 275 s 之间的复位没有记到）。没有漂移补偿 burst 时，每次恢复后 0x092C 从约 1 µs 开始，约 15 s 内收敛（靠周期里的 FRMW）。每次恢复后回显 +1、lag 1，mism 0；ISR late 0、early 0。
- *加上 burst 之后的开发代码*：恢复末尾加 15000 个 FRMW 0x0910（与启动时相同）：3 次复位全部恢复，恢复后立刻 0x092C 为 2 / 2 / 7 ns；每次复位 WKC 0/3 约 1.8 s（三次共 err 5477）；从 lost 到 `DC set-up restored` 约 2.4 s，15000 帧的 burst 在这段时间的后部；burst 所在的三个 1 s 窗口 ISR 周期误差 -690..+970、-925..+1015、-935..+1065 ns（最差 -935..+1065 ns），late 0；回显 mism 0、全部 152 039 次检查 lag 1。
- *轮询主站（`ecat_cm_master`）的开发代码*：2 次复位都恢复，DC 恢复（0 个 FRMW：轮询版没有 burst），0x092C 约 15 s 收敛。overrun 14，`lat` 最大 5.9 ms（恢复在轮询循环里做，会阻塞它）。回显 mism 0、lag 1。恢复后 DC PI 误差最大到 -379 µs，这是最终代码改 PI 的原因（§14.4）。
- ***最终代码，中断主站（`ecat_cm_isr_dc` + 复位钩子镜像）***：3 次复位（每 45 s；CM 时间 45.9、91.6、137.3 s 记到 lost）。每次：1.5–1.6 s 后 `recovered at position 2, station address 0x1002 restored`，然后 `DC: slave 2 power-cycled: DC set-up restored in PRE-OP (offset ..., delay 640 ns, 15000 FRMW), 0x092C -5 / 0 / -1 ns, 0x0981 0x03, SYNC0 active`；之后下一个完整 1 s 窗口的 0x092C：-4..+7、-2..+4、-2..+3 ns。
  - 每次复位的中断时间（WKC 0/3）约 2.4 s（第一次后 err 2425；三次共 7308，含 1 个丢帧），比开发代码的 WKC 0/3 时间 1.8 s 多约 0.6 s，因为 15000 帧的 burst 现在在 PRE-OP、输出恢复之前做。
  - DC PI：全部 152 个窗口锁定，lost 0，skip 1（就是那个丢帧）：站 1（参考时钟）一直应答，PI 在每次复位期间继续跟踪参考时钟。PI 误差 -4330..+789 ns。
  - ISR：周期误差最差窗口 -1025..+1035 ns（含 burst），late 0，early 0，负载 8.64–8.83 %。第 3 次复位期间丢了 1 帧（noframe 1：那个 ISR 等满了 500 µs 接收超时，ISR 567.5 µs；该窗口周期仍在 -455..+480 ns）。开发代码的复位日志里丢帧也只是偶尔一个、都在复位时刻：恢复修复之前的那次运行全程共 2 个，修复之后的开发代码 1 个（有记录的部分），加上 burst 之后和轮询主站的开发代码都没有。启动后的第一个窗口含 DC 粗调的一步相位对齐（-458 µs），按设计不计。
  - 回显：mism 0，stale 0，全部 147 084 次检查 lag 1，计数器 +1；CPU1 resc 0，回显中断最长 1324 计数。最后一个 `cyc` 为 154 697（CM 时间 167.8 s）。
- ***最终代码，轮询主站（`ecat_cm_master` + 复位钩子镜像）***：2 次复位（CM 时间 45.8、91.6 s 记到 lost），都恢复。
  - 每次：1.5–1.6 s 后 `recovered at position 2, station address 0x1002 restored`，然后 `DC: slave 2 power-cycled: DC set-up restored in PRE-OP (offset ..., delay 640 ns, 0 FRMW; 0x092C follows with the cyclic FRMW), 0x0981 0x03, SYNC0 active`：DC 在 PRE-OP 里恢复，没有 burst（轮询版没有），0x092C 之后靠周期里的 FRMW 收敛。
  - DC PI 误差在两次复位和整个运行里都是 -5.0..+2.2 µs（复位后的窗口 -4.7..+1.5 µs）；开发代码同一个测试复位后是 -87.9 µs 和 -378.6 µs。板上验证了 PI 在中断期间保持速率。
  - overrun 14，`lat` 最大 5.55 ms：状态检查重配置从站时轮询循环被阻塞（开发代码同样：overrun 14，5.9 ms）；迟到样本门把这些周期挡在 PI 之外。
  - 回显：mism 0，stale 0，全部 111 011 次检查 lag 1；CPU1 resc 0。

### 14.3 从站断电重启后的 DC 恢复：放进 SOEM 的 PO2SOconfig 钩子

SOEM 的 `ecx_reconfig_slave()` / `ecx_recover_slave()` 只恢复 SM、FMMU 和站地址，不恢复 DC 设置（0x0920 偏移、0x0928 延时、0x0930、SYNC0 的 0x0980–0x09A7）。断电重启的从站回来时偏移为 0、SYNC0 关着。

- 开发代码在 `ecx_reconfig_slave()` 返回之后、同一次状态检查里恢复 DC（这时从站在 SAFE-OP，下一次检查才请求 OP）。最终代码把它放进 SOEM 的 `PO2SOconfig` 钩子（`dc_po2so_hook()`，启动后给每个 DC 从站登记）：`ecx_reconfig_slave()` 在 PRE-OP、请求 SAFE-OP 之前调用它，所以 SYNC0 和系统时间在从站进 SAFE-OP 之前就是对的，和启动时的顺序一致。
- 钩子只在该从站的 0x0920（系统时间偏移）读回 0 时动作（启动时 `ecx_configdc()` 写进去的偏移是“主站时间 − 该从站锁存的本地接收时间”，实际上不会正好是 0），也从不对参考时钟动作。恢复：BWR 0x0900（锁存接收时间）、读参考时钟的 0x0918/0x0920 和该从站的 0x0918、写 0x0920 偏移和 0x0928 延时、复位 0x0930 滤波器，然后做 FRMW burst（15000 个 0x0910，`APP_DC_REINIT_FRAMES`；每次检查最多一个 burst；轮询版为 0，靠周期里的 FRMW 收敛），最后只有该从站在 `APP_DC_SYNC0_MASK` 里时才调 `ecx_dcsync0`。恢复失败时在下一次检查重试，重试先重读 0x0920。
- 日志如实：`power-cycled: DC set-up restored in PRE-OP (... 15000 FRMW), 0x092C x ns` 或 `...; 0x092C follows with the cyclic FRMW`；`DC set-up intact (not power-cycled)`；参考时钟有一条 `DC set-up NOT restored`。状态检查日志：`lost (no answer at its station address 0x....)`、`recovered at position N, station address 0x.... restored` 或 `answers again ... unchanged`。
- 计数器：`slaves_lost`、`addr_restores`、`dc_restored`、`dc_held`、`dc_late`。选项：`APP_DC_REINIT`（默认 1）、`APP_DC_REINIT_FRAMES`（中断版默认 `APP_DC_STATIC_FRAMES`，轮询版 0：轮询版做 burst 要停约 0.6 s）。
- 参考时钟本身断电重启时整条链的 DC 都失效，这种情况没有处理（只记一行 `DC set-up NOT restored`）。

### 14.4 DC PI 的改动（最终代码）

- **没有可用样本的周期里保持速率**：以前跳过的周期返回 0，周期网格按裸的主站速率走；开发代码里站 2 复位造成约 1.8 s 的 WKC 0 之后，相位误差约 13.5 µs（板上），轮询版的开发代码恢复后更是到 -379 µs。现在无帧、慢样本（`dc_slow`）、不一致样本（`dc_jumps`）和迟到样本（`dc_late`）的周期都返回积分项（`dc_rate()`，即主站与参考时钟之间每周期的漂移），计 `dc_held`。只有 `EC_NOFRAME` 才计 `dc_skipped`：WKC 为 0 但有帧的周期仍带着新的 DC 时间，旧的会被一致性门挡住。
- **迟到样本门 `APP_DC_LATE_MAX_US`（20 µs）**：周期起点迟到超过它的样本不用（轮询版在恢复阻塞时发送会很晚，这样的周期量到的是自己的迟到，不是周期网格的相位）。
- **overrun 的截止时刻**：错过截止时刻之后，下一个截止时刻前进 `missed x (period + 速率)`，而不是 `missed x period`（轮询版和中断版都一样）。
- 125 µs 周期的两处修复见 §14.5。

### 14.5 短周期：500 / 250 / 125 µs

构建：`python build.py ecat_cm_isr_dc -D APP_CYCLE_US=500`（250、125 同理）。接收超时按帧限制（§11.2），三个周期分别为 240 / 115 / 52 µs。所有测试里发送迟到量（`lat`）1.5–3.5 µs，`exec`（send..receive）40–51 µs。

| 周期 | 周期数 | err | 周期误差（最差 1 s 窗口） | 负载 | DC | 0x092C | 回显 |
|---|---|---|---|---|---|---|---|
| 500 µs | 124 000 | 0 | -920..+850 ns | 17.4–17.6 % | 59/59 个窗口锁定 | -3..+3 ns | 121 999 次全部 lag 1，mism 0 |
| 250 µs | 252 005 | 0 | -1000..+855 ns | 34.4–34.8 % | 61/61 | -6..+3 ns | 252 007 次全部 lag 1，mism 0 |
| 125 µs，修复前 | 480 002 | 0 | -1000..+1025 ns | 64.8–65.2 % | 从未锁定（没有有效的 DC 窗口） | -10..+4 ns | lag 2 出现 23 089 / 480 024 次（4.8 %），计数器 +0 出现 938 次 |
| 125 µs，修复后 | 511 999 | 0 | -1190..+1185 ns | 68.8–69.5 % | 62/62 | -10..+4 ns | 512 011 次全部 lag 1，mism 0 |

125 µs 周期暴露的两个问题和修复：

1. DC PI 从不锁定：PI 的“慢周期”门是 `exec > 周期/4` = 31 µs，而 `exec` 约 40–51 µs，每个样本都被拒绝。现在 `APP_DC_EXEC_MAX_US` = max(周期/4, 100 µs)（100 µs 下限）。
2. `isr_early` 每个周期计一次（480 007）：周期定时器在重装之后继续计数，中断体加等待（约 80 µs 加延迟约 45 µs）超过定时器延迟，留下第二个提前的中断。现在 ISR 入口先停 CPU timer 0 再清标志（`ecat_isr_cm.c` 的 `cm_cycle_isr`）；修复后 early 为 0。

CPU1 的回显在 125 µs 周期下：中断最长 1319 计数 = 6.6 µs，resc 0。

**上表的 500/250/125 µs 结果都是开发代码的**（其中 125 µs 修复后的镜像就是最后一轮评审之前的构建）；500 µs 和 250 µs 没有用最终代码重跑。

**最终代码的 125 µs 短时间检查**（`ecat_cm_isr_dc`，`APP_CYCLE_US=125`，CPU1 `ecat_cpu1_esc`）：只跑了 12 个 1 s 窗口，112 000 个周期（CM 时间 16–27 s），WKC 3/3，err 0，noframe 0，overrun 0；接收超时 52 µs；周期误差 -925..+1030 ns，负载 69.6–70.0 %，late 0，early 0；DC 全部 12 个窗口锁定，PI 误差 -4270..+730 ns，0x092C -9..+4 ns；回显全部 112 011 次检查 lag 1，mism 0；CPU1 resc 0，回显中断最长 1319 计数。这只是短时间检查，不是长时间运行。

### 14.6 4 小时运行

**开发代码**（最后一轮评审之前的镜像：已有恢复修复、burst、100 µs 的 `exec` 下限、ISR 入口停定时器），`ecat_cm_isr_dc` + `ecat_cpu1_esc`，1 ms 周期，CM 时间 16 s 到 14 624 s，共 4 h 03 min：

- 14 611 304 个周期，WKC 3/3，err 0，noframe 0，overrun 0。
- ISR：14 609 个 1 s 窗口，周期误差最差窗口 -1365..+1405 ns，各窗口最大 |误差| 的中位数 430 ns；ISR 时间 76.9..95.4 µs；负载 8.59..8.84 %；入口延迟最大 14.4 µs；late 0，early 0（启动后第一个窗口含 DC 粗调一步 452.8 µs，按设计不计）。
- DC：全部 14 609 个窗口锁定，lost 0；PI 误差（每窗口最小/最大）-4081..+1680 ns，平均 0；iterm 7–8 ns/周期（CM 晶振与 F28P65 参考时钟的差）。
- 0x092C（站 2 系统时间差）：所有窗口 -7..+6 ns。
- 回显：ok 14 611 304，stale 0，mism 0；计数器每周期 +1；全部 14 611 304 次检查 lag 1。
- CPU1：回显总数 14 605 629，中断回显 14 604 946，resc 0，free 683（只在启动阶段），SYNC0 live，最长 1319 计数（6.6 µs）。
- 最后一行日志在 CM 时间 14 624 s，板子之后还在继续运行。

这次运行是最后一轮评审之前的构建，最终代码没有重跑 4 小时。

**最终代码的 1 ms 稳态运行**（`ecat_cm_isr_dc` + `ecat_cpu1_esc`，CM 时间 16 s 到 888 s，约 14.5 min）：

- 875 000 个周期，WKC 3/3，err 0，noframe 0，overrun 0。
- ISR：873 个 1 s 窗口，周期误差最差窗口 -1245..+1495 ns，各窗口最大 |误差| 的中位数 460 ns；ISR 时间 78.5..95.5 µs；负载 8.72..8.89 %；入口延迟最大 14.4 µs；late 0，early 0。
- DC：全部 873 个窗口锁定，lost 0；PI 误差 -4325..+1436 ns，平均 0..1；iterm 7–8 ns/周期。0x092C -3..+5 ns。
- 回显：ok 875 000，mism 0，stale 0，全部 875 000 次检查 lag 1；CPU1 resc 0，free 682（只在启动阶段），最长 1319 计数。
- 这是 4 小时运行的最终代码对照，结果和它一致（时长短得多）。

**最终代码的轮询 1 ms 周期**（留在板上的交还状态：`ecat_cm_slaveinfo` + `ecat_cpu1_esc`，没有回显检查和 DC PI）：66 000 个周期，WKC 3/3，err 0，noframe 0，overrun 0，发送延迟 0..1980 ns，周期误差 -1.18..+1.92 µs。CPU1 在 SM0 事件模式下回显（这个主站不开 SYNC0），resc 0。

## 15. 评审中查出并修复的问题（摘要）

下面是技术事实，不是过程记录。

**NIC / EMAC 胶水 / CPU1 握手（第一轮评审）**

- MAC 地址过滤原来是驱动默认值，先听后发和运行守卫看不到组播、也看不到发给别的 MAC 的单播。现在 promiscuous + 10 s 先听窗口（原来 3 s / 5 s）+ 计数补全（`rx_rbu`、`rx_dma_missed`、`rx_mtl_missed`、`rx_mtl_ovf`）。仍然只是降低误判概率，不是保证。
- CPU1 握手块没有新鲜度检查：加了心跳检查和时钟一致性检查（§6.2）；`nic_open()` 加了有超时的 MII 时钟和 ENETCLK 检查（§7.1）。
- DMA 致命总线错误或 TX 卡住之后原来没有处理：现在进 `OSHW_MAC_ST_DMA_ERROR`（§8.1）。
- `EC_MAXBUF=4` 与 `EC_MAXIOSEGMENTS=4` 之间没有余量（有 BlockLRW 时一个周期最多 nsegments+1 帧，超出 `EC_MAXBUF` 的帧被静默丢弃）：`EC_MAXIOSEGMENTS` 改为 3，应用映射后检查；`ecx_config_map_group()` 返回 0（`nsegments == 0`）时原来被当成成功，现在停下。
- 探针的 CM_FLASH 镜像原来还在用 flash 里的 `.vftable`：改用 `cm_probe_flash.cmd`（§4）。
- `--strict` 和 `build_manifest.json` 原来只统计本次重编的文件：现在缓存诊断计数（`.diag.json`）。
- `osal_mutex` 加了误用检测（§8.1）。
- 只有 CPU1 重启而 CM 还在跑时 PHY 被复位、日志通道卡死：现在 CPU1 检测到 CM 已出复位就不脉冲 PHY 复位（§3.2）。

**第二轮评审**

- port 的 nicdrv 原来只按 8 位下标配对应答：请求超时之后才回来的应答会被复用同一个下标的下一个请求收下。现在应答必须答的是同下标发送缓冲里的请求（EtherCAT 长度、第一个数据报的命令、ADO、长度字段相同），否则丢弃并继续等，计 `port->rx_stale` / `ecx_f2838x_cm_rx_stale()`；port 选项 `OSHW_F2838X_CM_RX_MATCH`（默认 1）。挡不住同类型的旧应答（旧 LRW 配给同一组的新 LRW，旧的 AL 状态读配给新的）。
- 状态检查原来凭一次 AL 状态读就把在 OP 的从站送回 INIT：现在破坏性的重配置要连续两次检查看到同一状态（§9.4）。
- 回显检查和 CPU1 接口原来把 SAFE-OP 周期当作有效：现在只在确认全部 OP 时评估（`ECAT_PD_IF_OP`，§9.4、§10.2）。
- 中断版的接收超时原来按一帧限制，SOEM 却是每帧各等一次：现在按帧限制（§11.2）。
- 中断版进 OP 后要 80–200 ms 才发第一个周期帧（日志、定时器校准都在 OP 之后）：现在这些在 OP 之前做（§11.2）。
- 中断版的 `t_send` 原来在等待之前打，比实际发送早约 15–19 µs：现在 `pd_cm_mark_send()` 在发送之前调用。
- HOLD 和重用依赖 IOmap 里保留着 CPU1 的映像，而 SOEM 每帧把返回的 LRW 段拷回输出区：现在 CM 保存最后接受的映像并每周期重写（§10.4）。
- `APP_ID_POLICY=2` 原来仍让被拒的从站进 SAFE-OP：现在拒绝时用 `manualstatechange`（§9.1）。
- `APP_DC_SYNC0_SHIFT_NS` 原来不改变主站的目标相位：现在 `APP_DC_MASTER_OFFSET_NS` 默认 = (shift + 半个周期) mod 周期。
- 回显的计数器 `jump` 在连续 >= 4 个无效周期之后误报：允许步长按没评估的周期数放宽。
- 中断镜像每 10 s 日志环溢出丢行：`APP_ISR_LOG_ROOM`。
- MSGRAM 里残留的 CPU1 PD 块让 CM 报 `c1 attached`：现在要心跳或 `out_seq` 在超时内动过。

**CPU1 回显（F1–F5）**

- F1 回退的竞态：每个决定都在关中断下、紧挨着回显之前做。
- F2 不能回显的 SM0 布局：`esc_sm0_take()` 总是取走缓冲。
- F3 `sync0_live` 的设置位置：由 SYNC0 ISR 第一次进来时自己置，并同时屏蔽 SM0 事件。
- F4 统计行从关中断下的快照打印，各字段一致。
- F5 free-run 只在 SM0 未激活，或主站激活后还没写过 SM0 时才做，慢主站不会得到多余的回显。

**最后一轮评审（2026-12-09 晚）**：DC 恢复挪进 PRE-OP 钩子、PI 保持速率、迟到门、overrun 的截止时刻（§14.3、§14.4）。板上测试中发现、已在开发代码里修复的：`check_state()` 里丢失分支的 `else` 写法（§14.2）、125 µs 周期的两处修复（§14.5）。

## 16. 没有验证的 / 风险 / 限制

**硬件和测试范围**

- 只用过两个 TI ESC（PDI 仿真，没有从站协议栈）。没有测：商用从站（例如耦合器加 I/O 端子、伺服驱动）、两个以上的从站、需要多帧/多段的过程映像（BlockLRW、`nsegments > 1`、`EC_MAXBUF` 的余量）、更长的链。
- 邮箱协议没有在硬件上测：两个测试从站都没有邮箱，所以 SDO/CoE、FoE、EoE 都没测过（`APP_ISR_SDO_MS` 只是测试选项；Linux 上只测了 SOEM 的邮箱错误/重试路径，不是 SDO 功能测试）。CM 主站也不能写 SII EEPROM（没有 `eepromtool` 的等价物）。写 SII 要用别的 EtherCAT 主站。
- 没有用示波器测周期抖动。J2 测试点（§11.4）的测量没做，`APP_ISR_SPIN_US=0` 的对比也没做。中断周期里 `start`/`lat` 约 2.2 µs 的常数偏移归因于等待之后的 64 位时间换算，这是推断，要示波器核对。
- 最终代码重做了从站断电重启（中断主站和轮询主站，§14.2）、125 µs 周期的短时间检查（12 个窗口，§14.5）、约 14.5 min 的 1 ms 稳态运行和 66 000 个周期的轮询 1 ms 运行（§14.6）；缆线拔插、500/250 µs 周期和 4 小时运行用的是最后一轮评审之前的开发构建（§14），没有用最终代码重做。
- 没测（回显）：SYNC0 在过程数据已经在循环时才打开、SM0 为奇数大小的布局、帧正好落在 SYNC0 前后几 µs 内。

**设计限制**

- **轮询主站的 DC 锁定标志（已加迟滞，2026-12-10）**：轮询主站（`ecat_cm_master`）的 DC PI 误差负尾部碰到锁定阈值 `APP_DC_LOCK_NS`（5000 ns）。没有迟滞时，`dc_locked` 在 113 s 里掉了 5 次（CM 时间 20、23、66、88、90 s），与复位无关，PI 误差本身仍在 -5.0..+2.2 µs；这个标志也作为 `ECAT_PD_IF_DC_LOCKED`（`common/ecat_pd_ipc.h`）传给 CPU1。现在锁定之后只有 |误差| > 10 µs 的样本或连续 10 个 > 5 µs 的样本才清标志（§9.3）。板上复测（同一条链，`ecat_cm_master` + `ecat_cpu1_esc`）：326 000 个周期，324 个窗口全部锁定，lost 0，8 个 5.0..5.07 µs 的样本被容忍（`band 8`）；带 2 次从站断电重启：113 个窗口全部锁定，lost 0，`band 5`，2 次都恢复。中断主站（`ecat_cm_isr_dc`）：152 个窗口全部锁定，lost 0，`band 0`（负尾部 -4.2 µs）。代价：误差在 5..10 µs 之间的短暂偏离（少于 10 个样本）不再反映在标志上；需要更严的判断时用 `-D APP_DC_UNLOCK_CYCLES=1`（等于原来的规则）。

- 主站 DC PI 只支持 64 位 DC 的参考时钟（第一个 DC 从站，§9.3）。参考时钟是 32 位时每 4.29 s 回绕一次，代码不处理回绕，只在日志里警告；这时 PI 误差、`dc_locked` / `ECAT_PD_IF_DC_LOCKED` 不可信。两个测试从站都是 64 位 DC，32 位的情况没有测过。
- 发送安全门是启发式的（文档开头的安全说明）。
- 轮询版（`ecat_cm_slaveinfo`、`ecat_cm_master`、`ecat_cm_pd`）没有 §11.2 的“慢的启动工作挪到 OP 之前”：`request_op()` 之后、第一个周期帧之前，`cyclic_loop()` 先写 `cyclic loop`（DC 时还有 `dc: PI on`）等日志行、做 `pd_setup()`，再 `app_log_flush(200)`，这段时间不发过程数据。flush 等到 1 KB 日志环被 CPU1 读走（115200 波特下最多约 90 ms；CPU1 不转发时等到 200 ms 超时）。板上从 `all slaves OP` 到第一个周期约 23–35 ms（按日志时间戳推算）。日志积压多时，过程数据 watchdog 为默认 100 ms 的从站可能在进 OP 后立即进 SAFE-OP+ERR（0x001B）；WKC 仍完整时主站发现不了（见下面“同类型的旧应答”一条）。没有测过：两个测试从站是 PDI 仿真，没有从站协议栈。中断版在进 OP 之前做这些工作（§11.2）。
- 单上下文轮询版：`check_state()`、`ecx_reconfig_slave()` 阻塞期间没有周期，会被计为 overrun；OP 期间不能做阻塞的 SDO（`EC_TIMEOUTRXM` 700 ms）。中断版用主循环做这些，但是 BASEPRI 保护是否足够是推断（§11.2）。
- 同类型的旧应答仍会被收下（§15）。从站自己离开 OP 而 WKC 仍完整（例如 SM watchdog -> SAFE-OP+ERR）时，主站不触发状态检查，`docheckstate` 保持为假，回显 mismatch 是唯一的症状（`simple_ng` 也一样）。一次 AL 状态读没有应答也会让回显检查暂停约一个检查周期：宁可少查，不误报。
- 参考时钟本身断电重启时整条链的 DC 失效，没有恢复（§14.3）。
- 选项上限：最多 8 个从站；PDO 条目超过 0x40 个时，SII 里多出的部分读不到；IOmap 4 KB，超出时只在映射之后才能发现；E0RAM 已用 94 %，NIC 只有 2 个 TX 槽。
- 中断里的代码在 flash 里执行，flash 预取/缓存未命中会增加中断入口和执行时间的抖动；需要时可以把关键函数放进 RAM（`.TI.ramfunc`），没做。
- 丢帧时中断会忙等到接收超时；评审建议的“中断结束时离下一个截止时刻太近就跳过它”的安全网没做。
- 一致性协议假设两核对 MSGRAM 的 32 位对齐访问都是一次总线访问（C28x `MOVL`、M4 `LDR/STR`），这是按指令集推断的，没有查到 MSGRAM 仲裁的文字说明；即使不成立，序号检查也会发现撕裂的拷贝（计入 `torn` / `busy`）。Linux 上的压力测试里，去掉屏障的构建同样 0 个不一致，所以那个测试没有证明屏障在那台主机上是必需的；屏障按 ARM 架构规则保留。C28x 不加屏障是推断。
- CPU1 定时器中断会抢占主循环里的 ESC 回显回退路径，推迟一次 SM1 写几 µs，两者不共享数据。演示只驱动一个从站，CPU1 拥有输出时其它从站的输出是 0。
- 0x092C 的符号约定只按数据手册实现；PI 的增益照搬 `ec_sample`，没有针对 CM 调过。
- 日志环只有 1 KB：CM 的日志输出太密时会丢行（`dropped`）。
- 许可：SOEM 是 GPLv3 或商业许可（见根目录 `README.md`）。
