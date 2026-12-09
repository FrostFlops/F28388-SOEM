# 01 — F28388D CM EMAC 作为 EtherCAT 主站 NIC 层：移植简报（C2000Ware 26.02）

> 范围：在 F28388D 的 Cortex-M4 "CM" 核上，用 C2000Ware 26.02.00.00 自带的 CM Ethernet 驱动（`driverlib_cm/ethernet.c/.h`，预编译 `driverlib_cm.lib`）收发原始以太网帧（EtherType 0x88A4，60–1514 字节，要求尽量低的往返时延），作为 EtherCAT 主站（SOEM v2.0.1）的 NIC 层。
> 日期：2026-12-09。作者：研究子任务（只读 C2000Ware，不碰任何板卡/探针）。

## 0. 结论速览

| 问题 | 结论 | 依据类型 |
|---|---|---|
| CM EMAC + J4 PHY 能否当 EtherCAT 主站网卡？ | **能**。MAC 能发任意 EtherType 的原始帧、默认就接收广播 DA 帧、不按 SA 过滤，可剥离 FCS，可纯轮询（不开中断）工作。驱动有若干坑，但都能在**不修改 driverlib** 的前提下绕开。 | 读源码 + 推断 |
| PHY | J4 后面是 **DP83822IRHBR（U17）**，**MII**，**PHY 地址 1**，自协商开、**Auto-MDIX 开**，10/100。 | 原理图源文件（Altium）+ BOM + TI 例程注释 + PHY 数据手册 |
| 必须改的默认值 | **MDIO 分频**（驱动默认 CSR/4 ≈ 31.25 MHz，超出 DP83822 的 25 MHz 上限）；**RX 缓冲 RBSZ**（默认 2 KB > TI 自带缓冲 1538 B）；**RX/TX 回调**（驱动自带回调只适合 demo）。 | 读源码 |
| 推荐工作方式 | 单通道（CH0）、纯轮询、拷贝式（SOEM 的 txbuf/rxbuf ↔ 自有 DMA 缓冲），默认 store-and-forward；需要再降时延时再切 threshold 模式。 | 设计建议 |
| 主站时钟 | 用 EMAC 的 IEEE 1588 system time（PTP 参考 100 MHz）做 64 位 ns 单调时钟，可用 addend 做频率微调（DC 漂移补偿）。 | 读源码 |
| 实际做过什么 | 读了下列全部源码；用 Altium 源文件做了近似网表提取；把文末伪代码写成 `research/01_cm_emac_sketch/nic_cm_sketch.c` 并用 armcl **只编译**（0 警告 0 错误），并核对所有外部符号都在 `driverlib_cm.lib`（Release）中存在。**没有链接、没有上板、没有任何硬件测试。** | 实测（仅编译） |

记号：**[源码]** = 直接读到的代码；**[DS]** = 数据手册；**[推断]** = 我根据代码/手册推出、未上板验证；**[未验证]** = 需要上板或查 TRM 才能确认。

### 0.1 文中路径缩写

| 缩写 | 实际路径（C2000Ware 根 = `C:\ti\C2000Ware_26_02_00_00`） |
|---|---|
| `ETH.c` / `ETH.h` | `driverlib\f2838x\driverlib_cm\ethernet.c` / `ethernet.h` |
| `HWE.h` | `driverlib\f2838x\driverlib_cm\inc\hw_emac.h` |
| `EX1`…`EX10` | `driverlib\f2838x\examples\cm\ethernet\ethernet_ex<N>_*.c` |
| `C1CFG` | `driverlib\f2838x\examples\c28x\cm_common_config_c28x\cm_common_config_c28x.c`（即 `ethernet_c28x_config.projectspec` 用的 CPU1 侧源码，带 `--define=ETHERNET`） |
| `IPC1` / `IPCM` | `driverlib\f2838x\examples\c28x_cm\ethernet\ethernet_ipc_ex1_basic_c28x1.c` / `_cm.c` |
| `DEV.c` / `CM.c` | `device_support\f2838x\common\source\device.c` / `cm.c` |
| `LNK_RAM` / `LNK_FL` | `device_support\f2838x\common\cmd\2838x_RAM_lnk_cm.cmd` / `2838x_FLASH_lnk_cm.cmd` |
| `LWIF` | `libraries\communications\Ethernet\third_party\lwip\ports\C2000\netif\f2838xif.c` |
| `LWEX` | `libraries\communications\Ethernet\third_party\lwip\examples\enet_lwip\cm\enet_lwip.c` |
| `SCH` | `boards\controlCARDs\TMDSCNCD28388D\Rev.B\MCU062B_Altium\MCU063B_EtherNET.SchDoc`（Rev.B Altium 原理图源文件） |
| `SNLS505H` | DP83822 数据手册 SNLS505H（2026-07 修订），本地文本副本在会话 scratchpad 的 `dp83822\dp.txt`（可能被清理，故同时给出手册表号） |
| `ESC-I` | `E:\C2000\ecat_master\research\esc_datasheet\sec1.txt`（Beckhoff ESC datasheet Section I v2.5 的文本） |

---

## A. 初始化序列

### A.1 CPU1（C28x）侧 —— TI 例程怎么做的

TI 的 CPU1 伴随工程 `ethernet_c28x_config.projectspec` 只编译一个文件 `C1CFG`（带 `--define=ETHERNET --define=CPU1`）。它的顺序是 **[源码]**：

1. `Device_init()`（C1CFG:61）：关看门狗、XTAL 校验、SYSPLL 200 MHz、`SysCtl_setAuxClock(DEVICE_AUXSETCLOCK_CFG)` + `SysCtl_setCMClk(SYSCTL_CMCLKOUT_DIV_1, SYSCTL_SOURCE_AUXPLL)` 给 CM 125 MHz（DEV.c:133-141），最后 `Device_enableAllPeripherals(); Device_initGPIO();`（DEV.c:170-171）。25 MHz 默认分支正确，绝不定义 `USE_20MHZ_XTAL`。
2. **`Device_bootCM(BOOTMODE_BOOT_TO_S0RAM)`**（RAM 调试）或 `BOOTMODE_BOOT_TO_FLASH_SECTOR0`（C1CFG:65-69）。实现：写 IPC boot mode（`BOOT_KEY | CM_BOOT_FREQ_125MHZ | bootmode`）、置 IPC FLAG0、释放 CM 复位并等它出复位（DEV.c:239-255）。
3. `Device_initGPIO()`（C1CFG:73，解锁 GPIO；只给 176 脚封装未引出的脚开上拉，DEV.c:402-418，与本板 337-ball 无关）。
4. `SysCtl_setEnetClk(SYSCTL_ENETCLKOUT_DIV_2, SYSCTL_SOURCE_SYSPLL)`（C1CFG:82）→ **ENETCLK（PTP 参考时钟）= 200/2 = 100 MHz**。写的是 CPU1 侧 `CMCLKCTL.ETHDIV/ETHDIVSRCSEL`（`driverlib\sysctl.h:3945-3959`）。
5. 引脚复用（C1CFG:89-116），MII 模式，共 17 根：

| 信号 | GPIO | 宏（`driverlib\pin_map.h`） |
|---|---|---|
| MDC / MDIO | 105 / 106 | `GPIO_105_ENET_MDIO_CLK`, `GPIO_106_ENET_MDIO_DATA` |
| CRS / COL | 109 / 110 | `GPIO_109_ENET_MII_CRS`, `GPIO_110_ENET_MII_COL` |
| TXD0..3 | 75, 122, 123, 124 | `GPIO_75_ENET_MII_TX_DATA0` … `GPIO_124_ENET_MII_TX_DATA3` |
| TX_EN | 118 | `GPIO_118_ENET_MII_TX_EN` |
| RXD0..3 | 114, 115, 116, 117 | `GPIO_114_ENET_MII_RX_DATA0` … |
| RX_ER / RX_DV | 113 / 112 | `GPIO_113_ENET_MII_RX_ERR`, `GPIO_112_ENET_MII_RX_DV` |
| TX_CLK / RX_CLK | 44 / 111 | `GPIO_44_ENET_MII_TX_CLK`, `GPIO_111_ENET_MII_RX_CLK` |

   （TX_ERR=GPIO46、RMII_CLK=GPIO73 被注释掉，C1CFG:92-93、105-106。）`SCH` 的近似网表确认 U17 各脚就接在这些 `MCU_GPIOxx` 网络上（见 F 节）。
6. PHY 掉电脚 GPIO108（接 DP83822 `INT/PWDN`，板上有上拉 R113）输出 1；PHY 复位脚 GPIO119（接 `RESET_N`）输出 1（C1CFG:120-128）。

要点 **[源码]**：
- **EMAC 是 CM 独占外设**，CPU1 不需要 `SysCtl_allocateSharedPeripheral()`（那只用于 CAN/USB 等，C1CFG:150/161/206）；EMAC 的时钟门控在 CM 侧（`CM_enableAllPeripherals()` CM.c:112，以及 `Ethernet_initInterface()` 里通过 `Platform_enablePeripheral` 打开，ETH.c:709-713）。
- CPU1 必须做的只有：时钟（含 ENETCLK）、引脚复用（GPIO 复用寄存器只有 CPU1 能写）、PHY 的 RESET/PWDN 两根 GPIO、启动 CM。
- 以太网引脚 **没有** 调 `GPIO_setQualificationMode(..., GPIO_QUAL_ASYNC)`；而 TI 自己的 ESC MII 引脚就设成了 ASYNC（`libraries\communications\Ethercat\f2838x\examples\f2838x_cpu1_allocate_ecat_to_cm\f2838x_cpu1_allocate_ecat_to_cm.c:243-257` 起）。见 G.9。

### A.2 CPU1 侧 —— 建议顺序（我们自己的 CPU1 工程，cl2000 直接编译）

TI 的顺序是「先 bootCM，再复用引脚/放 PHY/开 ENETCLK」（C1CFG:65-128；IPC 例程同样，IPC1:91-149）。这是一个**竞争**：CM 一启动就去 `Ethernet_initInterface()`，而 DMA 软复位要等 MII 的 TX_CLK/RX_CLK（见 G.4）；PTP 初始化要等 ENETCLK。TI 自己的注释也写了「需要 PHY 提供 MII Tx/Rx 时钟」（EX1:19-25、EX10:22-27、IPCM:17-20「建议先跑 C28x1 再跑 CM」）。建议：

