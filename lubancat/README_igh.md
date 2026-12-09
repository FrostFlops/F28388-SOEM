# IgH EtherLab EtherCAT master on LubanCat-4 (RK3588S, Armbian 6.18.60) — veth 测试台

> 状态: 2026-12-09。IgH 1.6.14 已在 LubanCat 上构建并安装 (`/opt/etherlab`)，`ec_master` + `ec_generic`
> 已加载并**只**绑定到 veth `ecmi0` (02:00:00:00:10:01)，对端 `ecsi0` 在 netns `ecigh` 内，
> 状态健康 (link UP, 0 slaves，无 oops)。用户态测试程序 `igh_app` 已构建并做过冒烟测试。
> 全程未在 `end0` 上发送任何 0x88A4 帧，`end0` 的配置未被修改 (见 §6)。

说明: 本任务的第一次尝试 (约 12 分钟后因 Windows PC 蓝屏中断) 已经完成了构建/安装/脚本/大部分测试。
本次 (续作) 逐项**核验**了这些成果，补做了缺失部分。下文中:
- **[本次实测]** = 本次会话实际运行并观察到的结果;
- **[前次实测, 已核验]** = 前一次尝试运行的 (有日志)，本次检查了日志和产物;
- **[推断]** = 未实测，仅根据源码/文档推断。

---

## 1. 版本选择

仓库: <https://gitlab.com/etherlab.org/ethercat> → LubanCat `/root/ecat/igh`

| 分支/标签 | 最新提交 | 版本 (configure.ac `AC_INIT`) | 说明 |
|---|---|---|---|
| `stable-1.6` = 标签 **`1.6.14`** (= `origin/HEAD`, 默认分支) | `52bd04b0d51ca56cead61a931f02580bf040dfd9`, 2026-12-08 | 1.6.14 | 包含 6.18 适配: `6cbfb0f1` "Fix kernel_bind compatibility after Linux 6.18.56"、`4b2c93c7` "Kernel 6.18 test build"、`82d4a000` strscpy 替换 strncpy |
| `stable-1.7` | `a46add72`, 2026-12-08 | 1.7.0 (未发布正式标签，只有 `1.7-dev` 标签) | 比 1.6 多 220 个提交，含 6.18 的 native 驱动 (`964484c7`) |
| `devel` | `4f529ade`, 2024-01-31 | 1.6.0-rc1 | 已停更 |
| `master` | **不存在** (`git ls-remote --heads` 无此分支) | | |

**选择: 标签 `1.6.14` (commit `52bd04b0d51c`)** —— 最新的正式发布版本，默认分支，且已含针对 6.18.57+ 的
`kernel_bind()` 修复 (`devices/generic.c:243-248`: `LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 57)` 时
使用 `struct sockaddr_unsized *`)。我们的内核是 6.18.60，正好需要这个修复。

**不需要任何补丁**: 1.6.14 原样针对 `/usr/src/linux-headers-6.18.60-current-rockchip64` 编译通过 [前次实测, 已核验:
`logs/igh_make.log`, `logs/igh_modules.log` 中无错误/警告，唯一警告见 §2]。所以本目录下没有 patch 文件。

## 2. 构建与安装 [前次实测, 已核验]

```bash
cd /root/ecat && git clone https://gitlab.com/etherlab.org/ethercat igh
cd igh && git checkout 1.6.14
./bootstrap                                   > ../igh_bootstrap.log 2>&1
./configure --prefix=/opt/etherlab \
  --with-linux-dir=/usr/src/linux-headers-6.18.60-current-rockchip64 \
  --enable-generic --enable-tool --enable-userlib \
  --disable-8139too --disable-e100 --disable-e1000 --disable-e1000e \
  --disable-genet --disable-macb --disable-igb --disable-igc --disable-r8169 \
  --disable-stmmac-pci --disable-dwmac-intel --disable-ccat \
  --disable-initd --without-systemdsystemunitdir   > ../igh_configure.log 2>&1
make            > ../igh_make.log 2>&1      # 注意: 在 LubanCat 上构建
make modules    > ../igh_modules.log 2>&1
make install    > ../igh_install.log 2>&1
make modules_install > ../igh_modules_install.log 2>&1
depmod -a 6.18.60-current-rockchip64       # modules_install 因缺 System.map 跳过了 depmod，需手动
```

- configure 识别到: `checking for Linux kernel sources... /usr/src/linux-headers-6.18.60-current-rockchip64 (Kernel 6.18)`。
- configure 提供的 native 驱动开关全部关闭 (8139too, e100, e1000, e1000e, genet, macb, igb, igc, r8169,
  stmmac-pci, dwmac-intel, ccat)；只构建 `ec_generic`。`--disable-initd` 和 `--without-systemdsystemunitdir`
  保证**没有安装 init 脚本或 systemd unit** (已核验: 系统中无 `ethercat*.service`，无 `/etc/init.d/ethercat`，
  无 `/etc/sysconfig/ethercat`；只有 `/opt/etherlab/sbin/ethercatctl` 和 `/opt/etherlab/etc/ethercat.conf`，**不要用它们**)。
