# SOEM v2.0.1 + 软件 ESC 模拟器 (esc_sim) — LubanCat 端到端验证

日期: 2026-12-09。平台: LubanCat-4 (RK3588S, kernel 6.18.60-current-rockchip64, PREEMPT 非 RT)。
SOEM: tag v2.0.1 (commit 49fc34923b97), 位于 `/root/ecat/soem`, 未做任何修改。

## 1. 结论 (都是实际运行并观察到的)

- SOEM 通过 veth 对 (`ecm0` ⇄ netns `ecsim` 里的 `ecs0`) 与 `esc_sim` 模拟的 2 个 ESC 端到端工作:
  - `slaveinfo ecm0 -map`: 2 个从站, 名字 `ESC_SIM slave`, Output/Input 各 32 bit, PDO 映射 (0x1600 / 0x1A00) 正确,
    `Has DC: 1`, Delay 0 / 460 ns, Activeports 1.1.0.0 / 1.0.0.0, Calculated workcounter 6, 两者都到 SAFEOP。
  - `simple_ng ecm0`: 10000 个周期 (约 55 s 处于 OP), 每个周期 WKC = 6 (输出里 0 行 "wrong"), Counter 每周期 +1。
  - `ec_sample ecm0 1000`: 1 ms 周期, 约 101 s 处于 OP, 打印的每一行 Wck = 6, DC 同步 PI 环 `dt` 在几 µs 内, 无 ERROR/WARNING。
  - 自写检查程序 `sim_check -t 30 -x`: 30000 个 1 ms 周期, WKC/Counter/Echo 错误全部为 0; 另外 41 项检查全部 PASS
    (SII busy/写/回读/reload/CRC, 非法状态转换+ACK, Device Identification, mailbox error 回复, NOP/APRW/FPRW/BRW/ARMW,
    位对齐 FMMU, R/W offset, `ecx_dcsync0`, 端口环回控制, SM watchdog 超时与恢复)。
  - NotLRW 变体 (`esc_sim -L`, SOEM 改用 LRD+LWR): 10000 周期 0 错误。5 从站 + 4 字节 EEPROM 读: WKC 15, 延时 0/460/920/1380/1840 ns。
- 黄金参考 pcap (在 `ecm0` 上抓, 双向): `pcap/soem_slaveinfo_map.pcap`, `pcap/soem_simple_ng.pcap`, `pcap/sim_check_x.pcap`。
- RTT (信息性): 默认调度 min/avg/max ≈ 45/150/550 µs; 绑核 + SCHED_FIFO ≈ 11/52/125 µs; 模拟器 busy-poll ≈ 7/11/29 µs。
  模拟器自身处理一帧平均约 1 µs, 延迟主要来自 Linux 唤醒/调度。
- 全程只用 veth + netns, 没有在 end0 上发过任何帧; 没有改 end0 配置; 没有设置任何开机自启。

## 2. 文件