```
Device_init();                       // 25 MHz 默认分支
Device_initGPIO();
SysCtl_setEnetClk(SYSCTL_ENETCLKOUT_DIV_2, SYSCTL_SOURCE_SYSPLL);  // PTP 100 MHz
for (17 个 MII/MDIO 引脚) { GPIO_setPinConfig(...); GPIO_setQualificationMode(pin, GPIO_QUAL_ASYNC); /* 输入脚，见 G.9 */ }
GPIO_writePin(108,1); GPIO_writePin(119,1);            // 先写锁存器
GPIO_setPadConfig(108/119, GPIO_PIN_TYPE_PULLUP);
GPIO_setDirectionMode(108/119, GPIO_DIR_MODE_OUT);     // 再开输出，避免一个低电平毛刺（见 G.10）
（可选）GPIO_writePin(119,0); 延时 ≥10 µs; GPIO_writePin(119,1);   // 强制重新锁存 strap；之后 ≥2 ms 才能 MDIO
Device_bootCM(BOOTMODE_BOOT_TO_S0RAM 或 _FLASH_SECTOR0);
IPC_clearFlagLtoR(IPC_CPU1_L_CM_R, IPC_FLAG_ALL);      // 同 IPC1:169（boot 用的是 FLAG0，boot 后再清）
IPC_sync(IPC_CPU1_L_CM_R, IPC_FLAG31);                 // 与 CM 侧 IPC_sync(IPC_CM_L_CPU1_R, IPC_FLAG31) 会合（IPC1:173 / IPCM:216）
```

（`SNLS505H` §6.x 复位时序：复位脉宽 ≥10 µs，复位后 2 ms 才能 MDIO，上电后 200 ms；文本 dp.txt:794-812、760-768。）

### A.3 CM 侧 —— 驱动的初始化链与必须改的字段

调用链 **[源码]**：

1. `CM_init()`（CM.c:56-94）：关看门狗、（flash 构建）拷 ramfunc、`CM_enableAllPeripherals()`（含 `SYSCTL_PERIPH_CLK_ENET`，CM.c:112）、设向量表。**不**开 MPU、不开中断。
2. `Ethernet_initInterface(Ethernet_InitInterfaceConfig)`（ETH.c:687-754）：
   - `memset(&Ethernet_device_struct, 0, …)`（694）→ 所有回调指针、`handleApplication` 都清零。
   - 调 `ptrPlatformPeripheralEnable(peripheralNum)`（709-713）。
   - 写 `ETHERNETSS_CTRLSTS = key 0xA5 | phyMode | clockSel<<7`（722-729）。**MII：`phyMode = ETHERNET_SS_PHY_INTF_SEL_MII`(0)，`clockSel = ETHERNET_SS_CLK_SRC_EXTERNAL`(0)**（ETH.h:1197-1208）。
   - 调 `ptrPlatformPeripheralReset(peripheralNum)`（740-744）→ `Ethernet_resetModule()`：写 `DMA_MODE.SWR` 并**无超时忙等**其自清（ETH.c:3147-3160）。
   - 返回 `&Ethernet_device_struct.initConfig`（753）。
3. `Ethernet_getInitConfig(cfg)`（ETH.c:756-897）填默认值。
4. 应用改字段（见下表），然后 `Ethernet_getHandle((Ethernet_Handle)1, cfg, &h)`（ETH.c:1778-1902）：
   - 描述符：`Ethernet_descArray[32]`（16 TX + 16 RX，ETH.c:159、ETH.h:462-469），`txDesc = descs[0..]`，`rxDesc = descs[16..]`（1794-1803）。
   - 设 DM/LM（1808-1814）、`DMA_SYSBUS_MODE.FB`（1816-1818）。
   - 每个通道：`Ethernet_initTxChannel()`（3777-3843）、TX 尾指针、`Ethernet_initRxChannel()`（3844-3934）、RX 尾指针 = `&rxDesc[8*(i+1)]`（1839-1844）、开 DMA 通道中断使能位 NIE/AIE/RBUE/TBUE/TIE/RIE（1846-1854，只是模块级使能，NVIC 不开就不会进 ISR）。
   - `Ethernet_initRxChannel()` 里**立刻**调用 `pfcbGetPacket` 填满 8 个 RX 描述符（3913 → 2773-2842，2794 处**不判空直接调用**）、使能 MTL RXQ0、启动 RX DMA（`SR`）、**置 MAC `RE`**（3914-3921）。即 getHandle 返回时 MAC 已在收包。
   - MTL/DMA 模式（1856-1861）、**MAC 地址 0 被写成假地址 04:03:02:01:06:05**（1866-1870）、`pktMTU`（1872）、置 `TE`（1880-1882）。
   - 包过滤：`Ethernet_setMACPacketFilter(base, *(uint32_t*)&cfg->macFilterConfig)`（1886-1887；注意 ETH.h:1154-1156 的注释说「driver 不用」，与代码不符）。
   - **MDIO：`Ethernet_configureMDIO(base, 1, 0, 0)` + `Ethernet_configurePHYAddress(base, 0)`**（1891-1894）——这是 31 MHz MDC 问题的来源（G.1）。
   - MMC 计数器 reset-on-read（1897），`devMagic`，返回句柄 `&Ethernet_device_struct`（1899-1901）。**`handleApplication` 参数没有被保存**，回调收到的 handle 恒为 0（2720-2722、3027-3029 用的是 `handleApplication[0]`，被 694 清零）。

`Ethernet_InitInterfaceConfig`（ETH.h:1215-1247）应填：

| 字段 | 值 | 说明 |
|---|---|---|
| `ssbase` / `enet_base` | `EMAC_SS_BASE`(0x400C2000) / `EMAC_BASE`(0x400C0000) | `inc\hw_memmap.h:92-93` |
| `phyMode` | `ETHERNET_SS_PHY_INTF_SEL_MII` | |
| `clockSel` | `ETHERNET_SS_CLK_SRC_EXTERNAL` | **TI 例程都没赋值**（栈上垃圾被移位写进 CTRLSTS，ETH.c:728-729）→ 先 `memset` |
| `localPhyAddress` / `remotePhyAddress` | 0 | 仅 RevMII |
| `peripheralNum` | `SYSCTL_PERIPH_CLK_ENET`（=`SYSCTL_PERIPH_RES_ENET`=1，`driverlib_cm\sysctl.h:222,259`） | |
| `ptrPlatformPeripheralEnable/Reset` | `&Platform_enablePeripheral` / `&Platform_resetPeripheral`（`driverlib_cm\platform_port.c`） | |
| `ptrPlatformInterruptEnable/Disable` | 轮询时 **NULL** | 只在 genericISR 的 RBU 恢复路径里用（ETH.c:1251-1282） |
| `ptrCoreInterruptDisable/Enable` | 单上下文轮询时 **NULL** | 见 G.6：若给 `Interrupt_*InProcessor` 会在驱动内部无条件开 PRIMASK |
| `interruptNum[5]` | `INT_EMAC`=29, `INT_EMAC_TX0`=30, `INT_EMAC_TX1`=31, `INT_EMAC_RX0`=32, `INT_EMAC_RX1`=33 | `inc\hw_ints.h:74-78` |

`Ethernet_InitConfig`（ETH.h:1115-1196）在 getHandle 前要改/要知道的字段：

| 字段 | getInitConfig 默认（ETH.c） | 本项目取值 | 说明 |
|---|---|---|---|
| `numChannels` | 2（832） | **1** | 只用 CH0；CH1 的 8+8 个描述符闲置 |
| `pktMTU` | 1538（831） | 不变 | `Ethernet_sendPacket` 用它检查 `pktLength`（926-929） |
| `linkMode` / `loopbackMode` | FD / 关（793-794） | 不变 | |
| `macFilterConfig` | 全 0：不混杂、**收广播**、DA 完美过滤、无 SA 过滤、无 RA（799-813） | 不变 | 见 C.4 |
| `dmaMode.InterruptMode` | MODE1（871） | 不变 | 轮询无关；lwIP 例程用 MODE2（LWEX:229） |
| `chInfo[TX][0]` | burst 4、`TTC_32`、队列 2048、`TSF_ENABLE`、`numBD` 8（836-847） | 默认；低时延实验时 `storeNForward = ETHERNET_MTL_TXQ_OPMODE_TSF_DISABLE` | 见 D |
| `chInfo[RX][0]` | burst 4、`RTC_32`、队列 2048、**`dmaBufferSize = RBSZ_2K`(=512，即 2048 B)**、`RSF_ENABLE`、`numBD` 8（852-865） | **`dmaBufferSize = 1536/4 = 384`**（必须 ≤ 实际缓冲大小，单位 4 字节：RBSZ 字段从 bit 3 开始，`HWE.h:1826-1827`，ETH.c:3508-3511，ETH.h:184-198） | G.3 |
| `pfcbGetPacket` | NULL（只有注释，879） | **必须**给：每次返回**不同**的 `Ethernet_Pkt_Desc`（各带自己的缓冲） | 2794 不判空直接调用 |
| `pfcbRxPacket` | NULL | 给一个返回原包的桩函数 | 轮询路径不调用，但 3027 处不判空 |
| `pfcbFreePacket` | NULL | 给：释放 TX 槽位 | 2720 处不判空 |
| `pfcbDeletePackets`, `pfcbLPIPacketReceived` | NULL（892,896） | NULL | |
| `rxBuffer` | — | 不用 | 只被驱动自带的 `Ethernet_getPacketBuffer()` 使用（3948） |
| `linkSpeed`, `totalNumMacAddrs`, `macAddr`, `emacSSConfig`, `noofPacketsRxBuffer`, `maxPacketLengthRxBuffer` | — | 不用 | 驱动不读（ETH.h:1117-1160 注释；getHandle 代码里无引用） |

**重要**：getHandle 对每个通道使用的是 `Ethernet_device_struct.initConfig.chInfo[...]`（ETH.c:1827-1837），而不是传进来的指针；只有 `numChannels`、`linkMode` 等从传入指针读。因此**一定要通过 `Ethernet_initInterface()` 返回的指针改配置**（TI 例程都是这么做的）。

### A.4 CM 侧 —— getHandle 之后