- 安装结果: `/opt/etherlab/{bin/ethercat, lib/libethercat.so.1.2.0, include/ecrt.h, ...}`；
  内核模块 `/lib/modules/6.18.60-current-rockchip64/ethercat/{master/ec_master.ko, devices/ec_generic.ko, examples/mini/ec_mini.ko}`。
  `modinfo ec_master`: `version 1.6.14`, `vermagic 6.18.60-current-rockchip64 SMP preempt mod_unload aarch64` [本次实测]。
  `ec_mini.ko` 是 IgH 自带的示例模块，被一起构建安装了，从未加载，可忽略。
- 唯一警告: `warning: the compiler differs from the one used to build the kernel` (内核由 Debian
  `aarch64-linux-gnu-gcc 14.2.0` 构建，板上是 Ubuntu `gcc 15.2.0`)。vermagic 一致，模块加载和运行正常，
  但这是一个潜在风险 [推断]；板上无 `gcc-14` 可用来消除它。
- 源码树 `git status` 干净 (没有本地修改)。

## 3. IgH 是否有 RK3588 stmmac/dwmac 的 native 驱动? —— **没有** (只报告, 未加载任何 native 驱动)

- end0: `driver st_gmac`, `bus-info fe1c0000.ethernet`, DT compatible `"rockchip,rk3588-gmac", "snps,dwmac-4.20a"`，
  由 `rk_gmac-dwmac` platform 驱动绑定 [本次实测, 只读查询]。
- IgH 1.6.14 的 `devices/stmmac/` 只有 stmmac **核心** (dwmac4/dwmac1000/dwxgmac2 …) 的 6.1 / 6.4 / 6.12 版本，
  glue 只有 `stmmac_pci` 和 `dwmac-intel`; configure 只提供 `--enable-stmmac-pci` / `--enable-dwmac-intel`
  (`configure.ac:723-769`)。**没有** `stmmac_platform` 也没有 `dwmac-rk` glue，也没有 6.18 版本。
- `stable-1.7` (a46add72) 增加了 stmmac 核心的 6.18 版本 (53 个 `*-6.18-orig.*` 文件)，但
  `devices/stmmac/Kbuild.in:95-109` 仍然只构建 `ec_dwmac-intel.o` 和 `ec_stmmac-pci.o` —— 依然没有 Rockchip/platform 驱动。
- 其他 native 驱动在 1.6.14 中的内核版本: igb ≤6.12 (+6.8), igc ≤6.12, r8169 ≤6.12, e1000e ≤6.12, genet ≤6.12, macb 仅 6.18 (RPi5)；
  在 stable-1.7 中 igb/igc/r8169/e1000e/genet/stmmac 都有 6.18 版本。
- 运行中内核 `CONFIG_STMMAC_ETH=y`, `CONFIG_STMMAC_PLATFORM=y`, `CONFIG_DWMAC_ROCKCHIP=y` (**内建**，不是模块)，
  而 end0 又是板上唯一的有线网口并承载 SSH。

结论与后续路线 [推断, 未验证]:
1. 现阶段只能用 `ec_generic` (经由 packet socket 走普通内核网络栈)。
2. 若要在 RK3588 GMAC 上用 native 驱动，需要: (a) 基于 stable-1.7 的 6.18 stmmac 核心，自行移植
   上游 `stmmac_platform.c` + `dwmac-rk.c` 到 IgH 的 "-ethercat" 改造方式 (工作量中到大，无现成上游方案，网上也没找到成熟的公开移植);
   (b) 重编内核，把 `STMMAC_ETH/STMMAC_PLATFORM/DWMAC_ROCKCHIP` 改为 `=m`，以便释放原驱动;
   (c) 加一块管理用网卡 (USB/PCIe)，否则 SSH 会断。
3. 更现实的方案: 加一块 IgH 支持的 PCIe 网卡 (例如 Intel i210 → `igb`，stable-1.7 有 6.18 版本) 专供 EtherCAT，或继续用
   `ec_generic` + PREEMPT_RT。

## 4. 网络与模块加载 (只在 veth 上) [本次实测]