PC 镜像 `E:\C2000\ecat_master\lubancat\` ⇄ LubanCat `/root/ecat/` (md5 已核对一致):

| PC | LubanCat | 说明 |
|---|---|---|
| `esc_sim\{esc.h,esc.c,sii.c,main.c,Makefile}` | `/root/ecat/esc_sim/` | 模拟器源码 (C, 无外部依赖), 二进制 `/root/ecat/esc_sim/esc_sim` |
| `esc_sim\sii_slave2_dump.bin` | `/root/ecat/esc_sim/sii_slave2.bin` | 用 SOEM `eepromtool ecm0 2 -r` 读回的 4 KB SII 镜像 |
| `soem_test\{sim_check.c,Makefile}` | `/root/ecat/soem_test/` | 基于 SOEM 的端到端检查程序 (链接未修改的 `libsoem.a`) |
| `netns_up.sh`, `netns_down.sh` | `/root/ecat/` | 建/拆测试网络 (幂等) |
| `sim_start.sh`, `sim_stop.sh` | `/root/ecat/` | 后台启动/停止 esc_sim (pid 文件 `/root/ecat/esc_sim.pid`, 日志 `/root/ecat/logs/esc_sim.log`) |
| `cap_run.sh` | `/root/ecat/` | 在 ecm0 上抓 0x88A4 的同时运行一个命令 |
| `pcap\*.pcap` | `/root/ecat/pcap/` | 黄金参考抓包 |
| `logs_soem_sim\*.log` | `/root/ecat/logs/` | 本文引用的测试输出 |

## 3. 测试网络

```sh
/root/ecat/netns_up.sh     # netns ecsim; veth ecm0 (root ns, 02:00:00:00:00:01) <-> ecs0 (ecsim, 02:00:00:00:00:02)
/root/ecat/netns_down.sh   # 先杀掉 netns 里的进程, 再删 veth 和 netns
```

- 两端都在 link up 前 `disable_ipv6=1` + `addrgenmode none`, 不配 IP, 所以内核不会发 RS/DAD/MLD;
  veth 被 NetworkManager 的 85-nm-unmanaged.rules 设为 unmanaged (`nmcli dev` 已确认同类 veth 为 unmanaged)。
- 关掉了 gro/gso/tso/tx/rx offload (只作用于 ecm0/ecs0)。
- SOEM 在 `ecx_setupnic` 里给接口置 IFF_PROMISC 且不复原 (oshw/linux/nicdrv.c:165-167), 所以跑过 SOEM 后 ecm0 显示 PROMISC。只影响 ecm0。
- 当前状态: netns `ecsim` + veth 保持 up (方便其他 agent 使用), 不是持久配置, 重启即消失; 不需要时执行 `netns_down.sh`。
- IgH agent 自己的 netns `ecigh` / `ecmi0` 我没有碰。

## 4. esc_sim

### 4.1 用法

```sh
ip netns exec ecsim /root/ecat/esc_sim/esc_sim -i ecs0 -n 2        # 前台
/root/ecat/sim_start.sh -n 2 [-v]   ...   /root/ecat/sim_stop.sh   # 后台 (SIGINT 时打印统计)
```

| 选项 | 含义 (默认) |
|---|---|
| `-i IF` | 绑定的接口 (必须) |
| `-n N` | 链上 ESC 个数 (2, 最多 64) |
| `-v` / `-vv` | 每个 datagram 一行 trace / 再加寄存器级细节 (SII 读、DC latch 等) |
| `-q` | 不打印 AL 状态变化 |
| `-s SEC` | 每 SEC 秒打印一行统计 |
| `-e US` / `-E US` | SII 读(及 reload) / 写命令的 busy 时间 (300 / 1000 µs) |
| `-4` | 只声明 4 字节 EEPROM 读 (0x0502[6]=0), 默认 8 字节 |
| `-W` | 关闭 OP 下的过程数据 (SM) watchdog 模拟 |
| `-d NS` / `-l NS` | DC 模型: 每个 ESC 的转发延时 (450) / ESC 间链路延时 (10) |
| `-a ALIAS` | SII word 4 写入 station alias (= ALIAS + 位置), 默认 0 |
| `-L` | SII GENERAL 置 NotLRW 标志 (主站必须用 LRD/LWR) |
| `-b` | busy-poll socket (低延迟, 占满一个核) |
| `-p PRIO` / `-c CPU` | SCHED_FIFO 优先级 / 绑核 |
| `-F` | 允许物理网卡 (end0 无论如何都拒绝) |

安全措施: 如果 `/sys/class/net/<IF>/device` 存在 (物理网卡) 就拒绝运行, 除非 `-F`; 接口名为 `end0` 时无条件拒绝。
`sim_check` 同样拒绝物理网卡和 end0。

在 SSH 会话里 `SCHED_FIFO` 会返回 EPERM: 内核 `CONFIG_RT_GROUP_SCHED=y`, 会话所在的 `user.slice/.../session-N.scope`
没有 RT 带宽。测 RTT 时我用了与 IgH agent 的 `rootcg.sh` 相同的运行时做法 (`echo $$ > /sys/fs/cgroup/cgroup.procs` 后再 exec),
只影响该进程, 不改持久配置。

### 4.2 模拟的设备 (每个 ESC 相同, serial 不同)

- ESC 信息: Type 0x04 (IP-core 风格), Rev 0x03, Build 0x0000, 8 FMMU, 8 SM, 8 KB 过程 RAM (0x1000-0x2FFF),
  端口描述 0x0F (port0/1 = MII), features 0x010C (DC, 64 bit, enhanced DC SYNC activation)。
- SII (4 KB = 32 Kbit): word0 = 0x0C80 (PDI 0x80 on-chip bus, 0x0141 = 0x0C), SYNC 脉宽 1000×10 ns, 校验和
  CRC-8 (poly 0x07, init 0xFF, words 0-6) = 0x20; Vendor 0x00000000, Product 0x00EC5100, Rev 0x00010000, Serial = 位置+1;
  bootstrap/standard mailbox 都是 0x1000/128 (master→slave) 与 0x1080/128 (slave→master), mailbox protocols = 0;
  类别 STRINGS("ESC_SIM slave", "ESC_SIM", "ESC-SIM-2x16", "Outputs", "Inputs", "Out1", "Out2", "Counter", "Echo Out1"),
  GENERAL(flags: IdentALSts, 可选 NotLRW), FMMU(outputs, inputs, mailbox state), SYNCM, TXPDO, RXPDO, END。
  读回的镜像已在 PC 上独立解析核对 (CRC、各类别内容)。
- SM 布局: SM0 0x1000/128 ctrl 0x26 (mailbox, ECAT 写), SM1 0x1080/128 ctrl 0x22 (mailbox, ECAT 读),
  SM2 0x1100/4 ctrl 0x64 (3-buffer, ECAT 写, watchdog trigger), SM3 0x1180/4 ctrl 0x20 (3-buffer, ECAT 读)。
- PDO: RxPDO 0x1600 = 0x7000:01 Out1 UINT16, 0x7000:02 Out2 UINT16 (SM2); TxPDO 0x1A00 = 0x6000:01 Counter UINT16,
  0x6000:02 Echo Out1 UINT16 (SM3)。
- "固件": 在 SAFEOP/OP 下, 每当主站读完输入缓冲区 (SM3 最后一个字节被 ECAT 读到), Counter +1 并刷新输入;
  Echo Out1 = 最近一次"已应用"的 Out1。输出只在 OP 下应用 (SAFEOP 下输出处于安全值 0)。
  因此用 LRW 时 Echo 滞后 1 个周期; SOEM 的 blockLRW 模式 (LRD 帧在前、LWR 帧在后) 下滞后 2 个周期。

### 4.3 实现的行为 (寄存器语义依据 Beckhoff ESC Datasheet Section II V3.0 及 ETG.1000/ETG.2010)

- 帧处理: 只处理 EtherCAT 帧类型 1 (其它类型原样转发), 支持 VLAN tag 跳过 (未测试); 整帧先经过 ESC1 的全部 datagram,
  再经过 ESC2…(线形拓扑); 回送时源 MAC 字节0 |= 0x02。每个 ESC 把 (0x0210 & 0x0200) 或进 datagram 的 IRQ 字段。
- 命令: NOP, APRD/APWR/APRW, FPRD/FPWR/FPRW, BRD/BWR/BRW (BRD/BRW 读为按位 OR), LRD/LWR/LRW, ARMW/FRMW。
  自增/广播命令每个 ESC 都把 ADP +1。WKC: 读 +1, 写 +1, RW: 读成功 +1、写成功 +2; 逻辑命令按"每个 ESC 每个 datagram"计
  (任一读 FMMU 命中 +1, 任一写 FMMU 命中 LWR +1 / LRW +2)。RW 命令的写地址加上 0x0108 Physical R/W Offset。
- 寻址: 0x0010 station address (ECAT 可写), 0x0012 alias (ECAT 只读, 首次加载 SII 时取 word 4), 0x0100[24] (=0x0103 bit0) 置位后
  FPxx/FRMW 也可用 alias 匹配。
- FMMU 0x0600+: 读/写使能、activate、逻辑起止位、物理起始位全部按位精确实现 (字节对齐时走 memcpy); LRW 中同一 ESC 先完成所有读,
  再用"本 ESC 收到的数据"完成所有写。
- SyncManager 0x0800+: SM 未使能时存储区可自由访问; 使能但被 PDI 停用 (0x0807[0]=1) 时锁住 (不传数据、不加 WKC);
  只能按方向访问; mailbox 模式下满/空控制访问并维护状态位 3; 起始地址/长度/控制字节只在 SM 未使能时可写;
  "固件"在 INIT 停用全部 SM, PREOP/BOOT 只开 SM0/1, SAFEOP/OP 全开。
- 寄存器写屏蔽: 只读寄存器的 ECAT 写被忽略 (但 WKC 照加), 例如 0x0000-0x000B, 0x0110, 0x0130-0x0135, 0x0140。
- DL control/status: 0x0110 = 0x5A33 (中间 ESC: port0/1 link+open+communication) / 0x5613 (最后一个: port1 closed);
  0x0101 把 port1 强制为 closed (11b) 时, 帧在该 ESC 处环回, 后面的 ESC 不再可见 (已测试)。
- AL 0x0120 → 0x0130/0x0134: INIT/PREOP/BOOT/SAFEOP/OP, 检查 mailbox SM 配置 (0x0016 / BOOT 用 0x0015)、过程数据 SM 配置
  (0x001D / 0x001E), 非法转换 0x0011, 未知状态 0x0012; 错误位只能通过 Error Ind Ack 清除, 有错误且未 ACK 时忽略同级或更高状态请求;
  Device Identification (0x0120 bit5) → 0x0130 bit5, AL status code = 位置+1 (或 alias)。
- SII 接口 0x0500-0x050F: 0x0500/0x0501 (EEPROM 永远归 ECAT), 0x0502 状态 (bit6 = 8 字节读, bit7 = 2 字节地址, busy, 错误位),
  命令 001 read / 010 write (需同帧 write enable, 否则错误位 14) / 100 reload (检查 CRC, 错误时置位 11) / 其它 → 错误位 13;
  busy 期间 0x0502-0x0509 写被忽略, 数据在 busy 结束时才出现在 0x0508; write enable 在下一帧 SOF 自清; SII 写只改内存镜像。
- DC: 写 0x0900 (BWR/FPWR) 锁存各端口接收时间 (端口0 / 端口1 返回时刻), 任何写都锁存 0x0918 (64 bit); 读 0x0910 =
  本地系统时间 − 0x0928 delay; 写 0x0910 作为时间控制环输入 (结果在 0x092C, 符号位按数据手册); 0x0920 offset, 0x0928 delay,
  0x0930 写复位差值; 0x0980/0x0981/0x0990/0x09A0/0x09A4 可写可读, SYNC0 激活后 0x0990 读出"下一个 SYNC0 时刻"。
  时间模型: 本地时间 = CLOCK_MONOTONIC + 每个 ESC 不同的上电偏移 + 漂移校正; 每跳 450+10 ns,
  所以 SOEM 算出的传播延时 = 460 ns × 位置。
- SM watchdog: 0x0400 divider × 0x0420 (默认 100 ms); OP 下 SM2 (ctrl bit6) 超时未写 → SAFEOP+ERR, code 0x001B, 0x0442 计数 +1。
- Mailbox: 没有任何协议; 主站写满 SM0 后, "固件"在 SM1 放一个 mailbox error (type 0, service 0x0001, detail 0x0002
  unsupported protocol; 长度非法时 0x0008); 支持 repeat request/ack 位 (未专门测试)。

## 5. 测试命令与输出摘录

所有命令在 LubanCat 上以 root 执行, 前提是 `netns_up.sh` 已运行、`sim_start.sh -n 2` 已启动模拟器。

### 5.1 slaveinfo (logs_soem_sim/soem_slaveinfo_map.log)

```
/root/ecat/soem/build/samples/slaveinfo/slaveinfo ecm0 -map
2 slaves found and configured.
Calculated workcounter 6
Slave:2
 Name:ESC_SIM slave
 Output size: 32bits
 Input size: 32bits
 State: 4
 Delay: 460[ns]
 Has DC: 1
 DCParentport:1
 Activeports:1.0.0.0
 Configured address: 1002
 Man: 00000000 ID: 00ec5100 Rev: 00010000
 SM0 A:1000 L: 128 F:00010026 Type:1
 SM1 A:1080 L: 128 F:00010022 Type:2
 SM2 A:1100 L:   4 F:00010064 Type:3
 SM3 A:1180 L:   4 F:00010020 Type:4
 FMMU0 Ls:00000004 Ll:   4 Lsb:0 Leb:7 Ps:1100 Psb:0 Ty:02 Act:01
 FMMU1 Ls:0000000c Ll:   4 Lsb:0 Leb:7 Ps:1180 Psb:0 Ty:01 Act:01
 FMMU2 Ls:00000011 Ll:   1 Lsb:0 Leb:7 Ps:080d Psb:0 Ty:01 Act:01
 MBX length wr: 128 rd: 128 MBX protocols : 00