1. **MDIO 分频**：`Ethernet_configureMDIO(EMAC_BASE, 0, 1, 0)` → CR=0b0001 → CSR/62 ≈ **2.02 MHz**（CSR=CM 时钟 125 MHz，见 G.1）；或 TI 例程的 `(0,5,0)` → CSR/124 ≈ 1.01 MHz（EX2:189-193、EX3:281-285）。`configureMDIO` 是**整寄存器覆盖写**（ETH.c:4820-4823），会清掉 PHY 地址；`configurePHYAddress` 是 **OR**（4829-4830），所以顺序必须是「先 configureMDIO，再 configurePHYAddress(1)，只调一次」。
2. **PHY 地址 1**：`Ethernet_configurePHYAddress(EMAC_BASE, 1)`（EX2:195-199 注释「DP83822 … takes a PHY address of 1 by default」，与 F 节 strap 分析一致）。
3. **等 PHY 就绪**：轮询 `Ethernet_readPHYRegister(EMAC_BASE, 2)` == 0x2000 且 `reg3 & 0xFFF0` == 0xA240（`SNLS505H` Table 8-3/8-4），1 ms 间隔、给 ≥2 s 超时。注意 `Ethernet_readPHYRegister/WritePHYRegister` 的 `GB` 忙等**没有超时**（ETH.c:4889-4892、4944-4947）。
4. （可选）读 strap 锁存值核对：扩展寄存器 SOR1 `0x0467`（`REGCR 0x0D = 0x001F; ADDAR 0x0E = 0x0467; REGCR = 0x401F; read ADDAR`，`SNLS505H` §7.4.2.1、Table 8-84），全默认时按表推算应为 **0x0FC3** [推断]。
5. **自协商**：EtherCAT 需要 100BASE-TX 全双工。写 `ANAR(0x04) = 0x0101`（只通告 100FD），`BMCR(0x00) = 0x1200`（AN enable + restart），轮询 `PHYSTS(0x10)`：bit0 link、bit1=1 表示 10M、bit2 全双工、bit4 AN 完成（`SNLS505H` Table 8-16）。超时 3–5 s。
6. **MAC 速度/双工/剥 CRC**：驱动和所有例程都**不设** `FES`（MAC_Configuration bit14），也不设 `CST`。建议：`Ethernet_clearMACConfiguration(EMAC_BASE, RE|TE)` → `Ethernet_setMACConfiguration(EMAC_BASE, ETHERNET_MAC_CONFIGURATION_FES | _DM | _CST)` → 再置 `RE|TE`（位定义 `HWE.h:313-347`；两个 API 是 `|=` / `&=~`，ETH.c:5294-5302）。FES 在 MII 下是否影响数据通路未在 TI 资料中确认（lwIP 例程从不设 FES 也能工作）[推断]，按 DWC EQoS 惯例与链路速率一致设置。
7. **MAC 地址**：`Ethernet_setMACAddr(EMAC_BASE, 0, macHi, macLo, ETHERNET_CHANNEL_0)`，其中 `macLo = m[0] | m[1]<<8 | m[2]<<16 | m[3]<<24`、`macHi = m[4] | m[5]<<8`（ETH.c:3571-3586；与 LWEX:289-306 的字节排布一致；会置 `AE` 位）。对 EtherCAT 其实无关紧要（回程帧 DA 是广播，见 C.4）。
8. **PTP 时钟**（E 节）：`Ethernet_setConfigTimestampPTP` → `Ethernet_enableSysTimePTP` → `Ethernet_setAddend` → `Ethernet_setSysTimePTP`。这些函数都会**忙等**硬件位（ETH.c:4150-4156、4288-4294），**ENETCLK 未开会卡死**。
9. 轮询模式下**不要**调用 `Interrupt_registerHandler/Interrupt_enable(INT_EMAC_*)`。

---

## B. TX 路径

### B.1 `Ethernet_sendPacket(h, pkt)` 语义 [源码]

`ETH.c:899-987`：
- 校验：句柄 magic（912-915）、`flags` 必须含 `ETHERNET_PKT_FLAG_SOP`（921-924）、`pktLength ≤ pktMTU`(1538)（926-929）、沿 `nextPacketDesc` 数分片直到 `EOP`，分片数必须等于 `numPktFrags`（935-961），分片数 ≤ `descMax`(8)（973-976）。
- **非阻塞**：把包链挂到 `waitQueue`，再调 `Ethernet_addPacketsIntoTxQueue()`（981-983）后立即返回 `ETHERNET_RET_SUCCESS`。
- `Ethernet_addPacketsIntoTxQueue()`（2248-2640）：有空位（`numPktFrags + descQueue.count ≤ descMax`，2291-2295）且 `descFirst[indexWrite].des3` 的 OWN=0（2296-2305）时，逐片填硬件描述符：
  - `des0 = &dataBuffer[dataOffset]`（2559-2560）
  - `des2 = validLength | IOC`（2565-2566），SOP 片再或上 `flags & TTSE`（2577-2578）
  - SOP 片 `des3 = (SOP|EOP) | pktLength | OWN | SAIC<<23 | CPC<<26 | CIC`（2580-2593），非 SOP 片 `des3 = EOP | OWN`（2598-2600）
  - 推进 `indexWrite`、`descCount`，把 `Ethernet_Pkt_Desc` 压入 `descQueue`（2620-2621）
  - 置 `DMA_CH0_TX_CONTROL.ST`，写 TX 尾指针 = **刚写的描述符的下一个**（`&descPtr[1]`，2624-2632）。
- 若 `extendedFlags` 含 `CTXT`（0x40000000）会先插一个 context 描述符（2322-2482）——所以**包描述符必须 `memset` 清零**（TI 例程 EX1:97、EX2:98 都用未初始化的栈变量，是潜在 bug）。
- 标志（ETH.h:523-551）：`ETHERNET_PKT_FLAG_SOP|EOP`；`ETHERNET_PKT_FLAG_CRC_PAD_INS`(=0：MAC 自动补齐到 60 字节并加 FCS)；`ETHERNET_PKT_FLAG_SA_NO_INS`(=0：用帧里的 SA，SOEM 自己填)；`ETHERNET_PKT_FLAG_TTSE`（要发送时间戳时）。TI 例程用 `SA_INS`（EX1:200），EtherCAT 不要用。

`Ethernet_getPacketBuffer()` **不是 TX 用的**：它是驱动给 RX 用的示例回调（见 C.2）。TX 的缓冲由应用提供，驱动不分配。

### B.2 TX 缓冲何时释放 [源码]

- 只有调用 `Ethernet_removePacketsFromTxQueue(&dev->dmaObj.txDma[0], ETHERNET_COMPLETION_NORMAL)`（2644-2772）时才会对每个已提交包回调 `pfcbFreePacket`（2720-2722），并顺便把 `waitQueue` 里积压的包提交（2767-2771）。
- 中断模式下由 `Ethernet_transmitISR()`（989-1030，看 `DMA_CH0_STATUS.TI`）调用；TI 的 TX 描述符每包都带 IOC（2565-2566）。
- **坑**：`removePacketsFromTxQueue` 循环次数取自软件计数 `descCount`（`Ethernet_HW_descQueueGetCount` 只是 `return descCount;`，6319-6324），**完全不看 OWN 位**就把所有已提交包当作发完释放。轮询时如果在 DMA 还拥有描述符时调用，会把仍在 DMA 中的缓冲还给应用。→ 轮询实现必须先确认这些描述符 `des3 & ETHERNET_DESC_OWNER == 0` 再调用（伪代码 `nic_tx_reap()`）。
- 发送完成时间：store-and-forward 时 DMA 在帧发上线并拿到 MAC 状态后回写描述符（EX3:27-30 对两种模式的说明）[推断：精确时刻未在 TI 资料中给出]。可通过 TTSE + 回写的 `TDES0/1`（被拷进 `pkt->timeStampLow/High`，2694-2701）拿到帧实际发出时刻。

### B.3 无中断轮询 TX

- 不注册 ISR、NVIC 不开；`Ethernet_sendPacket()` 照常工作（它自己写尾指针、置 ST）。
- 每次发送前做一次「回收」：所有 TX 描述符 OWN=0 时调 `Ethernet_removePacketsFromTxQueue()`，再清 `DMA_CH0_STATUS` 的 TI/TBU/NIS（写 1 清，`Ethernet_clearDMAChannelInterrupt` = 直接写 STATUS，ETH.c:3258-3265）。
- `TBU`（TX buffer unavailable）在每帧发完后都会出现（DMA 走到无主描述符后挂起），属正常；下一次写尾指针即恢复。

### B.4 DMA 能访问的 RAM、对齐 [源码 + DS]

- CM 的 RAM：C1 `0x1FFFC000`(8 KB)、C0 `0x1FFFE000`(8 KB)、S0 `0x20000000`（前 2 KB 是 boot ROM 栈，链接文件从 `0x20000800` 起用）、S1/S2/S3 各 16 KB（`0x20004000/8000/C000`）、E0 `0x20010000`(16 KB)（LNK_RAM:19-28）。共 96 KB。
- 数据手册 SPRSP14E §8.3.8.8：**C0/C1 与 Cortex-M4 紧耦合，只有 CPU 能访问**（ICODE/DCODE 总线）；§8.3.8.9：**E0 与 Sx 共享 RAM 可被 Cortex-M4、µDMA、EtherNET DMA 访问**，E0 带 ECC，Sx 带奇偶校验（来源见文末链接）。
- → **描述符和所有收发缓冲必须在 S0–S3 或 E0**。默认链接文件把 `.bss` 放 `S3RAM`（LNK_RAM:56、LNK_FL:56），而驱动的 `Ethernet_descArray`、`Ethernet_device_struct`、`Ethernet_pktDescriptorRX` 在库里是 COMMON 符号（`armnm` 显示 `C`），落在 `.bss` → OK。但 `.stack`/`.ebss` 在 `C1RAM`（LNK_RAM:51-52）：**栈上的数据缓冲 DMA 访问不到**（栈上的 `Ethernet_Pkt_Desc` 结构体本身没问题，DMA 不读它）。千万不要为了省 S RAM 把 `.bss` 挪到 C0/C1。
- MSGRAM：TI 的 IPC 例程让 CM 直接从 CPU1→CM MSGRAM 发包（IPCM:104-120 把 `IPC_readCommand` 得到的地址直接塞给 `pktDesc.dataBuffer`；CPU1 侧 `#pragma DATA_SECTION(packetData,"MSGRAM_CPU_TO_CM")` IPC1:74），说明 EMAC DMA 至少能读该 MSGRAM [源码推断，TRM 未核]。我们不打算用。
- Flash：EMAC DMA 能否读 flash 未查到 → `const` 帧也先拷进 RAM 再发。
- 对齐：描述符是 4×u32（ETH.h:877-882），数组天然 4 字节对齐。缓冲建议至少 4 字节、取 32 字节对齐（`#pragma DATA_ALIGN`）。DWC EQoS RX 缓冲地址非字对齐时行为未在 TI 资料中说明 [未验证]，所以不冒险。
- CM 侧还有一个「µDMA & EMAC MPU」（`driverlib_cm\cmmpu.h:5`），若被使能，需给缓冲区放行（G.2）。

### B.5 在途帧数