脚本 (LubanCat `/root/ecat/`，PC 镜像 `E:\C2000\ecat_master\lubancat\igh\`):

| 脚本 | 作用 |
|---|---|
| `igh_netns_up.sh` | 建 netns `ecigh`，veth `ecmi0` (root ns, 02:00:00:00:10:01) ↔ `ecsi0` (ecigh 内, 02:00:00:00:10:02)；link up 之前关 IPv6 + `addrgenmode none`；不配 IP |
| `igh_load.sh` | 安全检查 (ecmi0 存在、是 veth、MAC 正确、该 MAC 全系统唯一) 后 `modprobe ec_master main_devices=02:00:00:00:10:01; modprobe ec_generic` |
| `igh_unload.sh` | `rmmod ec_generic; rmmod ec_master` |
| `igh_netns_down.sh` | 先卸载模块 (若已加载)，再删 veth 和 netns |
| `igh_reflect.sh on\|off\|status` | 可选: 在 `ecsi0` ingress 上用 `tc mirred` 把 0x88A4 帧原样打回，模拟"没有从站的线路" (0 slaves，无超时告警) |
| `rootcg.sh <cmd>` | 把进程移入 cgroup v2 根组后 exec (见 §5.3) |

本次完整执行了 `igh_netns_down.sh → igh_netns_up.sh → igh_load.sh`，同时在 end0 上 `tcpdump -p` (非混杂) 监听 `ether proto 0x88a4`:

```
ec_master: EtherCAT: Master driver 1.6.14 1.6.14
EtherCAT: 1 master waiting for devices.
ec_generic: EtherCAT master generic Ethernet device module 1.6.14 1.6.14
EtherCAT: Accepting 02:00:00:00:10:01 as main device for master 0.
ec_generic: Binding socket to interface 5 (ecmi0).
EtherCAT 0: Starting EtherCAT-IDLE thread.
EtherCAT 0: Link state of ecm0 changed to UP.
```
- dmesg 无 oops / BUG / call trace / EtherCAT ERROR。end0 上捕获 **0** 个 0x88A4 帧；end0 `promiscuity 0`；
  `ip -d link show end0` 与加载前的快照 (`logs/end0_before.txt`) 一致。
- `ethercat master`: `Phase: Idle`, `Slaves: 0`, `Main: 02:00:00:00:10:01 (attached)`, `Link: UP`, `Tx errors: 0`。
- `ethercat slaves`: 无输出，返回码 0 (0 个从站)。
- 没有应答方时 master 每秒打印 `EtherCAT WARNING 0: 125 datagrams TIMED OUT!` —— 这是 veth 对端无人应答时的**预期行为**，不是故障。
  (`igh_reflect.sh on` 后此告警消失，Tx/Rx 帧数相等。)

**当前留下的状态**: 模块已加载、绑定 ecmi0、link UP、**reflector 关闭** (`ecsi0` 上无 tc qdisc)，供后续的软件 ESC 模拟器使用。

安全相关的源码事实 (IgH 1.6.14):
- `ec_generic` 只在**加载时**遍历 `init_net` (root netns) 中所有 `ARPHRD_ETHER` 设备并逐个 offer (`devices/generic.c:441-459`)；
  只有被 `ec_master` 接受的设备才会创建 `PF_PACKET`/`ETH_P_ETHERCAT` socket 并 bind (`devices/generic.c:280-282`, `225-248`)。
  所以 end0 只会被 offer 一次然后被拒绝，不会被打开。也因此: veth 必须在加载 `ec_generic` **之前**存在，master 端必须在 root netns。
- `ecdev_offer()` 在 MAC 相等 **或配置的 MAC 是广播地址** 时接受设备 (`master/module.c:501-503`)。
  **绝不能**用 `main_devices=ff:ff:ff:ff:ff:ff`，否则可能抢到 end0。
- `devices/generic.c` 没有注册 netdevice notifier (grep 无 `register_netdevice_notifier`)，所以不能在 `ec_generic` 加载时删除 ecmi0；
  `igh_netns_down.sh` 先卸载模块再删 veth。

## 5. 用户态测试程序 `igh_app`

源码: `/root/ecat/igh_app/igh_app.c` (镜像 `E:\C2000\ecat_master\lubancat\igh\igh_app\`)，`make` 即可
(链接 `/opt/etherlab/lib/libethercat.so`，带 rpath)。本次重新构建 (`-Wall -Wextra` 无警告) [本次实测]。

### 5.1 功能
- `ecrt_request_master` → `ecrt_master_create_domain` → `ecrt_master_slave_config(alias, pos, vendor, product)`
  → `ecrt_slave_config_pdos` (SM2 ← RxPDO, SM3 ← TxPDO) → `ecrt_slave_config_reg_pdo_entry` → (可选 `ecrt_slave_config_dc`) → `ecrt_master_activate`。
- 周期任务: `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)`；每周期 `receive → domain_process → 写输出 → (DC 同步) → domain_queue → send`。
- 每秒打印: WKC (当前/最小/最大/非 COMPLETE 次数)、domain wc_state、master 响应从站数/AL 状态、slave config 状态、
  所有输入值、输出值、唤醒延迟 min/avg/max、执行时间、超周期次数。状态变化时立即打印。
- 输出数据: `out[k] = cycle + k` (截断到条目位宽)，便于在模拟器端核对。

### 5.2 命令行
```
igh_app --product <u32> [options]
  -p/--product, -V/--vendor (默认 0x00000000), -a/--alias, -s/--position, -m/--master
  --rxpdo 0x1600  --txpdo 0x1A00  --sm-out 2  --sm-in 3
  -o/--out 0x7000:1:16,0x7000:2:16    (idx:sub[:bits], bits ∈ 1/8/16/32/64, 最多 16 个)
  -i/--in  0x6000:1:16,0x6000:2:16
  --no-out / --no-in / --no-pdo-config (使用 SII/CoE 的映射)
  -t/--period-us 1000  -d/--duration <s>  -P/--prio <1..99>  -c/--cpu <n>
  --dc <AssignActivate> (如 0x0300)  --dc-shift <ns>  --no-idle (运行期间 /dev/cpu_dma_latency=0)