PDO mapping according to SII :
  SM2 RXPDO 0x1600 Outputs
  [0x0004.0] 0x7000:0x01 0x10 UNSIGNED16   Out1
  [0x0006.0] 0x7000:0x02 0x10 UNSIGNED16   Out2
  SM3 TXPDO 0x1A00 Inputs
  [0x000C.0] 0x6000:0x01 0x10 UNSIGNED16   Counter
  [0x000E.0] 0x6000:0x02 0x10 UNSIGNED16   Echo Out1
```
(Slave 1 相同, Delay 0, Activeports 1.1.0.0, FMMU 逻辑地址 0x0/0x8/0x10。) FMMU2 是 SOEM 为 mailbox 状态映射的 0x080D
(src/ec_config.c:1040-1077)。

### 5.2 simple_ng (logs_soem_sim/soem_simple_ng.log, 行尾是 `\r`)

```
Iteration    1:    47 usec  WKC 6  O: 00 00 00 00 00 00 00 00  I: 02 00 00 00 02 00 00 00  T: 850123409514813783
Iteration 10000:   260 usec  WKC 6  O: 00 00 00 00 00 00 00 00  I: 11 27 00 00 11 27 00 00  T: 850123992934266214
Roundtrip time (usec): min 27 max 618
```
simple_ng 跑 10000 次、每次间隔 5 ms (samples/simple_ng/simple_ng.c:297, 316), 不写输出, 所以 Echo 为 0。
模拟器日志: `AL SAFEOP -> OP` 到 `AL OP -> INIT` 约 55 s; LRW=10002, FRMW=10002 (SOEM 在 LRW 帧里附带 FRMW 0x0910,
src/ec_main.c:2664-2670)。

### 5.3 ec_sample (logs_soem_sim/ec_sample_try1.log)

```
/root/ecat/soem/build/samples/ec_sample/ec_sample ecm0 1000
Processdata cycle  1000 , Wck   6, DCtime 850123481616505629, dt    -5629, ...
Processdata cycle 51509 , Wck   6, DCtime 850123532125499820, dt      180, ...
Processdata cycle 102403 , Wck   6, DCtime 850123583019496958, dt     3042, ...
EtherCAT to SAFE_OP / EtherCAT to INIT
```
(ec_sample 只每 20 ms 打印一行, 中间周期的 WKC 没有逐个打印; 其 ecatcheck 线程没有打印任何 ERROR/WARNING。)

### 5.4 sim_check (logs_soem_sim/sim_check_x.log)

```
/root/ecat/soem_test/sim_check -i ecm0 -n 2 -t 30 -x
  PASS: expected WKC 6 (outputsWKC 2, inputsWKC 2)
  PASS: busy bit observed on 5 status polls after READ command
  PASS: write command without write enable -> error bit 14 (status 0x40C0)
  PASS: read back word 0x07F0 = 0xA55A (was 0xFFFF)
  PASS: SAFEOP -> BOOT refused: AL status 0x14 code 0x0011 (Invalid requested state change)
  PASS: SAFEOP+ACK clears error: AL status 0x04 code 0x0000
  PASS: reply: wkc=1 type=0 service=0x0001 detail=0x0002 (mailbox error, unsupported protocol)
  PASS: BRW: wkc 6, result 0x83 (0x80|0x01|0x02), S1 mem 0x80, S2 mem 0x81
  PASS: bit FMMU LRD: wkc 1, logical C0 AB (expect C0 AB = 0xABC << 4)
  PASS: SOEM EC_ECMD_RELOAD (0x0300) -> invalid command, error bit 13 (status 0x20C0)
  PASS: reload (0x0400) with corrupted word 0: checksum error bit 11 (status 0x08C0), 0x0140 unchanged 0x0C80
  PASS: dcsync0: 0x0981=0x03 cycle 1000000 ns, next SYNC0 advanced by 3000000 ns
  PASS: port 1 forced closed: BRD wkc 1, DL status 0x5633; reopened: BRD wkc 2
  cycle  29999 WKC 6 rtt  188 us DCtime 850124577828200569 O: 49 44 B6 BB 49 54 B6 AB I: 94 75 42 44 94 75 42 54
  PASS: 30000 cycles, WKC errors 0
  PASS: input counter increments by 1 every cycle (errors 0)
  PASS: Echo Out1 == Out1 written 1 cycle(s) earlier (LRW; errors 0)
  PASS: S1 AL status 0x14 code 0x001B (Sync manager watchdog)
  PASS: 2000 cycles after recovery: WKC/counter/echo errors 0/0/0