- TX：CH0 有 8 个硬件描述符（ETH.h:463），单片帧占 1 个 → 最多 8 帧在硬件里；超出的挂在 `waitQueue`（链表，不限长），**只在下一次 `removePacketsFromTxQueue` 时才被提交**（2767-2771）。轮询设计里用 ≤4 个拷贝槽位，保证 `waitQueue` 永远为空（否则帧会被延迟到下一次回收才发出）。
- 理论上 `numChannels = 1` 时把 `chInfo[TX][0].numBD` 设成 16 可以借用 CH1 的描述符区（`txDesc[chNum*numBD]` 寻址，3783；数组共 16 个 TX）[推断，未测；且 getHandle 初始尾指针仍按 8 计算，1830-1834]，不建议一开始就这么做。
- SOEM 一个周期通常只有 1–2 帧在途（过程数据 LRW + 可能附带的 DC FRMW）。

---

## C. RX 路径

### C.1 驱动的 RX 模型 [源码]

- 环：CH0 固定 8 个描述符（ETH.h:466；数组 ETH.c:159，库是预编译的，改不了编译期常量）。
- 初始化时 `Ethernet_addPacketsIntoRxQueue()` 调 `pfcbGetPacket()` 8 次，每次把返回的包描述符的 `&dataBuffer[dataOffset]` 写进 `des0`，`des3 = OWN | IOC | BUF1V`（2825-2830），并把包描述符压进软件 `descQueue`（2834-2835）。
- 取包：`Ethernet_nextDescAvailable(ch)`（6326-6337：看 `descFirst[indexRead].des3` 的 OWN）→ `Ethernet_retrieveRxPacket(ch, ETHERNET_COMPLETION_NORMAL)`（2844-2965）：
  - OWN 仍为 1 → 返回 NULL（2861-2869）；
  - `PktFlgLen = des3 & 0x0BFFFFFF`（2888，**把 FD/LD/CTXT/OWN 位都抹掉了**）；
  - 弹出软件队列头的包描述符，`flags = (PktFlgLen & 0xFFFF8000) | ETHERNET_INTERRUPT_FLAG_RECEIVE`，`pktLength = validLength = PktFlgLen & 0x7FFF`（2906-2913）；
  - 若 `RDES1.TSA`（bit14）则把下一个 context 描述符当时间戳读走并置 `nextBufferDiscarded = 1`（2879-2883、2915-2945）。
- 还包：`Ethernet_submitRxPacket(ch, pkt)`（2967-3002）把 `pkt->dataBuffer` 重新写进 `descFirst[indexWrite]`，OWN=1，压回软件队列。**它不写 RX 尾指针**。因为写回格式会覆盖 `des0`，缓冲地址只保存在 `Ethernet_Pkt_Desc.dataBuffer` 里，所以**每个缓冲必须有自己固定的 `Ethernet_Pkt_Desc`**。
- 中断/回调路径：`Ethernet_receiveISR()`（1032-1074）→ `Ethernet_removePacketsFromRxQueue()`（3004-3062）→ 对每包调 `pfcbRxPacket(handle, pkt)`，**回调返回一个新的包描述符用来补位**（返回 NULL 则该槽永久丢失并计数 `Ethernet_rxReplacementFailedCount`，3035-3041）。即「谁拥有 RX 缓冲」：回调返回前归应用，返回的那个归驱动。

### C.2 `Ethernet_receivePacketCallback` 是不是 weak？

**不是。** `Ethernet_getPacketBuffer`、`Ethernet_releaseTxPacketBuffer`、`Ethernet_receivePacketCallback` 都是 `ethernet.c` 里的普通全局函数（ETH.c:3941-3983；ETH.h:2145-2178 只是普通 `extern` 声明；源码中无 `weak`；`armnm driverlib_cm.lib` 显示 `T`）。它们与其它 `Ethernet_*` 在同一个目标文件里，应用若同名定义会重复定义。正确做法是**给 `pfcbRxPacket/pfcbGetPacket/pfcbFreePacket` 赋自己的函数**（lwIP 例程就是这么做的，LWEX:236-238）。

驱动自带的这三个回调只适合 demo：`Ethernet_getPacketBuffer()` 对所有描述符返回**同一个**全局 `Ethernet_pktDescriptorRX`（ETH.c:158、3958），在 `rxBuffer` 上轮换 `ETHERNET_NO_OF_RX_PACKETS = 2` 个 1538 字节缓冲（67、71、3947-3956）——软件队列会变成自环链表、`dataBuffer` 与实际描述符不对应；EX1/EX2 只给了 1×1538 字节（EX1:76,88-89），驱动却会用到第 2 块 → 越界。

### C.3 轮询接收（推荐实现）

```
hw = (volatile Ethernet_HW_descriptor*)&rx->descFirst[rx->indexRead];
d3 = hw->des3;                     // 在驱动抹掉 FD/LD 之前先偷看
if (d3 & OWN) → 没有新帧
p = Ethernet_retrieveRxPacket(rx, ETHERNET_COMPLETION_NORMAL);
接受条件：(d3 & (FD|LD|CTXT)) == (FD|LD)、!(d3 & ES)、len = d3 & 0x7FFF 合理、EtherType == 0x88A4
拷贝 → Ethernet_submitRxPacket(rx, p)（同一个缓冲原样还回）
最后：若 DMA_CH0_STATUS.RBU → 清 RBU|AIS（必须一起清，ETH.c:1218-1226）；
      写 RX 尾指针 = &rxDesc[8]（与 getHandle 相同，1839-1844）以唤醒挂起的 RX DMA（参考 genericISR 的恢复做法 1295-1313）
```

RDES3 写回格式位（DWC EQoS 4.x；TI 头文件没有定义，这里与 Linux stmmac `dwmac4_descs.h` 一致，且与驱动用到的 RDES1 bit14 / RDES3 bit30 吻合，ETH.h:571-572）：PL = bits 14:0，ES = bit15，GP = bit23，CE = bit24，LD = bit28，FD = bit29，CTXT = bit30，OWN = bit31 [其余位的含义未在 TI 资料中核对]。

为什么要检查 FD/LD：RBSZ 若小于某帧长度（如 1519–2048 字节的超长帧，MAC 默认看门狗在 2048 才截断），帧会跨两个描述符，驱动会把第二段当成独立的「包」（它把 FD/LD 抹了）。

### C.4 MAC 过滤：广播、改过 SA 的回程帧、混杂模式 [源码]

- `MAC_PACKET_FILTER`（偏移 0x8，`HWE.h:53`；位 `HWE.h:377-393`）默认（ETH.c:799-813）：PR=0、**DBF=0（接收广播）**、PM=0、SAF=0（**不做源地址过滤**）、PCF=00（过滤 pause 等控制帧）、RA=0；DA 走完美过滤，匹配 MAC Address0（`AE` 位由 `Ethernet_setMACAddr` 置，3580）。
- EtherCAT 回程帧：SOEM 发出的帧 DA 恒为 `ff:ff:ff:ff:ff:ff`（`third_party\SOEM\oshw\linux\nicdrv.c:206-217`，rtk 端口同样），ESC 只把 SA 第 1 字节的 bit1（`0x02`，locally administered）置 1（ESC-I:1848-1850）→ 回程帧 DA 仍是广播，**默认过滤就接收**；SA 不参与过滤，所以「SA 等于我们的 MAC 且置了 0x02」**也会被接收**。全双工下 MAC 不会收到自己发的帧（`DO` 只在半双工有意义）。
- 混杂/全收（不需要，但给出 API）：
  - getHandle 前：`cfg->macFilterConfig.promiscuousMode = 1` 或 `.receiveAll = 1`（位域布局 ETH.h:990-1008，由 1886-1887 写入）；
  - getHandle 后：`Ethernet_setMACPacketFilter(EMAC_BASE, ETHERNET_MAC_PACKET_FILTER_PR)` / `_RA`；`Ethernet_clearMACPacketFilter()`（ETH.c:5273-5283）。**这两个函数在 ethernet.h 里没有原型**（只在 ETH.c:604-605 有内部声明，库里是全局 `T` 符号），要自己写 `extern` 声明。
- 拒绝广播（`DBF`）会把 EtherCAT 回程帧一起丢掉，不能用来过滤局域网噪声。

### C.5 CRC 剥离

驱动不设剥离：`RDES3.PL` 包含 4 字节 FCS（lwIP 端口把含 FCS 的长度直接交给协议栈，LWIF:506）。置 `MAC_Configuration.CST`（bit21，「CRC stripping for Type packets」，`HWE.h:337`）后，EtherType ≥ 0x600 的帧（0x88A4 符合）去掉 FCS；`ACS`（bit20）管 802.3 长度型帧。SOEM 只按 EtherCAT 头里的长度解析，多 4 字节也无害，但建议开 CST，长度更干净。

### C.6 RX 描述符数与溢出

8 个描述符，100 Mbit/s 下最短帧（64 B + 8 前导 + 12 IFG = 84 B）每 6.72 µs 一帧，背靠背约 54 µs 填满；之后 DMA 进入 RBU 挂起，后续帧堆在 MTL RX FIFO（默认队列 2048 B，ETH.c:856-857），满了就丢。在共享局域网上（ARP/mDNS 等广播）如果不及时轮询，环会被噪声塞满 → 必须在每次发送前/等待时持续 drain，并在 RBU 后写尾指针恢复。诊断：`Ethernet_getStatistics()`（ETH.c:1744-1777，MMC reset-on-read 已在 1897 打开；注意它是**累加**进调用者的结构体，要先清零——EX1:100,216 用的是未初始化的栈变量）、`MTL_RXQ0_MISSED_PACKET_OVERFLOW_CNT`（`HWE.h:294`）。

---

## D. 时延

### D.1 Store-and-forward vs threshold [源码]

| | 默认 | 低时延选项 | 代码 |
|---|---|---|---|
| TX | `TSF=1`：整帧进 TX FIFO 后 MAC 才开始发 | `chInfo[TX][0].storeNForward = ETHERNET_MTL_TXQ_OPMODE_TSF_DISABLE`，阈值 `queueThreshold`（`TTC_32/64/…/512`，ETH.h:118-125），驱动同时打开 early-transmit 中断使能（ETIC） | ETH.c:3807-3840、3185-3197 |
| RX | `RSF=1`：整帧进 RX FIFO、校验通过后 DMA 才往内存搬；坏帧在 MTL 丢弃 | `chInfo[RX][0].storeNForward = ETHERNET_MTL_RX_Q_OP_MODE_RSF_DISABLE`，阈值 `RTC_64/32/96/128`（ETH.h:177-180），驱动打开 ERIC | ETH.c:3884-3911、3199-3212 |