```
例: `/root/ecat/rootcg.sh /root/ecat/igh_app/igh_app -p 0x12345678 -P 80 -c 7 -d 10`

### 5.3 SCHED_FIFO 与 cgroup
内核 `CONFIG_RT_GROUP_SCHED=y` + cgroup v2 (cpu 控制器已启用)：ssh 会话所在的 `user.slice/.../session-N.scope` 没有 RT 带宽，
`sched_setscheduler(SCHED_FIFO)` 返回 EPERM (本次实测 `cyclictest -p 90` 直接运行报 "Unable to change scheduling policy!")。
`rootcg.sh` 把进程写入 `/sys/fs/cgroup/cgroup.procs` (根组) 后 exec，只影响该进程，不改持久配置。

### 5.4 冒烟测试 (veth + reflector，无从站)
| 运行 | 调度 | 结果 |
|---|---|---|
| 前次: `-p 0x12345678 -d 5` (`logs/igh_app_smoke_reflector.log`) | SCHED_OTHER (FIFO 被 EPERM) | 5000 周期，0 超周期，唤醒延迟 max 492 µs |
| 前次: FIFO 80, CPU7, 10 s (`logs/igh_app_smoke_fifo_cpu7.log`) | SCHED_FIFO | 10000 周期，0 超周期，每秒 max 20-29 µs |
| **本次**: `rootcg.sh igh_app -p 0x12345678 -d 5 -P 80 -c 7` (`logs/igh_app_smoke2_reflector_fifo_cpu7.log`) | SCHED_FIFO | 5000 周期，0 超周期，唤醒延迟 avg 12.4 µs / max 31.8 µs，周期执行时间 max 55 µs |

所有运行: domain 8 字节 (out 偏移 0/2，in 偏移 4/6)，LRW 期望 WKC=3，实际 WKC=0 (`ZERO`)，`0 slave(s) responding, link up`，
slave 0:0 offline —— 没有从站时这正是预期结果。master Tx/Rx 帧计数同步增长 (reflector 打回)。同时 end0 上 0 个 0x88A4 帧。
激活时出现一次 `1 datagram UNMATCHED!`: reflector 打回了 IDLE→OP 切换前发出的帧，无害。
**与真实从站 / 模拟器的通信尚未测试** (留给后续任务)。

## 6. 调度抖动测量 (非 RT 的 PREEMPT 内核，仅供参考) [本次实测]

环境: 6.18.60 `CONFIG_PREEMPT=y`, 无 `PREEMPT_RT`, `HZ=250`, `CONFIG_NO_HZ_IDLE`, cpufreq `ondemand`，CPU0-3 = Cortex-A55 (≤1.8 GHz)，
CPU4-7 = Cortex-A76 (≤2.4 GHz)；cpuidle 状态 WFI (1 µs) 与 cpu-sleep (220 µs 退出延迟)；KDE 桌面在运行。
脚本 `igh/cyclictest/run_ct.sh` (经 `rootcg.sh` 运行；cyclictest 2.80 默认在运行期间把 `/dev/cpu_dma_latency` 置 0，`--laptop` 除外)。
命令 `cyclictest -m -p 90 -i 1000 -l 20000 -t1 [-a N] -q -h 2000`，每项 20000 个样本 (20 s)，单位 µs:

| 场景 | min | avg | p50 | p99 | p99.9 | max | >100 µs | >200 µs |
|---|---|---|---|---|---|---|---|---|
| 空闲，不绑核 | 5 | 25 | 28 | 58 | 75 | **526** | 11 | 5 |
| 空闲，`-a 7` (A76) | 5 | 26 | 27 | 44 | 69 | **597** | 6 | 2 |
| 空闲，`-a 3` (A55) | 5 | 19 | 12 | 64 | 85 | **714** | 15 | 6 |
| 空闲，`-a 7 --laptop` (允许深度 idle) | 5 | 19 | 15 | 66 | 92 | **620** | 18 | 7 |
| hackbench 负载，不绑核 | 4 | 19 | 19 | 27 | 36 | 180 | 1 | 0 |
| hackbench 负载，`-a 7` | 20 | 35 | 34 | 53 | 89 | 121 | 8 | 0 |

(负载: `hackbench -s 512 -l 1000000 -g 8 -f 10`，纯本地 socket 通信，无网络流量。)
前一次尝试的同参数测量 (`igh/cyclictest/r1_prev_attempt/`，未记录确切命令行和负载方式) 得到: 不绑核 max 497 µs，
`-a 7` max 29 µs (60 s 运行 max 143 µs)，`-a 3` max 572 µs —— 说明 500-700 µs 级的尖峰是**稀有且不稳定出现**的 (每 20000 次中 0-7 次)。

解读:
- 99.9% 的唤醒延迟 < 100 µs，但 max 达 0.5-0.7 ms，在 1 ms 周期下已经接近吃掉整个周期。这个内核**不适合**作硬实时 EtherCAT 主站，
  只适合功能测试。
- 尖峰在空闲时出现、在满负载时消失 (max 121-180 µs)。推测原因是 CPU 退出 idle/调频 (`ondemand` 在 408 MHz-2.4 GHz 间切换) 或
  其他核心上的桌面活动导致的锁/中断延迟 [推断, 未验证: 本次没有修改 governor 来做对照，因为那属于更改系统设置]。

## 7. RT 调优建议 [推断, 未在本板验证]

当前内核的限制 (已从 `/boot/config-6.18.60-current-rockchip64` 读出): `# CONFIG_PREEMPT_RT is not set`,
`# CONFIG_CPU_ISOLATION is not set` (→ **`isolcpus=` 启动参数在此内核上无效**), `# CONFIG_NO_HZ_FULL is not set`,
无 `CONFIG_RCU_NOCB_CPU`, `CONFIG_RT_GROUP_SCHED=y`, `CONFIG_HZ=250`。好消息: `CONFIG_ARCH_SUPPORTS_RT=y`, `CONFIG_EXPERT=y`，
PREEMPT_RT 自 6.12 起已进主线，6.18 无需额外 RT 补丁。