RESULT: PASS (0 failed checks)
```
模拟器统计: `datagrams by command: NOP=1 APRD=4 APWR=4 APRW=1 FPRD=207 FPWR=114 FPRW=1 BRD=8 BWR=22 BRW=1 LRD=1 LWR=1 LRW=32102 ARMW=1 FRMW=32102`
(15 种命令全部至少执行过一次)。

### 5.5 变体

- `sim_start.sh -n 2 -L` + `sim_check -t 10`: SOEM 用 LRD+LWR(+FRMW), 10000 周期 0 错误, Echo 滞后 2 周期 (logs_soem_sim/sim_check_notlrw.log)。
- `sim_start.sh -n 5 -4` + `slaveinfo ecm0`: 5 从站, WKC 15, Delay 0/460/920/1380/1840 ns (logs_soem_sim/slaveinfo_n5_4byte.log)。
- `eepromtool ecm0 1 -i`: Checksum 0020 / calculated 0020, Size 001F = 4096 bytes; `eepromtool ecm0 2 -r`: 4 KB, 281 ms
  (eepromtool 走 APRD 自增寻址路径)。`-a 0x100`: slave 2 Config Alias 0101, 校验和 006B 一致。

## 6. 黄金参考 pcap (`pcap\`)

| 文件 | 帧数 | 内容 |
|---|---|---|
| `soem_slaveinfo_map.pcap` | 692 (346 对请求/应答) | `slaveinfo ecm0 -map` 全过程: 检测、默认化、SII 读取 (8 字节)、地址分配、SM/FMMU 配置、DC 测量、INIT→PREOP→SAFEOP |
| `soem_simple_ng.pcap` | 20438 | `simple_ng ecm0` 全过程, 含约 10000 个 LRW+FRMW 周期帧 |
| `sim_check_x.pcap` | 64936 | `sim_check -t 30 -x`: 错误/ACK、mailbox、各种命令、30 s 1 ms 周期、watchdog 超时与恢复 |

- 抓包: `cap_run.sh NAME CMD...` = `tcpdump -i ecm0 -s 0 -U --immediate-mode -w ... ether proto 0x88a4`。
  注意 libpcap 用 TPACKET_V3 时, 不加 `--immediate-mode` 而在短运行后马上结束 tcpdump 会丢掉整块数据 (第一次就得到了空文件)。
- tshark 全部解码为 ECAT, 唯一的 expert 告警 (每一帧) 是 "Source MAC must not be a group address":
  SOEM 默认 `EC_PRIMARY_MAC` = 01:01:01:01:01:01 (CMakeLists.txt:46, 用于 oshw/linux/nicdrv.c:68/213-215),
  是组播地址; 模拟器应答 03:01:01:01:01:01 也继承了这一位。
- 在 LubanCat 上 tshark 不能直接打开 /root 下的文件 (报无权限), 用 `tshark -r - < file.pcap` 读。
- veth 不会把短帧填充到 60 字节 (pcap 里有 29-66 字节的帧); 真实网卡 (CM EMAC) 会填充, 比较时忽略填充。

## 7. RTT (信息性, 1 ms 周期, sim_check 测量 send→receive)

| 配置 | min / avg / max | 日志 |
|---|---|---|
| 默认 (不绑核, 普通调度, poll 阻塞), 多次运行 | 45-54 / 95-152 / 503-772 µs | sim_check_x.log 等 |
| esc_sim `-c 5 -p 60`, sim_check `taskset -c 4 -p 50` (根 cgroup) | 11 / 52 / 125 µs | rtt_B_fifo.log |
| esc_sim `-c 5 -b` (busy-poll), sim_check 同上 | 7 / 11 / 29 µs | rtt_C_busypoll.log |

busy-poll 配置下模拟器每帧处理 (收到→处理完) min/avg/max = 0.29/0.97/16.9 µs, `send()` 平均 2.9 µs。
simple_ng 自己报告的 Roundtrip (5 ms 间隔, 默认调度): min 27-47, max 617-717 µs。
这些数字反映的是 Linux 唤醒/调度和 veth 开销, 与真实 ESC 链的线速延迟 (约 1 µs/从站) 无关。CPU 4/5 是 A76 核 (ondemand)。

## 8. 与真实 ESC 的差异 / 局限

- 处理方式是"整帧收下→算完→发回"(用户态 store-and-forward), 不是 on-the-fly; DC 端口时间是按模型 (450+10 ns/跳) 算出来的,
  不是测出来的; 主站看到的延迟由 Linux 决定 (见第 7 节)。
- 3-buffer SM 没有真正的缓冲区切换, 直接读写内存 (单线程处理, 不会出现撕裂); SM 状态位只做了近似 (满/空、buffer written、中断位)。
- AL control 的"mailbox 式"握手 (PDI 读后才能再写) 没有模拟; 状态转换在收到帧后立即完成 (真实固件需要 ms 级);
  SAFEOP→OP 不检查是否收到过有效输出; 没有 SYNC/同步模式一致性检查 (0x0030 等)。
- DC: 不产生真实 SYNC0/SYNC1 脉冲 (只有寄存器与"下一脉冲时刻"计算); latch 单元未实现; 时间控制环很粗糙 (每次最多按 500 ppm
  修正, 几个帧就收敛), 所以 0x092C 很快读到 0, 不代表真实 ESC 的滤波值。
- 只有 port 0/1, 线形拓扑; 没有 link up/down 事件; 错误计数器 0x0300-0x0313 恒为 0; 不检查 FCS; 非 EtherCAT 帧不转发
  (socket 只收 0x88A4); VLAN、非 1 型 EtherCAT 帧、circulating 位未测试/未实现。
- 没有 mailbox 协议 (CoE/FoE/EoE/SoE/AoE/VoE): SOEM 的 SDO、eoe_test、firm_update 等无法对它测试; BOOT 状态可以进入, 但没有 FoE。
- 未实现: 0x0020/0x0030 写保护, 0x0040 ESC reset, MII 管理 (只存储), 0x0E00 IP-core ID, PDI watchdog, 数字 I/O。
- SII 写只改内存, 模拟器重启即恢复; reload 不重新加载 alias (按数据手册只在上电首次加载)。
- 寄存器语义按 Beckhoff 数据手册通用描述实现, 没有模拟 TI ESC (F28388D) 的特殊行为。SOEM 源码里有一条注释
  "NOTE: Must use this for TI ESC when using LRW." (src/ec_config.c:1368-1369, 指 overlap 映射), 本模拟器不会暴露这类问题。

## 9. 对 CM 移植的启示 (配合"移植层与上游分开、便于从上游维护"的要求)

- 本次在 LubanCat 上完全没有修改 SOEM: 样例来自 `/root/ecat/soem/build`, 检查程序 `sim_check` 放在 SOEM 树之外,
  只链接未修改的 `libsoem.a`, 用的都是公开 API (含 `ecx_setupdatagram`/`ecx_srconfirm` 这类 base API)。
- SOEM 自身的可移植边界很清楚, CM 端可以把移植层整体放在 SOEM 树外 (例如 `cm/soem_port/`), 直接编译上游 `src/*.c`:
  - `osal/osal.h` (osal/osal.h:52-172): 时间、定时器、usleep、malloc、线程/互斥;
  - `oshw/<os>/nicdrv.h` (oshw/linux/nicdrv.h:94-102): `ecx_setupnic/ecx_closenic/ecx_getindex/ecx_setbufstat/ecx_outframe/
    ecx_outframe_red/ecx_waitinframe/ecx_srconfirm`, 以及 `oshw.h` 的 `oshw_htons/ntohs/find_adapters`;
  - `ec_options.h`: 上游由 CMake 从 `include/soem/ec_options.h.in` 生成 (缓冲区数量、EC_MAXSLAVE、超时、MAC 等,
    include/soem/ec_options.h.in:22-122); CM 端可以手写一份放在移植层, 不改上游。
- 应在移植层/配置里处理、而不是去改上游的两点:
  - `EC_PRIMARY_MAC` 默认 01:01:01:01:01:01 是组播地址 (见第 6 节)。如果 CM 主站经过交换机或与普通 LAN 共用, 建议在自己的
    `ec_options.h` 里改成本地管理的单播地址 (例如 02:xx:...), 主/次 MAC 只要不同即可 (nicdrv 用 MAC 第二个字区分主/次口)。
  - `EC_ECMD_RELOAD = 0x0300` (include/soem/ec_type.h:242) 与 ESC 数据手册 Table 66 的 reload = 100b (0x0400) 不一致;
    SOEM 自己没有用到这个常量 (只有定义), 若需要 reload 请在自己的代码里用 0x0400。
- CM 移植调通后, 可以把 CM 主站接到本模拟器 (经 USB 网卡/交换机连到一个只给测试用的 veth/bridge, 需要另行设计, 本次未做),
  并与本目录的黄金 pcap 逐帧比较 datagram 序列 (忽略 index、时间戳和以太网填充)。

## 10. 实际运行 vs 未验证

实际运行并观察到: 第 1、5、6、7 节的所有输出 (日志在 `logs_soem_sim\`, 抓包在 `pcap\`); SII 镜像在 PC 上独立解析;
PC 与 LubanCat 上源码/pcap 的 md5 一致; 测试结束后没有遗留 esc_sim/tcpdump/sim_check 进程。

没有验证 / 只是推断:
- IgH 主站 (另一个 agent 的 `ecigh` netns) 没有对 esc_sim 测试过; 如需使用:
  `ip netns exec ecigh /root/ecat/esc_sim/esc_sim -i ecsi0 -n 2` (需由该 agent 决定)。
- VLAN 帧、非 1 型 EtherCAT 帧、SYNC1、mailbox repeat request、0x0981 的 auto-activation 等位、PDI 侧行为未测试。
- ec_sample 的 RT 线程在 SSH 会话 cgroup 下大概率同样拿不到 SCHED_FIFO (sim_check 的 `sched_setscheduler` 实测 EPERM;
  ec_sample 不检查返回值, 所以这一点是推断)。
- "与真实 ESC 一致"只针对上面列出并测试过的寄存器行为; 没有在真实 ESC 上做对照。

## 11. 交叉验证结果 (2026-12-09, 另一个 agent 独立复现)

方法: 按本文 §3/§5 的命令在 LubanCat 上重跑, 并让 IgH 主站也对 esc_sim 跑一遍 (见 README_igh.md §11)。
所有新日志/抓包写到 LubanCat `/root/ecat/xval/` (PC 镜像 `xval\`), 没有覆盖原来的 `logs/`、`pcap/`。
驱动脚本 `xval\xval_soem.sh all|base|var|mis` (每个测试都单独起一个新的 esc_sim, 在 ecm0 上抓包; `TAG=` 给文件名加前缀)。
比较工具: `xval\pcap_cmp.py` (两份抓包逐帧比较 datagram 头和数据), `xval\pcap_rtt.py` (请求→应答时间、未应答帧、应答 WKC 分布)。

一共跑了两轮:
- 第 1 轮 (04:48-04:52): esc_sim 未改动 (源码与 PC 镜像 md5 一致, `make -q` 显示二进制是最新的)。
- 第 2 轮 (`TAG=post_`, 约 04:59-05:05): esc_sim 已按 §11.3 修改。全部 SOEM 测试重跑一遍, 外加 §11.4 的失配测试。

SOEM 树本身没动: `/root/ecat/soem` 是 tag v2.0.1, HEAD `49fc34923b973c17700592319159af22157350c9`, `git status` 干净。

### 11.1 逐项核对 (都是实际运行的结果)

| 原结论 | 第 1 轮 (修改前的 esc_sim) | 第 2 轮 (修改后) | 判定 |
|---|---|---|---|
| `slaveinfo ecm0 -map`: 2 个从站, 名字、32/32 bit、Delay 0/460 ns、Activeports 1.1.0.0/1.0.0.0、SM/FMMU、PDO 映射、WKC 6、SAFEOP | 输出与 §5.1 一致 | 一致 | 确认 |
| slaveinfo 抓包 692 帧 | 692 帧。与黄金 pcap `soem_slaveinfo_map.pcap` 逐帧比较: 692 帧中每个 datagram 的方向/cmd/ADP/ADO/长度/WKC 全部相同; 只有 DC 时间相关的数据不同 (读 0x0900/0x0904/0x0918, 写 0x0920) | 同样 692 帧, 结果同左 | 确认, 帧级可复现 |
| `simple_ng ecm0`: 10000 个周期全部 WKC 6, 约 55 s OP | 10000 次里 9999 次 WKC 6; **第 8185 次 WKC -1, 打印 "wrong (expected 6)"**, 下一次打印 "All slaves resumed OPERATIONAL" 后恢复。OP 55.6 s (模拟器日志 1.450→57.026 s), Roundtrip max 1637 µs | 10000/10000 次 WKC 6, 0 次 "wrong"; OP 54.9 s; Roundtrip min 27 / max 1298 µs | 部分确认, 见 §11.2 |
| `ec_sample ecm0 1000`: 约 101 s OP, 打印的每行 Wck 6, 无 ERROR/WARNING | OP 2.436→103.814 s (101.4 s); 5000 行全部 Wck 6; 无 ERROR/WARNING。抓包: 102378 个 LRW 应答全部 WKC 6, 0 帧未应答, 请求→应答 max 440 µs | 101.2 s; 5000 行全部 Wck 6; 抓包 102211 个 LRW 应答全部 WKC 6, 0 未应答, max 476 µs | 确认。抓包说明每一个周期都是 WKC 6, 不只是打印出来的那些行 |
| `sim_check -t 30 -x`: RESULT PASS, "41 项", 30000 周期 0 错误 | RESULT PASS, 0 FAIL。"PASS:" 行是 40 条 (原报告的 41 应该把 "RESULT: PASS" 那一行也算进去了)。30000 周期 WKC/counter/echo 错误都是 0; watchdog 0x001B 后 ACK 并回到 OP。模拟器的 "datagrams by command" 与 §5.4 逐项相同 (15 种命令全部出现) | PASS, 同左; RTT min/avg/max 14/84/488 µs | 确认 |
| `-L` (NotLRW) + `sim_check -t 10`: 10000 周期 0 错误, echo 滞后 2 周期 | PASS; LRD=LWR=FRMW=10101; echo 滞后 2 周期 | PASS | 确认 |
| `-n 5 -4` + slaveinfo: 5 个从站, WKC 15, Delay 0/460/920/1380/1840 ns | 一致 | 一致 | 确认 |
| eepromtool: `1 -i` 校验和 0020/0020, 4096 bytes; `2 -r` 读 4 KB | 一致; 读 4 KB 用了 243 ms (原报告 281 ms); 读回的 4 KB 与原 `/root/ecat/esc_sim/sii_slave2.bin` md5 相同 (`c4a00615a4ee9ad741697374dc393953`) | 一致, md5 相同 | 确认 |

### 11.2 simple_ng 第 1 轮里那一次超时

- 现象: `Iteration 8185:  2218 usec  WKC -1 wrong (expected 6)`。
- ecm0 抓包 (`xval\pcap\simple_ng.pcap`, 用 `pcap_rtt.py` 分析): 10220 对请求/应答, 0 帧未应答, 所有 LRW 应答都是 WKC 6。
  但有一帧从请求到应答用了 **3315 µs**, 超过了 simple_ng 的接收超时 `EC_TIMEOUTRET` = 2000 µs
  (samples/simple_ng/simple_ng.c:46, build/include/soem/ec_options.h:87)。
  所以 SOEM 返回 `EC_NOFRAME` (-1, include/soem/ec_type.h:39), 迟到的应答被丢掉。
  这一周期的 Counter 也被跳过了一个 (0x1FF9 → 0x1FFB), 与"模拟器处理了帧, 但应答来晚了"一致。
- 模拟器自己的统计: 从收到帧到处理完 max 145 µs, `send()` max 243 µs。
  所以大约 3 ms 的延迟发生在模拟器被唤醒之前 (poll 唤醒/调度)。
  这是非 RT 内核上的调度尖峰, 与 README_igh.md §6 cyclictest 看到的 0.5-0.7 ms 尖峰是同一类, 只是这次更大。
  [推断: 具体是哪个进程/中断造成的, 没有再定位]
- 结论: 原报告"每个周期 WKC 6"对它那一次运行成立, 但不是每次都能保证。
  在默认调度和 2 ms 超时下, 偶尔会有单个周期丢帧。
  这不是协议或模拟器逻辑的错误。第 2 轮的 10000 个周期没有再出现。

### 11.3 IgH 发现的不一致, 以及对 esc_sim 的修改

- 现象: IgH 1.6.14 能扫描到 2 个从站, SII 也解析正确。但请求 INIT→PREOP 时被模拟器拒绝, AL status code 0x0016 "Invalid mailbox configuration"。
  dmesg 原文: `Failed to set PREOP state, slave refused state change (INIT + ERROR)`。
  模拟器日志在 `xval\logs\esc_sim_igh_n2.log`。
- 原因: 模拟器的 SII 声明了 mailbox SM (word 0x18-0x1B = 0x1000/128 与 0x1080/128), 但 mailbox protocols (word 0x1C) = 0。两个主站对这种组合的理解不同:
  - **IgH**: `sii.mailbox_protocols == 0` 时把从站当作没有 mailbox, 根本不配置 SM0/SM1, 直接请求 PREOP
    (IgH master/fsm_slave_config.c:444-454)。
    配置过程数据 SM 时, IgH 还从 SM0 开始把所有 SM 都当作过程数据 SM (同一文件 :1181-1185)。
    因为 SM0/SM1 上没有 PDO, 它们以长度 0、enable 0 写入 (master/sync.c:96-100)。
    这一点在 OP 时用 reg_read 0x0800 读到了。
  - **SOEM**: 只要 SII 里的 mailbox 长度 > 0, 就配置 SM0/SM1, 不看协议字 (src/ec_config.c:345-372)。
  - **esc_sim**: INIT→PREOP 时总是检查 SM0/SM1 (esc.c `check_mbx()`)。
  - 所以问题出在模拟器的设计上 ("有 mailbox 但没有任何协议" 是不常见的 SII 组合), 不在 IgH 的配置。
- 修改 (只改 esc_sim; SOEM、IgH 都没有改):
  - `esc.c` `check_mbx()`: 如果 SII word 0x1C == 0, 并且 SM0、SM1 都没有使能, 就允许 INIT→PREOP/BOOT。
    如果主站使能了 SM0/SM1, 仍按原规则检查, 所以 SOEM 走的路径没有变化。
  - `esc.h`: `esc_cfg_t` 新增 `strict_mbx` 字段。
  - `main.c`: 新增选项 `-M`, 恢复原来的严格检查。实测 `-M` 下 IgH 又会得到 0x0016, 也就是说原来的现象可以复现。
  - 修改前的源码备份在 LubanCat `/root/ecat/xval/esc_sim_before_xval/`。
  - 修改后的 md5: esc.c `9681f438271756acdabd21f2eaa9268d`, esc.h `9963a2e0f846e64a1a9f4914eb27005c`, main.c `94ec3ed74aa75abaed81db7d929b0e32`; sii.c 和 Makefile 没有改。
  - PC 镜像 `esc_sim\` 与 LubanCat `/root/ecat/esc_sim/` 一致。`-Wall -Wextra -Wshadow` 编译没有警告。
- 修改后, SOEM 全部测试重跑了一遍 (第 2 轮, 结果见 §11.1)。slaveinfo 的抓包仍然和黄金 pcap 帧级一致, 说明 SOEM 走的路径行为没有变化。
- 选项表补充 (§4.1 的表里没有这一行): `-M` = 严格 mailbox 检查, 即 SII 没有 mailbox 协议时也要求 SM0/SM1 已配置。

### 11.4 失配测试 (模拟器上 3 个从站而程序期望 2 个; 以及只有 1 个) — 第 2 轮

| 组合 | 结果 |
|---|---|
| `esc_sim -n 3` + `sim_check -n 2 -t 5` | `FAIL: slave count 3`, `RESULT: FAIL (1 failed checks)`。其余照常: SOEM 自动配置了全部 3 个从站, expected WKC 9, 3 个都到 OP, 5000 周期 0 错误 |
| `esc_sim -n 3` + `slaveinfo` | 3 slaves found, Calculated workcounter 9, Delay 0/460/920 ns |
| `esc_sim -n 3` + `simple_ng` | 3 slaves found, mapped 12O+12I bytes, 10000/10000 次 WKC 9。没有任何提示, 因为 simple_ng 没有"期望从站数"这个概念 |
| `esc_sim -n 1` + `sim_check -n 2 -t 5` | `FAIL: slave count 1`, 其余 PASS (WKC 3, 5000 周期 0 错误); 需要 2 个从站的 [RAW] 段没有执行 |

解读: SOEM 的 `ecx_config_init` 是自动配置, 网上实际有几个从站就配置几个。
从站数是否符合预期, 只能由应用自己比较 `ctx.slavecount` (sim_check 就是这么做的)。
CM 端的移植应用也应该在应用层做这项检查 (例如核对从站数, 以及每个从站的 vendor/product)。
IgH 的表现见 README_igh.md §11.4。

### 11.5 没有重做或没有验证的部分

- §7 的 RTT 表 (SCHED_FIFO 和 busy-poll 两种配置) 没有重跑。默认调度下, 本次 sim_check 的 RTT max 是 524 µs (第 1 轮) 和 488 µs (第 2 轮)。
- 原报告"在 PC 上用 Python 独立解析 SII"没有重做。本次只确认了两点:
  - 4 KB dump 的 md5 与原 dump 相同;
  - IgH 读出的 SII (350 字节, 到 END 为止) 与 SOEM 读出的 dump 前 350 字节逐字节相同。
- 第 1 轮 SOEM 测试期间, end0 上没有开守护抓包。守护抓包 (`tcpdump -p`, 只读) 从 04:54 开始, 覆盖了 IgH 测试和第 2 轮, 结果是 0 个 0x88A4 帧。所有 SOEM 测试都只绑定 ecm0 (veth)。
- 原结论"与真实 ESC 一致"仍然只适用于测试过的寄存器行为, 本次同样没有接真实 ESC。

### 11.6 文件 (交叉验证新增)

| PC `E:\C2000\ecat_master\lubancat\` | LubanCat | 说明 |
|---|---|---|
| `xval\xval_soem.sh` | `/root/ecat/xval/` | SOEM 重跑与失配测试脚本 |
| `xval\xval_igh_sim.sh` | `/root/ecat/xval/` | 在 netns ecigh 的 ecsi0 上启停 esc_sim (pid `/root/ecat/xval/esc_sim_igh.pid`); reflector 开着时拒绝启动 |
| `xval\pcap_cmp.py`, `xval\pcap_rtt.py` | `/root/ecat/xval/` | 抓包比较与 RTT/WKC 统计 |
| `xval\logs\` | `/root/ecat/xval/logs/` | 全部输出。第 1 轮文件不带前缀, 第 2 轮带 `post_` 前缀; IgH 的是 `igh_*`, `esc_sim_igh_*` |
| `xval\pcap\` | `/root/ecat/xval/pcap/` | ecm0 抓包 (两轮), ecmi0 抓包 `igh_ecmi0.pcap`, end0 守护抓包 `end0_88a4_guard.pcap` (只有文件头, 0 帧) |
| `esc_sim\{esc.c,esc.h,main.c}` | `/root/ecat/esc_sim/` | 已按 §11.3 修改 |