定性分析 [推断]：
- store-and-forward 额外增加的是「整帧在 FIFO 与 SRAM 之间搬运」的时间，与帧长成正比；对 EtherCAT 常见的 60–300 字节帧，大约是亚微秒到 1–2 µs 量级；对 1.5 KB 帧会到数微秒。确切数值取决于总线带宽/仲裁，**需实测**。
- threshold 模式下 DMA 与线速并行搬运（线速 12.5 MB/s 远低于总线），描述符写回 ≈ 帧尾 + 很短的尾部排空，所以省下的就是上面那段搬运时间。代价：RX 坏帧（CRC 错）不再在 MTL 丢弃，必须软件检查 ES（伪代码已检查）；TX 若总线被长时间占用可能 underflow。
- 对比其它时延源（用于预算）：线上时间 80 ns/字节（64 B 帧 ≈ 6.7 µs 含前导和 IFG）；DP83822 MII 发送时延典型 48 ns、接收 194 ns（启用 Fast RX_DV 时，`SNLS505H` §6.20/6.21；CR1 `0x0009` bit1 = Fast RX_DV Detection，Table 8-10）；ESC 处理/转发时延见 ESC 数据手册；中间若有交换机，store-and-forward 交换机每跳至少再加一整帧的线上时间（并且 ESC 数据手册明确说主站与第一个从站之间**不能用非网管交换机**，见 G.11）。
- 建议：先用默认 store-and-forward 把功能跑通；用 `nic_time_ns()` 和 TX 时间戳（TTSE）测「send 调用 → 帧出 MAC → 回程帧可读」三段时间，再决定是否切 threshold。

### D.2 中断路径 [源码]

- NVIC 线：`INT_EMAC`(29) 通用/sbd、`INT_EMAC_TX0`(30)、`INT_EMAC_RX0`(32)…（`inc\hw_ints.h:74-78`）。`DMA_MODE.INTM = MODE1` 时每通道中断不进 sbd（ETH.c:868-871）。
- 驱动 ISR：`Ethernet_transmitISR`（989-1030）、`Ethernet_receiveISR`（1032-1074）、`Ethernet_genericISR`（1097-1712，含 early TX/RX、TBU、RBU 恢复、LPI/PMT、时间戳、RevMII）。它们走软件队列和回调，开销不小。
- 对 SOEM 式主站（发一帧然后等它回来）来说，**轮询是最低时延的**：发送后在 `ecx_waitinframe` 里自旋读 RX 描述符 OWN 位即可，没有中断入口开销和 ISR 的队列处理。中断只在需要 CPU 做别的事时才值得。

### D.3 EX10「low-latency interrupt」到底演示了什么 [源码]

- 完全绕开驱动的软件队列：直接写库里的全局 `Ethernet_descArray`（EX10:96、116-135），TX 描述符 `des2 = IOC | len`、`des3 = OWN | FD | LD`（未填 FL/CPC，CPC=0 即 MAC 补齐+加 FCS）。
- TX/RX 都切到 threshold 模式（EX10:308-323），开 AIE/ETIE/ERIE（EX10:348-352）；ISR 只清状态位（EX10:140-148），generic ISR 只读 `Ethernet_getRxERICount()` 并调用一个空的「分片到达」回调（EX10:201-230）。
- 工作在 **MAC 内部回环**（EX10:327），不经过 PHY/线缆，也**没有任何测量代码或数据**。
- 与驱动不一致之处：EX10 把 TX 尾指针写成「刚写的那个描述符」（EX10:124-127），驱动写的是「下一个」（ETH.c:2629-2632，与 Linux stmmac 的做法一致）；EX10 的 RX ISR 在读描述符 OWN **仍为 1** 时才补缓冲（EX10:173），逻辑看起来是反的。→ 只把 EX10 当作「直接操作描述符」的写法参考，以驱动的尾指针约定为准。
- EX3 的注释说明了 threshold 模式下 early TX/RX 中断的意图（EX3:19-31、218-226），同样没有测量。

---

## E. IEEE 1588 system time 作为主站单调 ns 时钟

### E.1 时钟源与 API [源码]

- PTP 参考时钟 = ENETCLK = SYSPLL 200 MHz / 2 = **100 MHz**（C1CFG:79-82；PTP 例程 `PTP_REF_CLOCK_FREQ 100000000`，EX4 master:74-75）。来源是板上 Y1 25 MHz → U5（CDCLVC1104）时钟缓冲 → `F2838x_25MHZ_CLK` → 经电阻选项到 MCU X1（与 ESC/以太网 PHY 的时钟同源，见 F 节）[原理图近似网表推断；README 也说明本卡为 25 MHz 输入]。
- API（ETH.h 声明 / ETH.c 实现）：
  - `Ethernet_setConfigTimestampPTP(base, config, float subSecondInc)`（3990-4034）：写 `SUB_SECOND_INCREMENT`（整数 ns + 8 位小数 ns），然后把 `TIMESTAMP_CONTROL` **整体覆盖**为 `config`。
  - `Ethernet_enableSysTimePTP(base)`（4082-4106）：置 `TSENA`，若 `TSINIT` 不忙则置 `TSINIT`。
  - `Ethernet_setSysTimePTP(base, sec, ns)`（4132-4163）：写 update 寄存器，**忙等** `TSINIT` 清零，再置 `TSINIT`。
  - `Ethernet_getSysTimePTP(base, &sec, &ns)`（4170-4191）。
  - `Ethernet_updateSysTimePTP(base, sec, ns, addSub)`（4198-4231）：相位步进（`ADDSUB`）。
  - `Ethernet_setAddend(base, addend)`（4270-4296）：写 `TIMESTAMP_ADDEND` 并**忙等** `TSADDREG`。
  - `Ethernet_getSysTimeWithHigherWordPTP()`（ETH.h:2965；ETH.c:6255 起）：48 位秒。
  - PPS/目标时间：`Ethernet_configurePPS`(4651)、`Ethernet_setTargetTimePPS`(4723)、`Ethernet_setPeriodPPS`(4760)、`Ethernet_setCmdPPS`(4783)、`Ethernet_selectTargetInterruptOrPulsePPS`(4538)。
- 寄存器：`MAC_SYSTEM_TIME_SECONDS` 0xB08、`_NANOSECONDS` 0xB0C、update 0xB10/0xB14、`TIMESTAMP_ADDEND` 0xB18、高位秒 0xB1C（`HWE.h:218-224`）；控制位 `TSENA`、`TSCFUPDT`（fine）、`TSINIT`、`TSUPDT`、`TSADDREG`、`TSENALL`、`TSCTRLSSR`（数字翻转）（`HWE.h:1516-1526`）。

### E.2 推荐配置

- **数字翻转（digital rollover）**：`TSCTRLSSR`，ns 字段 0…999 999 999 后进位到秒（`ETHERNET_MAC_TIMESTAMP_CONTROL_DIGITAL_ROLLOVER_MAX` = 0x3B9AC9FF，ETH.h:637-643）。秒 32 位（约 136 年回绕），另有 16 位高位秒。合成 `uint64 ns = sec*1e9 + ns`，584 年不回绕。SOEM v2 的 `ec_timet` 就是 `{sec, nsec}`（`third_party\SOEM\osal\rtk\osal_defs.h:33`），可直接映射。
- 两种取法：
  - 粗调（TI PTP 例程用法，EX4 master:274-291）：`subSecondInc = 10.0`（1e9/100 MHz），10 ns 分辨率，不能调频。
  - **细调（推荐，可做漂移补偿）**：`config = TSCTRLSSR | TSCFUPDT`，`subSecondInc = 20.0`，`addend = 0x80000000`（100 MHz × 2³¹/2³² = 50 MHz 次/秒 × 20 ns = 1 s/s），20 ns 分辨率；addend 每 LSB ≈ 0.47 ppb。若想要更细分辨率，可用小数 SSINC，如 `subSecondInc = 10.5`（SSINC=10，SNSINC=128），`addend = round(2³² × 10 / 10.5)` [推断，未测]。
- 初始化顺序（与 EX4 一致，可在 getHandle 前或后做；getHandle 不复位模块）：`setConfigTimestampPTP → enableSysTimePTP → setAddend → setSysTimePTP(0,0)`。
- 读时间：**不要用 `Ethernet_getSysTimePTP()` 做单调钟**。它先读秒、再读 ns，然后只在「ns 变小」时重试（4185-4190）；若秒在「读秒」与「读 ns」之间进位，会返回 `(旧秒, 小 ns)`，时间倒退约 1 s。用「秒/ns/秒」三读法（伪代码 `nic_time_ns()`）。
- 不要开 `TSENALL`：否则每个接收帧都会带一个 RX context 描述符（占环槽位，驱动在 2879-2945、3045-3056 有专门处理），轮询路径要多处理一种情况。EtherCAT 帧不是 PTP 帧，不开 `TSENALL` 就不会产生时间戳描述符。需要「帧离开 MAC 的时刻」时，对单个 TX 包加 `ETHERNET_PKT_FLAG_TTSE`，发送完成后时间戳在 `pkt->timeStampLow`(ns)/`timeStampHigh`(s)（2577-2578、2694-2701）[对非 PTP 帧也生效属推断，未测]。

### E.3 用于 EtherCAT DC

- DC 的时钟同步主要由从站完成（主站周期性对参考时钟做 ARMW/FRMW，SOEM 在过程数据帧里附带）；主站要做的是让**自己的发帧周期跟随参考时钟**（SOEM 示例里的 PI 调节思路）。在 CM 上有两种手段：
  1. 调周期定时器的相位/周期；
  2. 直接用 `Ethernet_setAddend()` 让 EMAC system time 跟随参考时钟频率，再用 PTP「目标时间」中断/PPS（`Ethernet_setTargetTimePPS` 等）在精确的 system-time 时刻触发周期任务 [推断，TRM 中 target-time 中断的触发与清除细节未核]。
- 相位步进：`Ethernet_updateSysTimePTP(..., addSub=false)` 做减法时，DWC EQoS 要求 update 寄存器填补码形式（Linux stmmac 对数字翻转填 `1e9 - ns`、秒填 `-sec`），TI 驱动只是把值原样写入（4209-4213）[未验证]；单调钟场景下建议只调频不跳相。
- 同一块 controlCARD 上：EMAC 的 PTP 时钟和片内 ESC 的时钟都来自同一个 Y1 25 MHz（经 U5），若 CM 主站直接接本卡 P0，两者无相对漂移 [推断]。

---

## F. controlCARD J4 的 PHY