1. **重编 Armbian rockchip64 `current` (6.18) 内核** (Armbian build 框架，`BOARD=lubancat-4 BRANCH=current`；本系统构建自 armbian/build `c24ea08f8`)：
   用 `KERNEL_CONFIGURE=yes` 进 menuconfig 或在 `userpatches/` 中放修改过的 `linux-rockchip64-current.config`
   (具体变量名需对照当时的 Armbian build 文档确认；网上提到的 `RT_KERNEL=yes` 只在 TI 平台的 PR 中出现过，未确认 rockchip64 支持)。建议选项:
   - `CONFIG_PREEMPT_RT=y` (General setup → Preemption Model → Fully Preemptible Kernel (Real-Time))
   - `CONFIG_CPU_ISOLATION=y`, `CONFIG_NO_HZ_FULL=y`, `CONFIG_RCU_NOCB_CPU=y`
   - `CONFIG_HZ_1000=y` (可选), `CONFIG_CPU_FREQ_DEFAULT_GOV_PERFORMANCE=y`
   - `# CONFIG_RT_GROUP_SCHED is not set` (或保留但给 RT 进程配好 cgroup)，免去 `rootcg.sh`
   - 若将来要做 native stmmac 驱动: `CONFIG_STMMAC_ETH=m`, `CONFIG_STMMAC_PLATFORM=m`, `CONFIG_DWMAC_ROCKCHIP=m`
   - 重编内核后 IgH 模块也要针对新内核头文件重新构建。
2. **启动参数** (需要上述内核): 把一个 A76 核 (如 CPU7) 留给 EtherCAT: `isolcpus=domain,managed_irq,7 nohz_full=7 rcu_nocbs=7 irqaffinity=0-6`；
   可选 `cpuidle.off=1` 或运行期间用 `/dev/cpu_dma_latency` (igh_app `--no-idle`) 禁止 220 µs 退出延迟的 cpu-sleep 状态。
3. **IRQ 亲和**: 目前 end0 的两个 IRQ (52, 53) `smp_affinity_list=0-7`，实际都落在 CPU0；PREEMPT_RT 下它们会成为 `irq/52-end0` 线程。
   若 EtherCAT 走 end0 (或专用网卡)，把该网卡的 IRQ 和其 IRQ 线程绑到与周期任务相同或相邻的隔离核，并提高 IRQ 线程 FIFO 优先级 (高于应用)；
   管理网卡的 IRQ 留在 CPU0-3。
4. **运行时** (无需重编内核即可尝试，但会改变系统设置，故本次未做): cpufreq governor 设为 `performance`，关闭 KDE 桌面 / krdpserver 等，
   应用 `mlockall` + SCHED_FIFO + 绑定 A76 核 (igh_app 已支持 `-P -c --no-idle`)。
5. 实时 EtherCAT 还需要专用网口: end0 是唯一的有线口且承载 SSH，`ec_generic` 走普通网络栈 (packet socket)，延迟和抖动都高于 native 驱动。