| 项 | 结论 | 依据 |
|---|---|---|
| 器件 | **DP83822IRHBR**（BOM 备选 DP83822IRHBT），位号 **U17** | BOM `Rev.B\MCU063B(003)_BOM.xls`（文本提取 `research\04_work\bom003_strings.txt:563,610`）；`SCH` |
| 连接器 | **J4 = 以太网 RJ45**（Würth 7498010210A，带变压器和 LED）；EtherCAT P0 = **J5**（U19）、P1 = **J6**（U21） | `SCH`/`MCU063B_EtherCAT.SchDoc` 近似网表：U17 TD/RD → J4.3/4/7/8，U19 → J5，U21 → J6；BOM 中 J4/J5/J6 都是「Connector, RJ45, 1x1」 |
| 文档冲突 | SPRUIL8B Table 2 写「J4 = USB micro AB，J5 = Ethernet，J6 = EtherCAT P0/P1」，但同文档 Figure 5 标注「J4 – Ethernet Connector」，且原理图/BOM 都表明 J4 是以太网 RJ45 → **以原理图为准** | SPRUIL8B（scratchpad `spruil8\spruil8.txt:370-384`） |
| 接口 | **MII**（RX_DV/MII_MODE strap 默认 mode 1 → RMII_EN=0、XI_50=0）；XI 接 `ENET_PHY_CLK` = 25 MHz（Y1 → U5 CDCLVC1104 → ENET_PHY_CLK / P0 / P1 / F2838x 时钟） | `SNLS505H` Table 7-10；`MCU063B_Support.SchDoc` 网表 |
| PHY 地址 | **1**：COL/PHYAD0 内部上拉，默认 mode 4 → PHY_AD0=1；RX_D0..RX_D3（PHY_AD1..4）内部下拉，默认 mode 1 → 0。网表上这些脚除了接 MCU GPIO 外**没有外部 strap 电阻** | `SNLS505H` Table 7-10 及 §7.5.1（COL/LED_0/CRS/RX_ER 内部上拉，其余下拉）；EX2:195-199 注释；`SCH` 近似网表 |
| 自协商 | 开，通告 10/100 半/全双工（AN_EN=1 来自 RX_D3 默认、AN_1=1 来自 RX_D0 默认、AN_0=1 来自 LED_0 默认/外部上拉 R115） | `SNLS505H` Table 7-10、7-11 |
| Auto-MDIX | **开**（RX_ER 默认 mode 4 → AMDIX_EN=1；PHYCR 0x19 bit15） | `SNLS505H` Table 7-10、8-25 |
| 速率 | 10/100（不支持千兆）；EtherCAT 要求 100FD，软件只通告 100FD | |
| 其它 | FX_EN=0、EEE 关、FLD 关；MDIO 上拉 R112 到 3V3；`INT/PWDN` = GPIO108（上拉 R113）；`RESET_N` = GPIO119；LED_0 → J4 右 LED，LED_1 → J4 左 LED | `SCH` 近似网表 |
| ID | PHYIDR1 = 0x2000，PHYIDR2 = 0xA24x | `SNLS505H` Table 8-3/8-4 |
| MDC 上限 | **25 MHz**（T4 MDC Frequency 典型 2.5、最大 25 MHz） | `SNLS505H` §6.9（dp.txt:836） |
| 时延 | MII TX 48 ns（典型）、RX 194 ns（典型，Fast RX_DV） | `SNLS505H` §6.20/6.21 |

说明：原理图连接关系是用 `research\04_work\scripts\schdoc_net.py`（按 Altium SchDoc 记录做几何连通的近似脚本，拷到 scratchpad `cmemac\` 运行）提取的，个别网络（如 U17.31 RX_D1）没提取出来，也有跨页的误合并；结论里的 strap 部分以「没有外部 strap 电阻」为前提，**上板后用 SOR1 寄存器核对**（A.4 第 4 步）。

---

## G. 陷阱清单

1. **MDIO 分频**：getHandle 写 `configureMDIO(base, 1, 0, 0)`（ETH.c:1891-1892），`clockHigh` 是 CR 的 bit3（`ETHERNET_MDIO_ADDRESS_HIGHCLK_ENABLE_S = 11`，ETH.h:356；`CR_S = 8`，`HWE.h:817-818`）→ CR=0b1000 → 按 DWC EQoS 编码为 CSR/4 = **31.25 MHz**（CSR = CM 125 MHz：ETH.h:1707-1708 的 EEE 注释「125 MHz 填 124」也指向 CSR 时钟 = 125 MHz；另见 `E:\C2000\docs\clock_audit_f2838x_c2000ware_26.02.json` 的同一结论）。超过 DP83822 的 25 MHz 上限和 IEEE 的 2.5 MHz。**getHandle 之后**调 `Ethernet_configureMDIO(EMAC_BASE, 0, 1, 0)`（CSR/62 ≈ 2.02 MHz）或 `(0,5,0)`（≈1.01 MHz），再 `configurePHYAddress(1)`。lwIP 端口**根本没调这两个函数**（全目录无 `configureMDIO`），于是它在 PHY 地址 0、31 MHz MDC 下读 BMSR（`libraries\communications\Ethernet\third_party\lwip\utils\lwiplib.c:415,502`）[推断其结果不可靠]。另外一次 clause-22 访问约 64 个 MDC 周期，2 MHz 下约 32 µs、**阻塞忙等**，不要放进实时周期里查链路。
2. **Cache / MPU**：Cortex-M4 没有数据 cache，DMA 一致性无需维护（flash 预取/cache 与 SRAM 缓冲无关）。CM 的 ARMv7-M MPU 默认不开（`CM_init` 不碰它）。另有 CM 级「µDMA & EMAC MPU」（`driverlib_cm\cmmpu.h:5`，8 个 region），若有人使能，须给 S/E RAM 缓冲区放行。驱动的描述符结构体字段不是 `volatile`（ETH.h:877-882）：自己在循环里轮询 `des3` 时必须用 `volatile` 指针（伪代码已这样做）。驱动写完描述符后直接写尾指针寄存器，没有 `DSB`；M4 顺序执行、写缓冲按序排空，一般无问题 [推断]。
3. **RBSZ 与缓冲大小**：驱动从不为每个 RX 描述符写缓冲长度，DMA 按全局 RBSZ 写；默认 RBSZ=2048 B（ETH.c:858-859），而 TI 自带缓冲/lwIP pbuf 都是 1538 B（ETH.c:71；LWIF:697）→ 超长帧可越界写 [推断]。自建缓冲时令 `dmaBufferSize ×4 ≤ 实际缓冲`。
4. **初始化顺序 / 时钟依赖**：`Ethernet_resetModule()` 无超时忙等 `SWR`（ETH.c:3152-3159）；DWC EQoS 软复位需要所有时钟域（含 PHY 提供的 MII TX_CLK/RX_CLK）都在跑 [推断：Synopsys IP 的通常行为，TI 文档未明说]，TI 自己的例程注释也要求 PHY 时钟（EX1:19-25、EX10:22-27、IPCM:17-20）。PTP 相关函数忙等 `TSINIT/TSADDREG`（4150-4156、4288-4294），需要 ENETCLK。而 TI 的 CPU1 代码是**先 bootCM 后复用引脚/开 ENETCLK**（C1CFG:65-128），TI 的 IPC 例程里 CM 也是先 init 以太网后才 `IPC_sync`（IPCM:153,179 vs 216）——靠时间差侥幸。按 A.2 调整 CPU1 顺序，或 CM 先 `IPC_sync(IPC_CM_L_CPU1_R, IPC_FLAG31)` 再 init。
5. **RAM 初始化 / ECC**：E0 有 ECC、Sx/C0/C1 有奇偶校验（SPRSP14E §8.3.8.8/8.3.8.9）；`memcfg.h` 区分了 EMAC 读的不可纠正/可纠正错误（`MEMCFG_UCERR_EMACREAD` 等，`driverlib_cm\memcfg.h:169,174,189`）。CM boot ROM 只在 POR 时记录「RAM init complete」（`libraries\boot_rom\f2838x\revA\rom_sources\cm\F2838x_ROM\bootROM\source\cmbrom_system_boot.c:319-335`）。缓冲区在 DMA 读之前总是先被 CPU 写过（TX 先 memcpy，RX 由 DMA 写），一般不会读到未初始化单元；如需显式初始化，只能对**专用的 NOINIT 缓冲段**用 `MemCfg_initSections(MEMCFG_SECT_Sx)` + `MemCfg_getInitStatus()`（`driverlib_cm\memcfg.c:276-345`），它会清掉整个块。
6. **驱动的临界区回调**：若 `ptrCoreInterruptDisable/Enable` 传 `Interrupt_disableInProcessor/Interrupt_enableInProcessor`（所有 TI 例程都这么传，EX1:135-136），驱动会在每个函数结尾**无条件开中断**（如 2636-2639），甚至在填 RX 环时于调用 `pfcbGetPacket` 前开中断（2787-2790）——不能嵌套、在 ISR 里调用会提前开 PRIMASK。另外这两个函数是 `static inline bool`（`driverlib_cm\interrupt.h:176-205`），与 `void (*)(void)` 指针类型不符。单上下文轮询时传 NULL。
7. **例程里的未初始化变量**：`Ethernet_InitInterfaceConfig`（无 `clockSel`）、`Ethernet_Pkt_Desc`（无 `extendedFlags`）、`Ethernet_Statistics`（累加）都是栈上未初始化（EX1:95-100）→ 我们的代码一律 `memset`。
8. **驱动 RX/TX 回收的结构性问题**：自带 RX 回调共享单个包描述符（C.2）；`removePacketsFromTxQueue` 不看 OWN（B.2）；`retrieveRxPacket` 抹掉 FD/LD（C.3）；`submitRxPacket` 不写尾指针（C.1）；`Ethernet_setMACPacketFilter` 没有头文件原型（C.4）；getHandle 不保存 `handleApplication`（A.3）；`Ethernet_clearHandle/clearStatistics/configurePTP` 是空函数（ETH.c:2231-2246）。lwIP 端口里的 `PTR_SAFE_FOR_EMAC_DMA` 宏下限写成 `0x2000800`（少了一个 0，LWIF:208-209，且没被使用）。
9. **MII 引脚的输入限定（qualification）**：TI 以太网配置没设 ASYNC，TI ESC 配置却设了（A.1）。默认是同步到 SYSCLK。对 25 MHz MII 的时序是否有影响，TRM/E2E 中没查到明确说法 [未验证]；建议在我们的 CPU1 代码里对 MII 输入脚设 `GPIO_QUAL_ASYNC`（对外设功能无害），作为开放问题上板确认。
10. **PHY 复位脚毛刺**：C1CFG:120-128 先 `GPIO_setDirectionMode(OUT)` 再 `GPIO_writePin(1)`，输出锁存器复位值为 0 时会先输出一小段低电平 [推断]；`RESET_N` 最小复位脉宽 10 µs，几十 ns 的毛刺多半不触发复位，但顺序反过来更干净（A.2）。
11. **共享局域网 / 交换机**：ESC 数据手册明确：主站与第一个从站之间**不能使用非网管交换机**（ESC 不解析/交换 MAC 地址），把 ESC 直接接办公网会把广播帧反射回网络（ESC-I:1827-1836）。当前 J4 和 P0 都插在家用交换机上：功能性冒烟测试也许可行，但 EtherCAT 广播帧会泛洪全网、交换机 store-and-forward 加时延、局域网广播噪声会占满 8 个 RX 描述符（C.6）。**CM 主站的实测应使用 J4 ↔ 从站 IN 口的直连网线**。另外 SOEM v2.0.1 默认主 MAC 是 `01:01:01:01:01:01`（`third_party\SOEM\CMakeLists.txt:46`），SA 的 I/G 位为 1（组播源地址），某些交换机会丢弃此类帧；经交换机时应把 `EC_PRIMARY_MAC` 改成单播地址（直连时无所谓）。
12. **lwIP 例程的其它假设**：在主循环（线程态）里处理 RX/TX 队列（LWEX:412-435），ISR 只置标志（LWEX:438-462）；关 TBUE/NIE（LWEX:252-254）；手工清 `txDma[0].descCount`（LWEX:311，原因不明）；通用 ISR 里会停 MAC/DMA 再启动（`driver\enet.c` 的 `Ethernet_genericISRCustom`）。这些都不需要搬到 EtherCAT NIC 层。
13. **IPC/MSGRAM**：CM 以太网例程（EX1–EX10）本身不用 IPC，但都假设 CPU1 侧配置已先运行（EX1:15-18）。IPC 例程用 FLAG0 收命令（IPCM:104-105），而 `Device_bootCM` 也用 FLAG0 做启动握手（DEV.c:248-250）→ 我们的会合用 FLAG31，且在 CM 启动后再清标志。

---

## H. 与 SOEM 的对接：移植层与上游代码分离（回应用户的附注）

> 用户附注：「SOEM 移植到 CM 能做的话就尽量把移植层和原版用到的部分分开，这样后面还能从上游维护。」

建议结构（**SOEM 源码一行不改**，所有差异都在我们自己的目录里）：

```
E:\C2000\ecat_master\
  third_party\SOEM\                 ← v2.0.1 (49fc34923b97) 原样；升级 = 换 tag
  cm\soem_port\
     include\ec_options.h          ← 代替 CMake 从 include/soem/ec_options.h.in 生成的文件
                                      （EC_PRIMARY_MAC_ARRAY 等在这里定，见 SOEM CMakeLists.txt:46-47,105-120）
     osal\cm\osal.c, osal_defs.h   ← 由 SOEM osal/rtk 派生；时间源 = nic_time_ns()
     oshw\cm\nicdrv.c/.h, oshw.c/.h← 由 SOEM oshw/rtk 派生；rtk 端口本来就把硬件收敛到
                                      oshw_mac_init/oshw_mac_send/oshw_mac_recv 三个函数
                                      （SOEM oshw/rtk/oshw.h:23-25，nicdrv.c:95,263,325）
  cm\nic\nic_cm.c/.h               ← 本简报的 NIC 层（只依赖 driverlib_cm，不依赖 SOEM）
  cm\cpu1\                         ← CPU1 侧（时钟/复用/PHY 复位/bootCM/IPC_sync），cl2000 直接编
```

- 映射：`oshw_mac_init(priMAC)` → `nic_init()`；`oshw_mac_send()` → `nic_send()`；`oshw_mac_recv()` → `nic_poll_recv()`。兄弟目录的 SOEM 编译探针已经按同样的思路定义了 `ecbm_hal_mac_init/send/recv` 和 `ecbm_hal_time_us`（`research\02_soem_probe\port_bm\ecbm_hal.h`），`nic_*` 可 1:1 接上（`ecbm_hal_time_us = nic_time_ns()/1000`；`nic_send` 返回 0〔槽位满〕时由端口层回收后重试或返回 -1）。
- 升级 SOEM 时只需检查 `oshw`/`osal` 接口是否变化；`src/*.c` 直接用新版本编译。
- 许可：SOEM 为 GPLv3/商业双许可，TI 驱动为 BSD-3；NIC 层文件独立成单元也便于之后换许可或换主站栈。

---

## I. 伪代码（基于真实驱动 API）

下面的代码与 `E:\C2000\ecat_master\research\01_cm_emac_sketch\nic_cm_sketch.c` 一致，后者已用
`armcl -mv7M4 -me --float_support=none --abi=eabi -O2 --c99 --define=NIC_WAIT_CPU1_SYNC -I<cgt>/include -I<C2000Ware>/device_support/f2838x/common/include -I<C2000Ware>/driverlib/f2838x/driverlib_cm -c`
**编译通过（0 诊断）**，外部符号逐一核对存在于 `driverlib_cm\ccs\Release\driverlib_cm.lib`（`research\01_cm_emac_sketch\lib_symbols_check.txt`；memcpy/memset 来自 RTS）。**未链接、未上板。**

```c
#include "driverlib_cm.h"
#include "cm.h"

#define NIC_PHY_ADDR   1U
#define NIC_BUF_SIZE   1536U                                  // ≥1518，32 的倍数
#define NIC_RX_DESC    ETHERNET_DESCRIPTORS_NUM_RX_PER_CHANNEL // 8，库里固定
#define NIC_TX_SLOTS   4U                                     // ≤8，保证 waitQueue 为空
#define RDES3_PL_M 0x00007FFFU
#define RDES3_ES   0x00008000U
#define RDES3_LD   0x10000000U
#define RDES3_FD   0x20000000U
#define RDES3_CTXT 0x40000000U

#pragma DATA_SECTION(rxbuf, ".nicbuf")   // 链接到 S0..S3 / E0，绝不能是 C0/C1
#pragma DATA_ALIGN(rxbuf, 32)
static uint8_t rxbuf[NIC_RX_DESC][NIC_BUF_SIZE];
#pragma DATA_SECTION(txbuf, ".nicbuf")
#pragma DATA_ALIGN(txbuf, 32)
static uint8_t txbuf[NIC_TX_SLOTS][NIC_BUF_SIZE];
static Ethernet_Pkt_Desc rxpkt[NIC_RX_DESC], txpkt[NIC_TX_SLOTS]; // 每个缓冲一个
static volatile uint8_t txbusy[NIC_TX_SLOTS];
static uint32_t rxGive;
static Ethernet_Handle h;
static Ethernet_Device *dev;              // == &Ethernet_device_struct

/* ---- 驱动回调 ---- */
static Ethernet_Pkt_Desc *cbGetPacket(void)           // getHandle 内被调 8 次
{
    if (rxGive >= NIC_RX_DESC) return NULL;
    Ethernet_Pkt_Desc *p = &rxpkt[rxGive];
    memset(p, 0, sizeof *p);
    p->dataBuffer = rxbuf[rxGive]; p->bufferLength = NIC_BUF_SIZE; p->dataOffset = 0;
    rxGive++;  return p;
}
static Ethernet_Pkt_Desc *cbRxPacket(Ethernet_Handle a, Ethernet_Pkt_Desc *p)
{ (void)a; return p; }                                // 轮询不用，但不能为 NULL
static void cbFreeTx(Ethernet_Handle a, Ethernet_Pkt_Desc *p)
{ (void)a; txbusy[(uint32_t)p->pAppData] = 0; }

/* ---- 时间 ---- */
uint64_t nic_time_ns(void)                             // 秒/ns/秒 三读，防进位竞争
{
    uint32_t s1, ns, s2;
    do { s1 = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_SECONDS);
         ns = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_NANOSECONDS) & 0x7FFFFFFFU;
         s2 = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_SECONDS); } while (s1 != s2);
    return (uint64_t)s1 * 1000000000ULL + ns;
}

/* ---- 内部 ---- */
static void rx_kick(void)
{
    uint32_t st = HWREG(EMAC_BASE + ETHERNET_O_DMA_CH0_STATUS);
    if (st & ETHERNET_DMA_CH0_STATUS_RBU)
        Ethernet_clearDMAChannelInterrupt(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
            ETHERNET_DMA_CH0_STATUS_RBU | ETHERNET_DMA_CH0_STATUS_AIS);   // 必须一起清
    if (st & (ETHERNET_DMA_CH0_STATUS_RI | ETHERNET_DMA_CH0_STATUS_NIS))
        Ethernet_clearDMAChannelInterrupt(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
            ETHERNET_DMA_CH0_STATUS_RI | ETHERNET_DMA_CH0_STATUS_NIS);
    Ethernet_writeRxDescTailPointer(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
                                    &dev->rxDesc[NIC_RX_DESC]);         // 唤醒挂起的 RX DMA
}
static void tx_reap(void)
{
    Ethernet_DescCh *tx = &dev->dmaObj.txDma[ETHERNET_DMA_CHANNEL_NUM_0];
    if (tx->descQueue.count == 0) return;
    for (uint32_t i = 0; i < tx->descMax; i++)
        if (((volatile Ethernet_HW_descriptor *)tx->descFirst)[i].des3 & ETHERNET_DESC_OWNER)
            return;                                    // 驱动的回收不看 OWN，只能等全部释放
    Ethernet_removePacketsFromTxQueue(tx, ETHERNET_COMPLETION_NORMAL);   // → cbFreeTx()
    Ethernet_clearDMAChannelInterrupt(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
        ETHERNET_DMA_CH0_STATUS_TI | ETHERNET_DMA_CH0_STATUS_TBU | ETHERNET_DMA_CH0_STATUS_NIS);
}