## 8. 局限 / 注意事项
- 只在 veth 上测试过，**未连接任何真实或模拟从站**；WKC/PDO 数据交换、状态机 (INIT→OP)、DC 功能都未验证。
- `devices/generic.c` 与 `master/*.c` 中没有 `dev_set_promiscuity`/`IFF_PROMISC`，dmesg 中也没有 ecmi0 进入混杂模式的记录；end0 未被触碰。PC 上没有运行任何 C2000 工具。
- 模块是用与内核不同的 gcc 主版本编译的 (15.2 vs 14.2)。
- veth 上的时序 (软件转发) 与真实网卡完全不同，不能代表真实线路的延迟。
- `ethercatctl` / `ethercat.conf` 已安装在 `/opt/etherlab` 下但**不应使用** (它会按配置的 MAC/接口加载模块)；请用 `igh_load.sh`。

## 9. 给下一个 (模拟器) 任务的提示
- 模拟器应在 `ip netns exec ecigh ...` 中打开 `ecsi0` 的 raw socket (`ETH_P_ALL` 或 0x88A4)，处理帧后从 `ecsi0` 发回。
- 确认 `igh_reflect.sh status` 显示 `ecsi0` 上**没有** ingress filter (当前已关闭)；如果 reflector 开着，原帧和模拟器的回复会同时回到 master
  (推断: 内核收包路径中 ETH_P_ALL packet tap 先于 tc ingress 执行，未实测)。
- 用 `igh_app -p <product> [-o ... -i ...]` 作为主站应用，并用 `ethercat slaves`, `ethercat pdos`, `ethercat sii_read` 等观察。
- 若要重新开始: `igh_netns_down.sh && igh_netns_up.sh && igh_load.sh`。

## 10. 文件
PC `E:\C2000\ecat_master\lubancat\`:
- `README_igh.md` (本文件)
- `igh\igh_netns_up.sh`, `igh_netns_down.sh`, `igh_load.sh`, `igh_unload.sh`, `igh_reflect.sh`, `rootcg.sh` (与 LubanCat `/root/ecat/` 下同名文件一致)
- `igh\igh_app\igh_app.c`, `Makefile`
- `igh\cyclictest\run_ct.sh`, `r2\*.txt` (本次结果, 含直方图), `r1_prev_attempt\*.txt` (前次结果)
- `igh\logs\` 构建日志 (bootstrap/configure/make/modules/install/modules_install)、冒烟测试日志、end0/ecsi0 抓包日志、`end0_before.txt`

LubanCat `/root/ecat/`: `igh/` (源码 + 构建树, 1.6.14), `igh_app/`, `cyclictest/`, `cap/` (pcap), `*.log`, 以上脚本。
安装位置: `/opt/etherlab`, `/lib/modules/6.18.60-current-rockchip64/ethercat/`。没有开机自启项。

## 11. 交叉验证结果 (2026-12-09, 另一个 agent 独立复现)

本次以 IgH 主站对软件 ESC 模拟器 esc_sim (见 README_soem_sim.md) 做了端到端测试, 时间约 04:54-05:11。
所有新日志写在 LubanCat `/root/ecat/xval/logs/` (PC 镜像 `xval\logs\`)。
esc_sim 在 netns `ecigh` 里绑定 `ecsi0`, 用 `xval\xval_igh_sim.sh start NAME -n N` 启动; ecsi0 上的 reflector 开着时, 这个脚本拒绝启动。

### 11.1 对原报告的抽查 (只读)

| 原结论 | 本次结果 |
|---|---|
| IgH 1.6.14, commit 52bd04b0, 树干净 | `git describe` = 1.6.14; HEAD `52bd04b0d51ca56cead61a931f02580bf040dfd9`; `git status --short` 0 行 |
| 模块 version / vermagic | `modinfo ec_master`: version 1.6.14, vermagic `6.18.60-current-rockchip64 SMP preempt mod_unload aarch64` |
| 6.18.57+ 的 kernel_bind 修复 | devices/generic.c:244 有 `LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 57)` |
| `ecdev_offer` 在配置的 MAC 是广播地址时也接受设备 | master/module.c:501-503 确实如此 |
| 只绑定 ecmi0 | `/sys/module/ec_master/parameters/main_devices` = 02:00:00:00:10:01; `ethercat master` 显示 Main 02:00:00:00:10:01 (attached) |
| 没有开机自启 | `/etc/systemd/system` 与 `/etc/init.d` 下都没有 ethercat 项 |
| reflector 关着, master 健康 | `igh_reflect.sh status`: ecsi0 上只有 `noqueue`; master Idle, link UP, Tx errors 0 |

没有重做: 构建/安装、cyclictest (§6)、native 驱动调查 (§3)。

### 11.2 IgH 对 esc_sim (-n 2) 的第一次运行: 两者不一致 → 修改了模拟器

- 第一次用原样的 esc_sim: IgH 扫描到 2 个从站, 名字和 SII 都对, 但 INIT→PREOP 被拒绝。dmesg 原文:
  `Failed to set PREOP state, slave refused state change (INIT + ERROR)` / `AL status message 0x0016: "Invalid mailbox configuration"`
  `ethercat slaves` 显示两个从站都是 `INIT  E`。
- 原因在模拟器一侧: 它的 SII 声明了 mailbox SM, 但 mailbox protocols 字是 0。
  IgH 对这种从站不配置 SM0/SM1 (master/fsm_slave_config.c:444-454), 而模拟器在 INIT→PREOP 时一定要检查 SM0/SM1。
  完整分析和修改见 README_soem_sim.md §11.3。IgH 的设置 (模块参数、netns、reflector) 没有问题, 也没有改动。
- esc_sim 修改后 (`-M` 可恢复旧的严格行为, 实测 `-M` 下仍会得到同样的 0x0016), 以下全部通过。

### 11.3 IgH + esc_sim (-n 2), 修改后 [本次实测]

1. 模拟器启动后约 0.1 s, IgH 重新扫描 (72 ms), dmesg 显示 `Using slave 0 as DC reference clock`、`Slave states on main device: PREOP`。
2. `ethercat slaves -v` (`xval\logs\igh_slaves.log`):
   - 两个从站都是 PREOP, Vendor 0x00000000, Product 0x00ec5100, Rev 0x00010000, Serial 1/2;
   - `Distributed clocks: yes, 64 bit`;
   - DC system time transmission delay 0 ns / **460 ns** (与 SOEM 算出的 Delay 相同);
   - 端口表: 从站 0 的端口 1 open, Diff 920 ns (= 2×460); 从站 1 的端口 1 closed;
   - Group ESC_SIM, Order ESC-SIM-2x16, Device name "ESC_SIM slave"。
3. `ethercat sii_read -p0 -v` (`xval\logs\igh_sii_read_p0_v.log`): 头部 8 个字以及 STRINGS/General/FMMU/SyncM/TXPDO/RXPDO 各类别都解析正确。
   `ethercat sii_read -p1` 读出的原始 350 字节, 与 SOEM `eepromtool ecm0 2 -r` 读出的 4 KB dump 的前 350 字节逐字节相同 (`cmp`)。
4. `ethercat pdos`: 两个从站的 SM0 0x1000/128 ctrl 0x26、SM1 0x1080/128 0x22、SM2 0x1100/4 0x64 (RxPDO 0x1600: 0x7000:01 Out1 / 0x7000:02 Out2)、SM3 0x1180/4 0x20 (TxPDO 0x1a00: 0x6000:01 Counter / 0x6000:02 Echo Out1)。
5. `ethercat reg_read` (`xval\logs\igh_pdos_regs.log`, PREOP):
   - 0x0000 = `04 03 00 00 08 08 08 0f 0c 01 00 00`;
   - 站地址 0x0001/0x0002 (IgH 按位置 +1 分配, SOEM 用 0x1001/0x1002);
   - DL status 0x5A33 / 0x5613;
   - AL status 0x0002, AL code 0;
   - EEPROM status 0x00C0;
   - SM0/SM1 未使能。
6. `igh_app -p 0x00EC5100 -n 2 --sim-check -d 20 -P 80 -c 7` (经 `rootcg.sh`; `xval\logs\igh_app_n2_20s.log`):
   - 从站 0:0 在 0.081 s、0:1 在 0.106 s 到 OP;
   - 从 0.104 s 起 domain WKC 6 COMPLETE (dmesg: expected working counter 6, LRW 16 字节);
   - 20000 个周期, 0 次超周期, 唤醒延迟 avg 10.1 µs / max 26.9 µs;
   - 只有第一秒有 103 个不完整周期 (启动阶段), 之后每秒 `!COMPLETE 0`;
   - **sim-check: 两个从站分别检查了 19897 / 19895 个周期, Counter 错误 0, Echo 错误 0, Echo 全部滞后 2 个应用周期** (输出在第 N 周期写, 第 N+1 周期的 LRW 送到从站, 第 N+2 周期读到回显);
   - 运行中 (`xval\logs\igh_during_run.log`):
     - `ethercat domains` = WorkingCounter 6/6;
     - FMMU0 逻辑 0x0/4 字节 → 物理 0x1100 (写), FMMU1 → 0x1180 (读);
     - SM0/SM1 以长度 0、enable 0 写入 (与 master/sync.c:96-100 一致);
     - 从站 1 的 0x0928 (system time delay) = 0x1CC = 460 ns, 由 IgH 写入;
     - 0x0920 (offset) 也由 IgH 写入。
7. DC: `--dc 0x0300 -d 10` (`xval\logs\igh_app_n2_dc_10s.log`, `igh_dc_regs.log`):
   - 0x0980 = `00 03`, 0x09A0 = 1000000 ns, 0x0984 = 0x01 (SYNC0 激活), 0x098E = 0x01;
   - reference clock = slave 0;
   - 两个从站约 2.06 s 后才进 OP (不配 DC 时约 0.1 s; 推断是 IgH 在 DC 配置阶段等待, 具体原因没有查); 之后 WKC 6, sim-check 0 错误;
   - 激活时 dmesg 有一次 `1 datagram UNMATCHED!`, 与 §5.4 的现象相同;
   - 注意: 模拟器的时间控制环很粗糙, 所以 0x092C (1652 ns / 500 ns) 不代表真实 ESC 的值。
8. ecmi0 上全程抓包 (`xval\pcap\igh_ecmi0.pcap`, 244913 帧, 包括没有模拟器时的空闲期), 用 `pcap_rtt.py` 分析:
   - 74142 对请求/应答, 正好等于 master 统计的 Rx frames 74142;
   - 请求→应答 max 469 µs, 没有超过 1 ms 的;
   - LRW 应答的 WKC 分布 {0: 2270, 3: 6022, 6: 37708}:
     - WKC 0 是激活后、从站还没到 SAFEOP 时的帧, 绝大部分来自 DC 运行开头那 2 s;
     - WKC 3 是下面单从站测试的帧;
     - 两者都符合预期。

### 11.4 失配测试

| 组合 | IgH 的表现 |
|---|---|
| `esc_sim -n 3`, `igh_app -n 2 --sim-check -d 10` (`xval\logs\igh_mismatch_n3.log`) | `ethercat slaves` 列出 3 个从站 (PREOP)。master: `3 slave(s) responding, AL states 0x0a`。被配置的 0:0、0:1 到 OP, 未配置的 0:2 留在 PREOP (dmesg `Slave states on main device: PREOP, OP`)。domain WKC 6 COMPLETE, 10000 周期, sim-check 0 错误。**IgH 不会因为多出一个从站而报错**, 应用只能从 `slaves_responding` 看出来 |
| `esc_sim -n 1`, `igh_app -n 2 --sim-check -d 6` (`xval\logs\igh_mismatch_n1.log`) | `1 slave(s) responding`; slave 0:1 一直是 `offline, AL state 0x00`; 0:0 到 OP; domain 每个周期都是 `WKC 3 INCOMPLETE` (期望 6)。sim-check 只检查 COMPLETE 的周期, 所以检查了 0 个周期 |

结论: 两个主站对失配的反应都合理, 但都不会把"从站数和应用预期不同"当作错误:
- SOEM 自动配置实际存在的全部从站;
- IgH 只配置应用要求的从站, 多出来的留在 PREOP, 缺的显示 offline/WKC 不完整。

CM 端主站应在应用层自己检查从站数和身份。SOEM 一侧的结果见 README_soem_sim.md §11.4。

### 11.5 对 igh_app 的修改 (向后兼容)

`igh_app.c` 新增两个选项 (§5.2 的命令行里没有列出):
- `-n/--count N`: 配置 position..position+N-1 共 N 个相同的从站。第 s 个从站的输出 = 周期计数 + k + 0x1000×s。
- `--sim-check`: 在 WKC COMPLETE 且从站 operational 的周期里检查: in[0] 每周期 +1, in[1] 等于若干周期前写出的 out[0]。结束时打印每个从站的错误数和滞后周期直方图。

默认行为不变 (count 1, 不检查)。其他说明:
- 修改前的源码备份在 `/root/ecat/xval/igh_app.c.orig_before_xval`;
- `make` (-Wall -Wextra) 没有警告;
- md5 `ccfa2de6f7e9b34b00f8685be9dec149`, PC 与 LubanCat 一致。

### 11.6 安全与收尾状态

- end0 守护: 04:54-05:11 在 end0 上运行 `tcpdump -p` (非混杂, 只读, 过滤 `ether proto 0x88a4`), 时段覆盖全部 IgH 测试和 SOEM 第 2 轮。结果 **0 个包** (`xval\pcap\end0_88a4_guard.pcap` 只有文件头)。
  `ip -d link show end0` 测试前后完全相同。
- 我启动的 esc_sim、tcpdump、igh_app 进程都已停止。
- IgH 模块仍然加载, 状态健康: Idle, link UP, Tx errors 0。
  因为模拟器已经停了, 现在是 0 个从站, dmesg 又会每秒打印 `datagrams TIMED OUT`。这与原 agent 留下的状态相同, 属于预期。
- reflector 仍是关闭的。netns `ecigh`/`ecsim` 和它们的 veth 都没有拆除。
- dmesg 里的 `EtherCAT ERROR` 都可以解释:
  - 修改前的 0x0016;
  - 用 `-M` 故意复现的 0x0016;
  - 两次 `Failed to receive AL state datagram: Datagram timed out`, 发生在有从站时停掉模拟器的那一刻。
  没有 oops / BUG / call trace。

### 11.7 仍未验证

- 只对软件模拟器测试, 没有接任何真实 ESC。模拟器没有 mailbox 协议, 所以 IgH 的 CoE/SDO 路径没有测到。
- DC 只验证了寄存器配置和 SYNC0 激活流程, 没有真实的 SYNC 脉冲和时钟漂移。
- 原报告的推断项 (RT 调优、native 驱动工作量、reflector 与 ETH_P_ALL socket 的冲突) 本次也没有验证。