/* ---- nic_init ---- */
int nic_init(const uint8_t mac[6])
{
    Ethernet_InitInterfaceConfig ic;  Ethernet_InitConfig *cfg;  uint16_t id1 = 0, st = 0;

    IPC_sync(IPC_CM_L_CPU1_R, IPC_FLAG31);          // CPU1：ENETCLK/引脚/PHY 已就绪（或让 CPU1 先配再 bootCM）

    memset(&ic, 0, sizeof ic);
    ic.ssbase = EMAC_SS_BASE;  ic.enet_base = EMAC_BASE;
    ic.phyMode = ETHERNET_SS_PHY_INTF_SEL_MII;  ic.clockSel = ETHERNET_SS_CLK_SRC_EXTERNAL;
    ic.peripheralNum = SYSCTL_PERIPH_CLK_ENET;
    ic.ptrPlatformPeripheralEnable = &Platform_enablePeripheral;
    ic.ptrPlatformPeripheralReset  = &Platform_resetPeripheral;
    /* ptrPlatformInterrupt*/ptrCoreInterrupt* = NULL：纯轮询、单上下文 */
    ic.interruptNum[ETHERNET_GENERIC_INTERRUPT] = INT_EMAC;
    ic.interruptNum[ETHERNET_TX_INTR_CH0] = INT_EMAC_TX0;  ic.interruptNum[ETHERNET_TX_INTR_CH1] = INT_EMAC_TX1;
    ic.interruptNum[ETHERNET_RX_INTR_CH0] = INT_EMAC_RX0;  ic.interruptNum[ETHERNET_RX_INTR_CH1] = INT_EMAC_RX1;

    cfg = Ethernet_initInterface(ic);               // 内含 DMA 软复位（需要 PHY 的 MII 时钟）
    Ethernet_getInitConfig(cfg);
    cfg->numChannels = 1;
    cfg->chInfo[ETHERNET_CH_DIR_RX][0].dmaBufferSize = NIC_BUF_SIZE / 4;   // RBSZ=1536 B
    /* 低时延实验：cfg->chInfo[ETHERNET_CH_DIR_TX][0].storeNForward = ETHERNET_MTL_TXQ_OPMODE_TSF_DISABLE;
                   cfg->chInfo[ETHERNET_CH_DIR_RX][0].storeNForward = ETHERNET_MTL_RX_Q_OP_MODE_RSF_DISABLE; */
    cfg->pfcbGetPacket = &cbGetPacket;  cfg->pfcbRxPacket = &cbRxPacket;  cfg->pfcbFreePacket = &cbFreeTx;
    rxGive = 0;
    if (Ethernet_getHandle((Ethernet_Handle)1, cfg, &h) != ETHERNET_RET_SUCCESS) return -1;
    dev = (Ethernet_Device *)h;
    if (rxGive != NIC_RX_DESC) return -2;

    Ethernet_configureMDIO(EMAC_BASE, 0, 1, 0);     // CSR/62 ≈ 2.0 MHz（覆盖写）
    Ethernet_configurePHYAddress(EMAC_BASE, NIC_PHY_ADDR);   // OR 写，之后只调一次

    for (int t = 0; t < 2000; t++) {                 // 等 PHY（复位后 ≥2 ms）
        id1 = Ethernet_readPHYRegister(EMAC_BASE, 0x02);
        if (id1 == 0x2000 && (Ethernet_readPHYRegister(EMAC_BASE, 0x03) & 0xFFF0) == 0xA240) break;
        DEVICE_DELAY_US(1000);
    }
    if (id1 != 0x2000) return -3;

    Ethernet_writePHYRegister(EMAC_BASE, 0x04, 0x0101);      // ANAR：只通告 100BASE-TX FD
    Ethernet_writePHYRegister(EMAC_BASE, 0x00, 0x1200);      // BMCR：AN enable + restart
    for (int t = 0; t < 5000; t++) {
        st = Ethernet_readPHYRegister(EMAC_BASE, 0x10);      // PHYSTS
        if ((st & 0x0011) == 0x0011) break;                  // link + AN done
        DEVICE_DELAY_US(1000);
    }
    if (!(st & 0x0001) || (st & 0x0002) || !(st & 0x0004)) return -4;   // 须 100M 全双工

    Ethernet_clearMACConfiguration(EMAC_BASE, ETHERNET_MAC_CONFIGURATION_RE | ETHERNET_MAC_CONFIGURATION_TE);
    Ethernet_setMACConfiguration(EMAC_BASE, ETHERNET_MAC_CONFIGURATION_FES |
                                            ETHERNET_MAC_CONFIGURATION_DM  |
                                            ETHERNET_MAC_CONFIGURATION_CST);     // 100M、FD、剥 FCS
    Ethernet_setMACConfiguration(EMAC_BASE, ETHERNET_MAC_CONFIGURATION_RE | ETHERNET_MAC_CONFIGURATION_TE);

    Ethernet_setMACAddr(EMAC_BASE, 0,
        (uint32_t)mac[4] | (uint32_t)mac[5] << 8,
        (uint32_t)mac[0] | (uint32_t)mac[1] << 8 | (uint32_t)mac[2] << 16 | (uint32_t)mac[3] << 24,
        ETHERNET_CHANNEL_0);
    /* 默认过滤已收广播、无 SA 过滤，EtherCAT 回程帧可收；无需混杂模式 */

    Ethernet_setConfigTimestampPTP(EMAC_BASE, ETHERNET_MAC_TIMESTAMP_CONTROL_TSCTRLSSR |
                                              ETHERNET_MAC_TIMESTAMP_CONTROL_TSCFUPDT, 20.0F);
    Ethernet_enableSysTimePTP(EMAC_BASE);
    Ethernet_setAddend(EMAC_BASE, 0x80000000U);     // 100 MHz × 2^31/2^32 × 20 ns = 1 s/s
    Ethernet_setSysTimePTP(EMAC_BASE, 0, 0);
    rx_kick();
    return 0;
}

/* ---- nic_send：拷贝一帧（DA..payload，不含 FCS），返回 len；0=槽位满；<0=错误 ---- */
int nic_send(const void *buf, int len)
{
    if (len < 14 || len > 1514) return -1;
    tx_reap();
    uint32_t s; for (s = 0; s < NIC_TX_SLOTS && txbusy[s]; s++) {}
    if (s == NIC_TX_SLOTS) return 0;
    memcpy(txbuf[s], buf, len);
    Ethernet_Pkt_Desc *d = &txpkt[s];
    memset(d, 0, sizeof *d);                         // extendedFlags 必须为 0
    d->dataBuffer = txbuf[s];  d->dataOffset = 0;
    d->bufferLength = d->validLength = d->pktLength = (uint32_t)len;
    d->numPktFrags = 1;  d->pktChannel = ETHERNET_DMA_CHANNEL_NUM_0;  d->nextPacketDesc = NULL;
    d->flags = ETHERNET_PKT_FLAG_SOP | ETHERNET_PKT_FLAG_EOP |
               ETHERNET_PKT_FLAG_SA_NO_INS | ETHERNET_PKT_FLAG_CRC_PAD_INS;   // MAC 补齐 60 字节 + FCS
    /* 需要发出时刻：d->flags |= ETHERNET_PKT_FLAG_TTSE; 回收后读 d->timeStampLow/High */
    d->pAppData = (void *)s;  txbusy[s] = 1;
    if (Ethernet_sendPacket(h, d) != ETHERNET_RET_SUCCESS) { txbusy[s] = 0; return -2; }
    return len;
}

/* ---- nic_poll_recv：取下一帧 0x88A4，拷到 buf，返回长度（不含 FCS）；0=无 ---- */
int nic_poll_recv(void *buf, int maxlen)
{
    Ethernet_DescCh *rx = &dev->dmaObj.rxDma[ETHERNET_DMA_CHANNEL_NUM_0];
    int ret = 0;
    while (ret == 0) {
        uint32_t d3 = ((volatile Ethernet_HW_descriptor *)rx->descFirst)[rx->indexRead].des3;
        if (d3 & ETHERNET_DESC_OWNER) break;                         // 没有新帧
        Ethernet_Pkt_Desc *p = Ethernet_retrieveRxPacket(rx, ETHERNET_COMPLETION_NORMAL);
        if (p == NULL) break;
        uint32_t len = d3 & RDES3_PL_M;
        if ((d3 & (RDES3_FD | RDES3_LD | RDES3_CTXT)) == (RDES3_FD | RDES3_LD) &&
            !(d3 & RDES3_ES) && len >= 14 && len <= (uint32_t)maxlen &&
            p->dataBuffer[p->dataOffset + 12] == 0x88 && p->dataBuffer[p->dataOffset + 13] == 0xA4) {
            memcpy(buf, &p->dataBuffer[p->dataOffset], len);
            ret = (int)len;
        }                                                            // 其它帧（ARP 等）直接丢
        p->nextBufferDiscarded = 0;
        Ethernet_submitRxPacket(rx, p);                              // 原缓冲还回，OWN=1
    }
    rx_kick();                                                       // RBU 恢复 + 写尾指针
    return ret;
}
```

后台任务（不在实时周期里）：每 100 ms 读一次 `PHYSTS` 判链路（约 32 µs 阻塞），链路断开时通知 SOEM 层。

---

## J. 待上板验证 / 开放问题

1. CPU1 顺序调整后 `Ethernet_initInterface()` 不再卡在 SWR；以及 TI 原顺序是否真的存在竞争（G.4）。
2. SOR1（0x0467）实际值是否为推算的 0x0FC3，PHY 地址是否为 1（F 节）。
3. MDC 实测频率（示波器量 GPIO105；注意板子归其它 agent 使用，需协调）。
4. `FES` 在 MII 模式下是否影响收发；`CST` 后 `PL` 是否确实不含 FCS。
5. MII 输入脚的 GPIO qualification 是否需要 ASYNC（G.9）。
6. store-and-forward 与 threshold 模式的实测往返时延差；TTSE 对非 PTP 帧是否给出发送时间戳。
7. EMAC DMA 能否访问 MSGRAM/flash（TRM SPRUII0 §3.12 / CM 章节未核）。
8. `Ethernet_updateSysTimePTP` 做减法时的补码要求（E.3）。
9. 直连 J4 ↔ 从站 IN 口的实际链路（自协商 100FD、Auto-MDIX）。

## 参考（外部）

- TI SPRSP14E（TMS320F2838x 数据手册）§8.3.8.8 Dedicated RAM (C0/C1 RAM)：https://www.ti.com/document-viewer/lit/html/SPRSP14E/GUID-A9887055-8ABD-469F-8311-3B4741229A8B
- TI SPRSP14E §8.3.8.9 Shared RAM (E0 and Sx RAM)：https://ti.com/document-viewer/lit/html/SPRSP14E/GUID-CF8F6101-BF88-44EB-B2FF-E266D31777DD
- Linux stmmac `dwmac4_descs.h`（DWC EQoS 4.x 描述符位定义，仅作交叉核对）：https://raw.githubusercontent.com/torvalds/linux/master/drivers/net/ethernet/stmicro/stmmac/dwmac4_descs.h
- TI SPRUII0F（F2838x TRM）目录页（本次未能读到 §3.12 正文）：https://ti.com/document-viewer/lit/html/SPRUII0F/GUID-20210106-SS0T-1FJT-TT1J-J0P6R1RTXSVW
