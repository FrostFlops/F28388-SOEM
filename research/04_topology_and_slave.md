# 04 拓扑与从站：EtherCAT 经普通交换机时的行为，以及 F28388D 片上 ESC 作为从站

日期：2026-12-09（第二次尝试；接续上次被 PC 崩溃打断的工作，复用了 `research/04_work/`、`research/esc_datasheet/` 和 scratchpad 里已有的下载件与提取文本，逐一核对过）

标记约定：
- 【实测】本次实际运行并看到的结果
- 【源码】/【文档】有 file:line 或文档章节出处
- 【推断】根据上面两类证据推理得到，没有在硬件上验证

本次没有碰任何 C2000 板子和调试器，没有在 end0 上发包，也没有改 end0 的任何配置。LubanCat 上只做了只读查询，外加一次不开混杂模式的被动抓包（`tcpdump -p`，见附录 A）。

---

## 0. 结论摘要

1. **交换机能用来做 bring-up，但只适合短时、低速率的测试（slaveinfo、读写 SII、读寄存器）**。ESC 不看也不改目的 MAC，只把源 MAC 的 bit1（locally administered 位）置 1，然后把帧从 P0 原路送回。学习型交换机对广播目的的 EtherCAT 帧要泛洪两次：去程一次，回程一次。功能上能通，Beckhoff 数据手册却明确写着“不能在主站和第一个从站之间放非网管交换机”（sec I 第 3 章，`research/esc_datasheet/sec1.txt:1831`）。原因不在帧到不了，而在副作用和不确定性。
2. **1–4 kHz 周期通信不要走家庭局域网**。每个周期有 2 个广播帧，也就是 2000–8000 帧/秒，会送到每台主机的 CPU，并被每个 Wi‑Fi AP 以基本速率发到空口。按 6 Mbit/s 基本速率粗算，1 kHz 时约占一个射频 50% 的空口；4 kHz 时超过 100%，该射频实际瘫痪（【推断】，计算见 §4.2）。
3. **用 LubanCat 现在的 end0 经交换机跑 IgH 是不行的**：end0 的 MAC `<end0-mac>` 本身已经是 locally‑administered 地址（bit1=1，【实测】）。IgH 用网卡 MAC 作源 MAC（`/root/ecat/igh/master/device.c:213`），ESC 置 bit1 后源 MAC 不变，于是 LubanCat 自己的 MAC 会在交换机的两个端口之间来回漂移（MAC flapping），SSH 会时断时续【推断】。SOEM 默认源 MAC 是 `01:01:01:01:01:01`（`third_party/SOEM/CMakeLists.txt:46`），这是一个组播地址，按规范不能当源地址用，交换芯片可能丢弃这种帧，Linux bridge 则一定丢弃（`net/bridge/br_input.c` 中 `br_handle_frame()` 的 `is_valid_ether_addr(h_source)` 检查）。
4. **单播目的 MAC 的技巧**：如果用“学习过的”单播地址作目的 MAC，交换机的同端口过滤一定会把去程或回程中的一个方向丢掉，因为 ESC 不改目的 MAC，去程和回程用的是同一个目的地址。只有“泛洪类”目的地址能通：广播、组播，或者一个从来不作为源地址出现的未知单播地址。用未知单播能大幅减轻对 Wi‑Fi 和主机 CPU 的骚扰，但所有有线端口仍然要泛洪，有些交换机还会对未知单播做限速（storm control），所以只能算降害手段（§4.4）。
5. **推荐拓扑**：
   - 阶段 1：LubanCat 加一块 USB 千兆网卡，**直连** 28388 的 P0（J5）。end0 和 SSH 完全不动，抓包就在这块 USB 网卡上做。内核已带 `r8152.ko` 和 `ax88179_178a.ko`【实测 modinfo】。
   - 阶段 2：同一块卡上 **J4（CM EMAC）用一根普通直连网线接 J5（P0）**。两片都是 DP83822，按 strap 都开了 Auto‑MDIX、10/100 自协商、MII 模式（§5.2，【源码：原理图网表】），直连线和交叉线都可以用。两片 PHY 和 MCU 共用同一个 25 MHz 有源晶振（经 CDCLVC1104 分配），频差为零，所以这个拓扑测不出 DC 漂移补偿。
   - 嗅探：在一个与家庭网隔离的小网里用带端口镜像的交换机，或者用 LubanCat 加两块 USB 网卡做 `tc mirred` 透明转发。不要用 Linux bridge（§5.3）。
6. **ESC 要应答需要的条件**：CPU1 必须开 ECAT 时钟（100 MHz）、把 ESC 的 GPIO 复用好、决定 ESC 归 CPU1 还是 CM、释放 ESC 复位。PHY 时钟来自板载振荡器（不靠 GPIO154），PHY 复位由 ESC_PHY_RESETN（GPIO155）驱动。SII EEPROM 是板上真实的 I2C 芯片 **U18 = CAT24C16（16 Kbit），接 GPIO150/151，WP 接地**。F2838x 的 ESCSS 没有 EEPROM 仿真（F28P65x 才有）。出厂时 EEPROM 是空白的（UG §3.1 第 6 步）。
7. **C2000Ware 26.02 里不需要 Beckhoff SSC 就能编出来的**只有 PDI HAL test 和 allocate‑to‑CM 两类例程。echoback、FoE、CiA402 的 `*_solution` 目录里只有 projectspec，需要 SSC Tool V5.12（ET9300，在 ETG 会员区下载）生成协议栈和 ESI。预编译的 echoback demo（.out）和对应 ESI 打包在 `ethercat_slave_ssc_and_demo_setup.exe`（BitRock 安装器）里。
8. **让它在我们的主站里“出现”为从站，最省事的路线是**：在 CPU1 上跑 PDI HAL test 例程，再用 SOEM 的 `eepromtool` 把 C2000Ware 自带的 `eeprom/f2838x_cpu1_pdi_test_app.bin` 写进 SII。整个过程不用 TwinCAT，也不用 SSC。之后从站停在 INIT（不跑状态机）。如果另加补丁打开 ESCSS 的 PDI_EMULATION，AL Status 会跟随 AL Control，应当能走到 OP，但没有 PDO（【推断】，§6.6）。

---

## 1. 证据与方法

| 来源 | 位置 | 用途 |
|---|---|---|
| Beckhoff ESC datasheet Section I（Technology）v2.5，2025‑07‑28 | `research/esc_datasheet/sec1.txt`（PDF 同目录） | 帧处理、环路控制、端口 0、SII、错误计数 |
| Beckhoff ESC datasheet Section II（Registers）v3.0，2020‑09‑10 | `research/esc_datasheet/sec2.txt` | 0x0100 forwarding rule，0x0141 device emulation |
| TI EtherCAT Slave Controller UG v2.01.00.00 | `C:\ti\C2000Ware_26_02_00_00\libraries\communications\Ethercat\f2838x\docs\EtherCAT_Slave_Controller_User_Guide.pdf`；pdftotext 结果 `research/04_work/ecat_ug.txt`（本次重新提取，逐字节相同） | 例程、EEPROM、SSC 流程 |
| C2000Ware 26.02 源码 | 下文逐条给出 file:line | ESC 初始化、时钟、GPIO |
| controlCARD 原理图与 BOM（Rev.B，装配变体 002/003） | `C:\ti\C2000Ware_26_02_00_00\boards\controlCARDs\TMDSCNCD28388D\Rev.B\`（PDF、`MCU062B_Altium\*.SchDoc`、BOM xls） | PHY strap、时钟树、EEPROM |
| 原理图网表（脚本近似提取） | `research/04_work/sch_nets_04.txt`（由 `research/04_work/scripts/schdoc_net.py` 生成） | 引脚到网络的对应 |
| SPRUIL8B（controlCARD 信息手册） | `research/04_work/ref/spruil8b.txt` | 时钟、接口编号 |
| DP83822 datasheet SNLS505H | `research/04_work/ref/dp83822_snls505h.txt` | strap、Auto‑MDIX、RESET_N |
| SOEM v2.0.1（49fc34923b97） | `third_party/SOEM/` | 帧头、MAC、DL 控制寄存器 |
| IgH 1.6.14（LubanCat `/root/ecat/igh`，52bd04b0d51c） | LubanCat | 帧头 |
| Linux 主线 `net/bridge/br_input.c` | WebFetch 自 GitHub torvalds/linux master | bridge 丢弃非法源 MAC |

关于原理图网表：`schdoc_net.py` 只按导线几何关系做连通性推断，会漏掉个别连接。例如 R133 的另一端它就没解析出来。凡是依赖网表的结论，都和 PDF 原理图文本、BOM 交叉核对过。

---

## 2. ESC 对帧做了什么（Beckhoff ESC 通用行为，F2838x 内部是 Beckhoff IP core）

### 2.1 不使用 MAC 地址；目的 MAC 不看也不改，源 MAC 的 bit1 置 1
- “The Beckhoff EtherCAT slave controllers only support direct mode addressing: neither a MAC address nor an IP address is assigned to the ESC”，并且“It is not possible to use unmanaged switches … because source and destination MAC addresses are not evaluated or exchanged by the ESCs”（`sec1.txt:1827-1833`）【文档】。
- 每个经过 EtherCAT Processing Unit（EPU）的帧，都会把源 MAC 的 bit1 置 1，即 `SOURCE_MAC[1]`，表示 locally administered（`sec1.txt:1848-1850`），目的是让主站区分发出去的帧和收回来的帧。目的 MAC 原样保留。
- ESC 支持 EtherCAT 帧（EtherType 0x88A4）、UDP/IP 封装的 EtherCAT（UDP 端口 0x88A4）和 VLAN tag。VLAN tag 会被忽略，不做修改（`sec1.txt:1844-1846`）。UDP 模式也不改 MAC，所以对交换机问题没有帮助（§4.4）。

### 2.2 帧是“边过边改”的（on‑the‑fly）
- 帧不在 ESC 内部存储，只有接收 FIFO 和 EPU 的延迟（`sec1.txt:1839-1842`）。
- TI 在 UG 表 8.4 里实测“frame communication time from PHY0 to PHY1”为 405 ns，包含两片 DP83822（`ecat_ug.txt` §8.2）【文档】。DP83822 自身 TX+RX 往返延迟约 242 ns（SPRUIL8B §4.1，`ref/spruil8b.txt:217-218`）。
- EtherCAT 物理层固定为 100 Mbit/s 全双工（`sec1.txt:1256`）。

### 2.3 环路控制：P1 没有链路时，帧从 P0 原路返回
- 每个端口要么 open，要么 closed。closed 的端口不收发，帧在内部转到下一个逻辑端口。DL Control 寄存器（0x0100:0x0101）里每个端口可设为 Auto / Auto‑close / Open / Closed。Auto 的含义是有链路就 open，没链路就 closed（`sec1.txt:1852-1918`；`sec2.txt` 表 18）。
- SOEM 在初始化时用 BWR 往 0x0101 写 0，把所有端口设为 Auto（`third_party/SOEM/src/ec_config.c:97`）【源码】。
- 所以在 J6（P1）不插线时，帧的路径是：P0 收 → EPU 处理 → P1（closed）→ 回环 → 从 P0 发回。这就是单从站最常见的回环。
- 如果所有端口都处于 closed 状态，P0 会被当作恢复端口强制打开（`sec1.txt:1918`）。

### 2.4 双端口 ESC 的帧处理顺序：0→EPU→1，1→0
- 表 10：两个端口时，“0 → EtherCAT processing unit → 1 / 1 → 0”（`sec1.txt:1934-1955`）。**从 P1 进来的帧不经过 EPU，直接从 P0 发出**，这是 forwarding direction。
- 由此得出一个很重要的推论【推断】：**绝对不要把 P0 和 P1 同时接到同一个交换机或局域网上**。P1 收到的局域网广播（包括非 EtherCAT 帧）会原样从 P0 送回交换机，交换机再泛洪给 P1，形成二层环路，造成真正的广播风暴，整个家庭网连同 SSH 都可能瘫痪。

### 2.5 非 EtherCAT 帧：默认“销毁”
- 0x0100[0] 是 forwarding rule，复位值为 1。值为 1 时，EtherCAT 帧照常处理，非 EtherCAT 帧被销毁，且每个帧的源 MAC bit1 都置 1。值为 0 时，非 EtherCAT 帧不处理、不修改直接转发，源 MAC 也不变（`sec2.txt:1416-1431`）【文档】。
- “销毁”的含义是：发送中止（截断），CRC 被改坏或补上一个坏 CRC，并打上 forwarded‑error 标记（`sec1.txt:6365-6372`）。也就是说，局域网里的每个广播帧进入 P0 后，ESC 都会往交换机回送一段坏 CRC 的残帧，交换机按 CRC 错误丢掉【推断】。这些帧可能会让 ESC 的错误计数器（0x0300 段）持续增长：sec I 表 57 的排版有错位，etherlab 邮件列表的描述也是“只在从站错误计数器里体现”。看到计数器在涨时不要误判为线缆问题。
- SOEM 对第 1 个从站写 DLCTL=1，即“kill non ecat frames for first slave”，对后面的从站写 0（`third_party/SOEM/src/ec_config.c:200-208`）【源码】。在 IgH 1.6.14 的 `master/*.c` 里用 grep 搜 `0x0100`/`0x0101` 没有找到写入，【推断】会保持复位值 1。
- 风险：只要有某个主站把这片 ESC 的 0x0100[0] 写成 0，而 P0 又在家庭网上，ESC 就会把所有广播原样反射回网络，而且源 MAC 不变。交换机会把各台主机的 MAC 学到 ESC 的端口上，造成全网的 MAC 漂移。家庭网里如果有两个 ESC 的 P0，还会互相反射形成风暴（见 §3.7）。Beckhoff 在 `sec1.txt:1836` 写的“Attaching an ESC directly to an office network will result in network flooding”，说的就是这类后果。

### 2.6 循环帧位（circulating bit）与 P0 的特殊性
- 只有当 P0 处于 Auto/Auto‑close 且因为没有链路而被关闭时，ESC 才会在 EtherCAT 帧里置 circulating 位，再次遇到置位的帧就把它销毁（`sec1.txt:2028-2058`、`2102-2112`）。在交换机拓扑下 P0 有链路，处于 open 状态，**这个保护机制不会生效**。
- “Port 0 must not be left intentionally unconnected”（`sec1.txt:2066`）。本拓扑里 P0 接主站，没有问题。

### 2.7 PHY 地址约定
- ESC 访问逻辑端口 x 的 PHY 时，用的地址是 `x + PHY address offset`，offset 通常为 0（`sec1.txt:2592-2626`）。F2838x 的 offset 在 `ESCSS_MISC_CONFIG.PHY_ADDR[10:6]`（`driverlib/f2838x/driverlib/inc/hw_esc_ss.h:352-353`），写入它的 API 是 `ESCSS_configurePhyAddressOffset()`（`driverlib/f2838x/driverlib/escss.h:1787`）。C2000Ware 的 HAL 没有调用这个 API，所以 offset 保持默认值（【推断】默认为 0）。板上的 strap 正好是 P0=0、P1=1（§6.2）。

---

## 3. 学习型交换机对这些帧的反应

### 3.1 主站发出的帧
- SOEM 的目的 MAC 固定为 `ff:ff:ff:ff:ff:ff`，源 MAC 是 `priMAC`，EtherType 是 0x88A4（`third_party/SOEM/oshw/linux/nicdrv.c:205-216`）。priMAC 来自 CMake 缓存变量 `EC_PRIMARY_MAC`，默认值 `01:01:01:01:01:01`（`third_party/SOEM/CMakeLists.txt:46-47`、`include/soem/ec_options.h.in:110-122`）。
- IgH 的目的 MAC 是 `ff:ff:ff:ff:ff:ff`（`master/device.c:149`），源 MAC 是网卡自己的 MAC（`master/device.c:213`），EtherType 0x88A4（`master/device.c:148`）【源码，LubanCat 上的 IgH 1.6.14】。
- 交换机对广播的处理是泛洪到同一 VLAN 的所有端口（入端口除外），包括 ESC 端口、路由器 / 上联端口、每个 AP，以及路由器的 CPU 端口。

### 3.2 ESC 返回的帧
- 返回帧的目的 MAC 仍是广播，源 MAC 是 `SA|0x02`。交换机再泛洪一次（ESC 端口除外），其中包括主站端口，于是主站收到经过处理的帧。【推断】所以链路上功能是通的：**每个 EtherCAT 帧在整个局域网里出现 2 次**。
- 交换机永远不会把帧送回入端口，所以主站收不到自己发出的原始帧，只收到 ESC 处理过的那一份。

### 3.3 MAC 学习
| 主站 | 去程源 MAC | 回程源 MAC | 交换机学习结果 | 问题 |
|---|---|---|---|---|
| SOEM 默认 | `01:01:01:01:01:01`（组播位=1） | `03:01:01:01:01:01` | 规范上组播地址不能作源，交换机不应学习；具体行为取决于芯片 | 有的交换机可能直接丢弃源 MAC 为组播的帧，表现为 WKC=0（【推断】，取决于具体交换机）。**Linux bridge 一定丢弃**：`br_handle_frame()` 里 `if (!is_valid_ether_addr(eth_hdr(skb)->h_source)) { reason = SKB_DROP_REASON_MAC_INVALID_SOURCE; goto drop; }`【源码，WebFetch】 |
| IgH 绑在 LubanCat end0 上 | `<end0-mac>`（bit1 已为 1）【实测】 | **与去程完全相同** | 交换机在 LubanCat 端口和 ESC 端口之间每周期来回改学 | MAC flapping。每次回程帧之后，到下一个去程帧之前，发给 LubanCat 的单播（SSH）会被交给 ESC 端口，然后被 ESC 销毁。有 loop‑detection 功能的交换机可能直接关掉端口【推断】 |
| 推荐（必须经过交换机时） | 一个单播、bit1=0、局域网里不存在的地址 SA₀ | SA₀\|0x02 | 两个地址分别学在两个端口上，互不冲突 | 要确保 SA₀\|0x02 不等于任何真实设备的 MAC。**特别注意不能选 `<end0-mac 清掉 bit1 后的地址>`**：它置 bit1 后正好等于 LubanCat 的 MAC |

SOEM 的源 MAC 可以在 CMake 配置时用 `-DEC_PRIMARY_MAC=xx:xx:xx:xx:xx:xx` 修改，不用改上游源码。这和用户要求的“把移植层和上游用到的部分分开，以后还能从上游维护”是一致的。CM 端口同理：MAC 的选择放在我们自己生成的 `ec_options.h` 和自己的 oshw/nicdrv 端口层里，不动 vendored 的 SOEM 树。

### 3.4 存储转发延迟（每周期两次）
线速时间是确定的：最小帧 64 B，加前导码和 IFG 共 84 B，在 100M 上是 6.72 µs，在 1G 上是 0.672 µs；1518 B 帧在 100M 上是 123 µs，在 1G 上是 12.3 µs。

【推断】主站 1G、ESC 100M、经过一台存储转发交换机（固有延迟记作 Lsw，普通千兆交换机一般是几 µs，未实测）时：
- 经交换机：`t ≈ L/1G + Lsw + L/100M + ~0.5 µs(ESC) + Lsw + L/1G`
- 直连（主站网卡协商到 100M）：`t ≈ L/100M + ~0.5 µs`
- 两者的差 ≈ `2·L/1G + 2·Lsw`。小帧大约多 10 µs，1500 B 帧大约多 30 µs。如果主站这一侧的端口也是 100M，差值就变成 `2·L/100M + 2·Lsw`，也就是经典的“两次存储转发序列化”，1500 B 帧要多出约 250 µs。
- 排队抖动：发往 ESC 端口（100M）的队列里，只要排着一个局域网广播的大帧，就要多等最多约 123 µs。【实测】20 s 被动抓包里，局域网广播和组播约 6 帧/秒（附录 A），所以碰上排队的概率低，但不是零。
- 对 1 ms 周期来说，这些都可以接受。对 4 kHz（250 µs 周期）来说，再叠加 LubanCat 非 RT 内核的调度抖动就偏紧了。另一个 agent 在 `/root/ecat/cyclictest/` 里的 cyclictest 结果：绑核时最大约 20–30 µs，不绑核时最大约 500–570 µs。

### 3.5 丢帧
- 交换机丢帧的可能原因：出口队列溢出；storm control（很多路由器内置交换机、智能交换机对广播或未知单播有限速）；PAUSE 流控（如果交换机向 LubanCat 发 PAUSE，end0 上的所有流量包括 SSH 都会被暂停）。SOEM 在配置阶段会重试，到 PDO 阶段丢一帧就表现为该周期 WKC 不对。
- 交换机让主站一侧的链路始终保持 up：从站掉电或者拔线时，主站看到的不是 link down，而是“帧丢了”（etherlab‑users 2016‑02 的讨论里也提到这一点）。

### 3.6 slaveinfo、1 kHz PDO 和 DC 经过交换机时的情况
- slaveinfo、读 SII、读写寄存器：**可行**。SOEM 的单次往返超时是毫秒级（`EC_TIMEOUTRET` 2000 µs），交换机带来的几十 µs 不成问题。总流量是几秒内的突发，对家庭网是短暂的（【推断】）。
- 1 kHz PDO：功能上应该能跑，但会持续污染全网（§4），不推荐。
- DC：只有一个从站时，参考时钟就是这片 ESC，主站和第一个从站之间的传播延迟不参与 DC 计算。交换机对 DC 算法本身是透明的，只会增加帧到达时刻相对 SYNC0 的抖动（§3.4）。【推断】1 kHz 加一个合理的 SYNC0 shift 没问题，4 kHz 不建议。

### 3.7 同一广播域里有多个 ESC 或多个主站
- 广播能到的每一个 ESC 的 P0，都会各自处理并返回一份，而且每一个都认为自己是自动增量地址的位置 0。主站会收到多份 index 相同的回帧：SOEM 只按 index 匹配（`oshw/linux/nicdrv.c:426-460`），多出来的那份走到“strange things happened”分支，或者被错配到后面复用同一 index 的帧上。APWR 写站地址时，多个 ESC 会被写成同一个地址【推断】。C2000Ware 26.02 里有 `libraries/communications/Ethercat/f28p65x`，说明 F28P65x 也有 ESC。另一块卡（TMDSCNCD28P65X）的 EtherCAT 口如果也接在家庭网上，就会出现这种情况（这块卡有没有 EtherCAT RJ45 口，本次没有核实）。
- 两个主站在同一个广播域里时，彼此能收到对方的帧（SOEM 打开了 promisc），index 会串扰。**上硬件之前，必须和另一个 agent / 用户确认当时只有一个主站、一个 ESC 在线。**
- 【实测】04:09 时在 LubanCat 上用 `tcpdump -p` 看了 20 s EtherType 0x88A4，结果是 0 帧，说明当时局域网里没有正在运行的 EtherCAT 主站（广播 EtherCAT 帧本应泛洪到 LubanCat）。

---

## 4. 对家庭局域网的副作用（1–4 kHz）

### 4.1 有线主机
- 每周期 2 个广播帧（去程和回程），1 kHz 时是 2000 帧/秒，4 kHz 时是 8000 帧/秒。网卡不会过滤广播，这些帧全部进入主机，由协议栈按未知 EtherType 丢弃。台式机扛得住，但会持续产生中断和唤醒，对笔记本和 NAS 的省电不利。带宽本身很小：64 B × 2000 帧/秒约 1 Mbit/s。
- 路由器 / 网关的内置交换机通常会把广播也送一份给它的 CPU 端口，低端路由器的 CPU 占用会上升【推断】。

### 4.2 桥接在局域网上的 Wi‑Fi AP（主要问题）
- 802.11 的广播和组播以基本速率（basic rate）发送，没有 ACK，也不重传，每个 AP 的每个射频都要发一遍，mesh 系统还要再经回程转发（RFC 9119 及相关 IETF 草案的结论）。
- 【推断，粗算】一个 EtherCAT 最小帧在空口上约 82 B（802.11 头 24 B + LLC/SNAP 8 B + 46 B + FCS 4 B）：
  | 基本速率 | 单帧空口时间（含 DIFS 和平均退避） | 1 kHz（2000 帧/秒） | 4 kHz（8000 帧/秒） |
  |---|---|---|---|
  | 1 Mbit/s DSSS（2.4 GHz 兼容 11b 时） | 约 1.2 ms | 约 240% → 射频瘫痪 | 瘫痪 |
  | 6 Mbit/s OFDM | 约 0.24 ms | 约 48% | 约 190% → 瘫痪 |
- 另外，有的 AP 会做 multicast‑to‑unicast 转换，每个关联终端各发一份，开销还要乘以终端数。终端在省电模式下，广播会被攒到 DTIM 时成批发送。
- 结论：**周期性 EtherCAT 绝不能跑在家庭网上**。slaveinfo 之类的短突发影响有限，但也最好避开有人在用 Wi‑Fi 的时段。

### 4.3 有没有“单播目的 MAC”这条路？
同端口过滤是这样工作的：交换机查目的 MAC，发现它就学在入端口上时，直接丢弃该帧。

| 目的 MAC 的选择 | 去程（主站 → ESC） | 回程（ESC → 主站，目的 MAC 不变） | 结果 |
|---|---|---|---|
| 主站自己的 MAC | 目的地址学在主站端口 = 入端口 → **丢** | — | 不通 |
| `SA_m\|0x02`（ESC 回帧时作为源地址被学到 ESC 端口） | 第一次泛洪能到；之后被单播送到 ESC 端口 | ESC 端口 = 入端口 → **丢** | 第一个周期之后就不通 |
| 任何一个“学过的”单播地址 | 只能送往一个端口 | 去程和回程用同一个目的地址，必然有一个方向撞上同端口过滤 | 不通（ESC 不改目的 MAC，这是根本原因） |
| 广播 / 组播 | 泛洪 | 泛洪 | 通，但会污染 Wi‑Fi |
| **从未作为源地址出现过的未知单播 X**（例如 `02:xx:…` 的 LAA） | 按未知单播泛洪 | 仍未知，泛洪 | **通**（【推断】） |

用 X 的效果【推断】：
- 有线主机的网卡会在硬件里把 X 过滤掉，不占 CPU。基于 Linux mac80211/hostapd 的 AP 收到发往非关联终端的单播会直接丢弃，不上空口（未实测）。
- 局域网里的每个有线端口仍然要收到这些帧（带宽约 1 Mbit/s，可以忽略）。
- 主站网卡必须能收目的地址为 X 的帧：要么开 promisc（SOEM 本来就会开），要么把 X 加进网卡的单播过滤表。
- 有的交换机会对 DLF/未知单播做限速或干脆不泛洪，这时就会丢帧。
- 改动的位置：SOEM 的目的 MAC 写死在端口层 `oshw/linux/nicdrv.c:210-212`，属于端口层，可以在我们自己的端口层里改，不动上游。IgH 的目的 MAC 写在核心代码 `master/device.c:149`。
- UDP/IP 封装模式不改变这个结论，因为 ESC 同样不改目的 MAC。

**结论：未知单播 X 能明显减轻对 Wi‑Fi 和主机的骚扰，可以作为“万不得已必须经过家庭网”时的降害手段。但它取决于交换机的行为，不作为推荐方案。** 推荐方案是不经过家庭网（§5）。

---

## 5. 分阶段推荐拓扑

### 5.0 现在（板子被另一个 agent 占用）
只用 LubanCat 上自建的 netns 加 veth（例如已有的 `ecigh` 命名空间）。end0 上不发任何 EtherCAT 帧，不改 end0 的任何配置。另外注意：**SOEM 的 Linux 端口会给接口打开 IFF_PROMISC**（`third_party/SOEM/oshw/linux/nicdrv.c:162-167`），所以将来任何时候都不能把 SOEM 指向 end0，除非用户明确同意。

### 5.1 阶段 1：LubanCat SOEM → 28388 P0
- **首选：USB 3.0 千兆网卡（RTL8153 / AX88179），用网线直连 J5（P0）**。
  - 内核已有 `r8152.ko`、`ax88179_178a.ko`（`/lib/modules/6.18.60-current-rockchip64/kernel/drivers/net/usb/`），并且有 5 Gbit/s 的 xHCI 根集线器【实测 modinfo / lsusb -t】。
  - 点对点连接，没有交换机，不污染家庭网，end0 和 SSH 完全不受影响。
  - 嗅探：直接在这块 USB 网卡上 `tcpdump`，发出和收回的帧都能看到。对比 SOEM 行为时，主站侧的抓包就够用。
  - 注意：USB 网卡有 URB 批处理和中断合并，延迟和抖动比板载 GMAC 大（【推断】几十到几百 µs）。1 kHz 下的 slaveinfo 和 PDO 没问题，4 kHz 加 DC 的余量会小一些。
- 次选（不买硬件）：经过家庭交换机，**只做 slaveinfo 级别的短测试**，并且必须同时满足：
  1. 用户明确同意 SOEM 在 end0 上开 promisc 并发 0x88A4 帧（这违反当前的硬规则 2，只能等板子空闲后由用户决定）；
  2. 广播域里只有这一片 ESC，P1（J6）不接任何东西；
  3. 用 `-DEC_PRIMARY_MAC` 把源 MAC 改成单播、bit1=0、且置 bit1 后不等于 `<end0-mac>` 的地址；
  4. 不跑周期性 PDO；
  5. 测试期间另开一个 SSH 会话盯住连通性，一旦异常立即停止。

### 5.2 阶段 2：CM 主站（J4）→ 同一块卡上的 P0（J5），用直连网线
- **Auto‑MDIX**【源码：原理图网表加 DP83822 datasheet】：
  - J4 的 PHY U17（DP83822）的 RX_ER（pin 28）只接 MCU_GPIO113，没有外部 strap 电阻（`04_work/sch_nets_04.txt`）。RX_ER 有内部上拉，取默认 mode 4，即 AMDIX_EN=1。
  - P0 的 PHY U19 的 RX_ER 经 R122（2.2 k）上拉，也是 mode 4，AMDIX_EN=1。P1 的 U21 经 R147 上拉，同样开启。
  - strap 表见 `ref/dp83822_snls505h.txt:2649-2880`；“COL, LED_0, CRS and RX_ER have internal pullup”见 `:2662`。
  - 所以**直连线和交叉线都可以用**。
- **速率**：两边的 strap 都是 AN_EN=1、AN_1=1、AN_0=1，即通告 10/100 半双工和全双工，会协商到 100 Mbit/s 全双工，这正是 ESC 要求的（`sec1.txt:1256`）。CM EMAC 的 MAC 层要按 PHY 的协商结果配置为 100 Mbit/s 全双工。
- **PHY 地址**：
  - J4 PHY 是 1。COL 默认上拉，即 PHY_AD0=1，DP83822 的默认地址就是 1（`ref/dp83822_snls505h.txt:2980`）；TI 例程也用地址 1（`driverlib/f2838x/examples/cm/ethernet/ethernet_ex2_phy_loopback.c:197-199`）。
  - P0 PHY 是 0：COL 经 R136 下拉，RX_D0/D2/D3 经 R132/R134/R135 下拉。RX_D1 经 R133（BOM 里属于 2.2 k 那一组，网表没解析出另一端），按与 P1 对称的设计推断它接 GND。
  - P1 PHY 是 1：COL 经 R146 上拉。
  - J4 PHY 和 ESC 的两片 PHY 不在同一条 MDIO 总线上：J4 用 GPIO105/106，ESC 用 GPIO152/153。
- **时钟**：一个 25 MHz 有源晶振 Y1 经 U5（CDCLVC1104，1:4 扇出）同时驱动四路：J4 PHY 的 XI（经 R35）、P0 PHY（经 R38→R30）、P1 PHY（经 R40→R34），以及 MCU 的 X1（经 R42→R43）（`04_work/sch_nets_04.txt`，Support 页）【源码】。
  - BOM 里 R29/R33（GPIO154 到 PHY 的备选路径）、R39（20 MHz 备选）和 R47、可选的 ADC RC 滤波电容、FID 列在同一个尾部分组里，而 R30/R34/R43 在 0 Ω 的大组里（`04_work/ref/bom_MCU063B_003_strings.txt`；002 变体相同）。由此【推断】R29/R33 未贴，GPIO154 的 ESC_PHY_CLK 输出在这块卡上不接 PHY。这和 SPRUIL8B §3.2 “allows both to share the 25 MHz clock input”（`ref/spruil8b.txt:121-125`）一致。
  - 后果：**主站（CM）和 ESC 同源时钟，频差为零。在这个拓扑上 DC 的漂移补偿“看起来永远完美”，证明不了主站的漂移跟踪是对的**。要验证漂移跟踪，得回到阶段 1，用 LubanCat 的独立晶振。
- **CPU1 必须同时把两件事初始化好，因为 ESC 留在 CPU1，CM 只做主站**：
  - 引脚不冲突：EMAC 用 GPIO44/75/105/106/108–124（`driverlib/f2838x/examples/c28x/cm_common_config_c28x/cm_common_config_c28x.c:84-128`），ESC 用 GPIO125–168（`libraries/communications/Ethercat/f2838x/source/ethercat_slave_cpu1_hal.c:1082-1210`）。
  - **时钟有冲突，这是一个坑**：
    - `ESC_initHW()` 会把 AUXPLL 改成 500 MHz（25×20，`ethercat_slave_cpu1_hal.c:1071-1073`），再除以 5 得到 100 MHz 的 ECAT 时钟（`:1263`）。
    - 而 `Device_init()` 把 AUXPLL 设为 125 MHz，CMCLK 取 AUX/1（`device_support/f2838x/common/source/device.c:135,141`，`include/device.h:264-273`）。
    - 如果 CM 已经从 AUX/1 运行，再调用原版 `ESC_initHW()`，CM 会被推到 500 MHz【推断】。
    - 正确的做法：ECAT 时钟改用 SYSPLL/2，这是 `examples/f2838x_cpu1_allocate_ecat_to_cm/f2838x_cpu1_allocate_ecat_to_cm.c:200` 的写法；AUXPLL 保持 125 MHz 给 CM；ENET 时钟用 SYSPLL/2（`cm_common_config_c28x.c:82`）。
    - 合并后的 CPU1 初始化代码放在我们自己的目录里，不改 C2000Ware 的 HAL。
  - ESC 换了属主（CPU1↔CM）之后必须断电重启（UG 第 5 章“Example is getting stuck when attempting to enable ESCSS debug access”，`ecat_ug.txt`）。
- CM 侧的 MDIO 分频要按时钟审计的提醒设置好（`docs/clock_audit_f2838x_c2000ware_26.02.json`；例程用 `Ethernet_configureMDIO(EMAC_BASE,0,5,0)`，见 `ethernet_ex2_phy_loopback.c:190-193`）。EMAC 不要启用源地址插入或替换（`MAC_Configuration.SARC`，`driverlib_cm/inc/hw_emac.h:346-347`），也不要设置 DBF（`:382`），否则 SOEM 的源 MAC 或广播回帧会被改掉或丢掉。

### 5.3 阶段 2 的嗅探方案
| 方案 | 做法 | 优点 | 缺点和注意事项 |
|---|---|---|---|
| A. 带端口镜像的智能交换机，**放在隔离的小网里，不连家庭网** | J4 接交换机端口 1，P0 接端口 2，镜像端口接 LubanCat 的 USB 网卡 | 抓到的是线上原样的帧，接线简单 | 在主站和 ESC 之间多了一台交换机：会带来 §3 的 MAC 学习问题和存储转发延迟（小帧多几 µs）；交换机自己的管理帧和 LLDP 也会进 ESC（会被销毁）。TP‑Link Easy Smart 系列（如 TL‑SG105E）的镜像口仍会收发普通流量，比如广播（TP‑Link 社区反馈） |
| B. LubanCat 加两块 USB 网卡做透明转发 | 用 `tc qdisc add dev X ingress` 加 `matchall action mirred egress redirect dev Y`，双向各配一条，在任一网卡上 tcpdump | 不需要额外交换机；绕开了 bridge 的源 MAC 合法性检查和 MAC 学习 | 软件转发引入几十到几百 µs 的抖动（非 RT 内核加 USB）。需要的模块 `act_mirred`/`sch_ingress`/`cls_matchall` 都有【实测 modinfo】。【推断】可行，未测试 |
| C. Linux bridge 做内联 | `ip link add br type bridge` | 配置简单 | **SOEM 默认源 MAC 是组播地址，会被 `br_handle_frame()` 直接丢弃**。还有 MAC 学习、STP 等问题，不推荐 |
| D. 无源或有源 100BASE‑TX TAP | 两个方向分别输出到两个抓包口 | 完全透明 | 需要专门硬件和两块抓包网卡 |
| E. 不抓线，靠两端自记录 | CM 侧把收发帧记到 RAM 环形缓冲；主站读 ESC 的错误计数器（0x0300 段） | 零硬件 | 看不到线上的真实情况 |

另有一个可选的“阶段 1.5”：先把 CM（J4）接到 LubanCat 的 USB 网卡上，USB 网卡放在一个 netns 里，跑软件反射器或模拟器（LubanCat 上已有 `igh_reflect.sh` 这类脚本）。这样能在真 ESC 之前先把 EMAC 驱动和 SOEM 端口层调通【推断】。

---

## 6. F28388D 片上 ESC 作为从站

### 6.1 要让 ESC 在线上应答，必须先跑什么（CPU1 一侧）
按 `ESC_initHW()`（`libraries/communications/Ethercat/f2838x/source/ethercat_slave_cpu1_hal.c`）和 allocate 例程整理：
1. 系统时钟：`SysCtl_setClock(DEVICE_SETCLOCK_CFG)`，200 MHz（`:1054`）。打开外设时钟 `Device_enableAllPeripherals()`（`:1064`），其中包括 `SYSCTL_PERIPH_CLK_ECAT`（`device_support/f2838x/common/source/device.c:389`）。
2. ECAT 时钟设为 100 MHz：`SysCtl_setECatClk(DIV_5, AUXPLL(500 MHz), ESC_USE_INT_PHY_CLK)`（`:1263`），或者 `SysCtl_setECatClk(DIV_2, SYSPLL, …)`（`f2838x_cpu1_allocate_ecat_to_cm.c:200`）。
3. GPIO 复用：
   - ESC_PHY_CLK GPIO154（`:1082`，本卡上不接 PHY，§5.2）
   - ESC_PHY_RESETN GPIO155（`:1087`）
   - I2C EEPROM SDA/SCL GPIO150/151，带上拉（`:1092-1097`）
   - P0 MII GPIO156–168，P1 MII GPIO129–142
   - LINKSTATUS GPIO148/149
   - LINK/ACT LED GPIO143/144
   - MDIO GPIO152/153
   - SYNC0/1、LATCH0/1 GPIO125–128（`:1205-1212`，可选，便于用示波器看 SYNC0）
4. ESC 属主：默认归 CPU1。如果要归 CM，用 `SysCtl_allocateSharedPeripheral(SYSCTL_PALLOCATE_ETHERCAT, 1)`（`f2838x_cpu1_allocate_ecat_to_cm.c:185-186`），由 CPU1 设置并启动 CM。
5. EEPROM 容量：`ESCSS_configureEEPROMSize(…, ESCSS_LESS_THAN_16K)`（`:1269`）。
6. 复位 ESC：`ESC_resetESC()` 即 `SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_ECAT)`（`:942`, `:1274`）。复位释放后，ESC 开始工作，通过 I2C 加载 EEPROM，并释放 PHY_RESETN。按 sec I 的启动时序：“Release RESET … EtherCAT communication begins, master can access ESC registers”，而“Only upon successful EEPROM loading: … Process data RAM becomes accessible”（`sec1.txt:6820-6840`）。
7. `ESCSS_initMemory()`（`:1291`）之后，等待 EEPROM 加载完成，带超时（`:1305`；`ESC_loadedCheckEEPROM()` 读 0x0110[0] 和 0x0502[12]）。

### 6.2 PHY（P0=U19，P1=U21，都是 DP83822IRHBR）
- **时钟**：来自 25 MHz 有源晶振经 CDCLVC1104 的分配（§5.2），与 MCU 共源，满足“ESC 与 PHY 必须同源”的要求（UG `ecat_ug.txt:112-114`；SPRUIL8B §3.2）。只要板子上电就有时钟，不依赖固件。
- **复位**：两片 PHY 的 RESET_N 都接 MCU_GPIO155（`sch_nets_04.txt`）。DP83822 的 RESET_N 有内部上拉（`ref/dp83822_snls505h.txt:336-340`，类型“I, PU”）。【推断】上电后 GPIO155 还没被复用为 ESC_PHY_RESETN 时，PHY 已经脱离复位、可以建立链路。ESC 复位释放过程中 PHY 会再被复位一次，并重新采样 strap。
- **strap**（都是 2.2 k 单电阻；判定规则见 `ref/dp83822_snls505h.txt:2694-2730`）：
  | 引脚 | U19（P0） | U21（P1） | 含义 |
  |---|---|---|---|
  | COL | R136 下拉 → mode1 | R146 上拉 → mode4 | FX_EN=0；PHY_AD0：0 / 1 |
  | RX_D0/D1/D2/D3 | 下拉 → mode1 | 下拉 → mode1 | AN_1=1、PHY_AD1..4=0、EEE=0、FLD=0、AN_EN=1 |
  | LED_0 | R137 上拉 → mode4 | R160 上拉 → mode4 | AN_0=1；同时作为 link 输出，送 GPIO148/149（ESC LINKSTATUS）和 RJ45 右灯 |
  | CRS | R123 上拉 | R145 上拉 | LED_CFG |
  | RX_ER | R122 上拉 → mode4 | R147 上拉 → mode4 | **AMDIX_EN=1**，RGMII_EN=0 |
  | RX_DV | R131 下拉 → mode1 | R155 下拉 → mode1 | MII（RMII_EN=0），XI 为 25 MHz |
  
  结果：P0 地址 0，P1 地址 1；自协商开启，通告 10/100 半/全双工；Auto‑MDIX 开启；接口为 MII。这和 ESC 默认的 PHY 地址 offset 0 吻合。
- **MDIO**：两片 PHY 共享 GPIO152/153，各有上拉（R127/R152）。
- **J5 上两个 LED 的诊断含义**【源码：网表】：右灯接 PHY 的 LED_0（GPIO148，表示 PHY link）；左灯阴极接 GPIO143，即 ESC 的 LINK/ACT 输出，需要 HAL 把它复用成 ESC_LED_LINK0_ACTIVE，并设为 INVERT（`:1142-1144`）。**右灯亮、左灯灭，意味着 PHY 有链路，但 ESC 没在运行，或者 GPIO 没配好。**
- 两个 RJ45 的识别：UG 原文“Port 0 is the top Ethernet port on the side of the controlCARD with two Ethernet connections”（`ecat_ug.txt:1287`）。SPRUIL8B 图 5 的标注是 J4 – Ethernet Connector、J5 – EtherCAT P0、J6 – EtherCAT P1（提取文本因字体映射成了乱码，位置在 `ref/spruil8b.txt:344-346,370`）。表 2（`:376-384`）的文字列错了位，按顺序对应的结果相同。这也与原理图网表一致：J5 接 U19，J6 接 U21。

### 6.3 SII EEPROM
- **板上有实体 I2C EEPROM**：U18 是 CAT24C16WI‑GT3（16 Kbit，即 2 KB）。SDA 接 GPIO150，SCL 接 GPIO151，各有 4.7 k 上拉（R120/R121），**WP 接 GND，可以写**（`sch_nets_04.txt`；BOM 字符串里有“CAT24C16WI-GT3”“16 Kb I2C EEPROM Serial, SOIC-8”）【源码】。
- F2838x 的 ESCSS 寄存器里只有 `EEPROM_SIZE` 选择位，没有 EEPROM 仿真位（`hw_esc_ss.h:350-353`）。F28P65x 才有 EEPROM 仿真，对应例程 `f28p65x_cpu1_dc_eepromemu_echoback_solution`。所以在 F2838x 上必须用实体 EEPROM。
- 出厂是空白的：UG §3.1 第 6 步写着“If this your first time running any EtherCAT code … the LEDs should be indicating a fail signal … because the minimum required EtherCAT EEPROM locations aren't programmed yet”（`ecat_ug.txt:448-452`）。这块卡上的 EEPROM 现在是什么内容不知道，另一个 agent 可能已经写过，**写之前先读出来备份**。
- C2000Ware 自带的 `eeprom/f2838x_cpu1_pdi_test_app.bin` 和 `f2838x_cm_pdi_test_app.bin` 各 2048 B【实测 xxd】：
  - word0 = 0x0E08：PDI control 0x0140 = 0x08，即 16 位异步 µC；HAL 的 PDI test 正是检查这个值（`ethercat_slave_cpu1_hal.c:576-577`）。0x0141 = 0x0E，即增强链路检测、DC SYNC out、DC latch in。
  - word1 = 0x8802（PDI 配置）；word7 是校验 0x002F。
  - Vendor ID 0x0000059D（TI）。Product code 0x10003201（CPU1）或 0x10003101（CM），与 UG `ecat_ug.txt:1364` 一致。Revision 1，Serial 0x4618。
  - word 0x3E = 0x000F，表示 EEPROM 容量 16 Kbit；word 0x3F = 1。**没有任何 category**，从 0x80 起全是 0xFF，所以没有 mailbox、SM、PDO 信息。UG 的说法是“these BIN files only program the required first 15 bytes … should only be used with the HAL examples”（`ecat_ug.txt:1343-1344`）。
- 加载失败时：ESC 读 EEPROM 失败两次后置“error device information”，0x0110[0] 保持 0，process RAM 不可访问，**但主站仍然能访问 ESC 寄存器，可以通过 0x0502–0x050F 改写 EEPROM**（`sec1.txt:5466-5472`、`6820-6840`）。所以 EEPROM 空白不会把我们锁死。

### 6.4 ESC 活着、但应用固件不同时，主站会看到什么
| 状态 | 条件 | 主站看到的情况 |
|---|---|---|
| S0 | 卡未上电（MCU 要从 J3 供电，见 `E:\C2000\README.md` §3） | P0 没有链路 |
| S1 | 已上电，但 CPU1 没执行 ESC 初始化（例如跑的是别的固件，或停在 Boot ROM） | PHY 由于 RESET_N 内部上拉、时钟独立，**可能已经有链路（J5 右灯亮）**，但 ESC 没有时钟、没复用 GPIO，帧进去就没了。直连时主站看到 link up、0 个从站（SOEM 的 `ec_config_init` 返回 0）；经交换机时，跟什么都没接一样【推断】 |
| S2 | ESC 已初始化（时钟、GPIO、复位已释放），EEPROM 空白或无效 | **ESC 应答**：BRD 的 WKC=1，寄存器可以读写，0x0110[0]=0，0x0502 里有错误位，AL Status 是 INIT；SII 读出来全是 0xFF，slaveinfo 显示 Man/ID 为 0xFFFFFFFF。这时可以用 `eepromtool -w` 写 EEPROM。这就是 PDI test 例程在 EEPROM 空白时的状态：`ESC_initHW()` 超时返回 FAIL，LED 闪烁（`examples/f2838x_cpu1_pdi_hal_test_app/pdi_test_app.c`），但 ESC 硬件已经初始化好了 |
| S3 | 写入 pdi_test bin 并重启，运行 PDI test 例程 | slaveinfo 显示 Vendor 0x59D、Product 0x10003201。没有 mailbox，也没有 PDO。**状态请求会超时，停在 INIT**：device emulation=0，AL Status 要由 PDI 写，而例程不处理 AL Control |
| S3b | S3 再加上我们自己的补丁：在释放 ESC 复位前调用 `ESCSS_enablePDIEmulation(ESC_SS_CONFIG_BASE)`（`escss.h:1703`，写 `MISC_CONFIG.PDI_EMULATION`，即 `hw_esc_ss.h:351`） | 对 IP core 来说，0x0141[0] 取的是 PDI_EMULATION 引脚的值（`sec2.txt:1935-1938`）；开启后 AL Status 跟随 AL Control。**【推断，未测】应当能走到 PREOP/SAFEOP/OP（没有 PDO）**。适合用来测状态机和 DC：主站可以自己配置 SYNC0（0x0980/0x09A0），在 GPIO127 上用示波器观察 |
| S4 | SSC 生成的 echoback（demo .out 或 solution）加上与 ESI 匹配的 EEPROM | 进入 OP；LEDS/Switches 回环，另有 3 个数据变量（UG §3.2 第 11 步） |

### 6.5 C2000Ware 26.02 里各例程的情况
目录：`libraries/communications/Ethercat/f2838x/`（28 个文件）。

| 例程 | 能否不靠 SSC 直接编译 | 说明 |
|---|---|---|
| `f2838x_cpu1_pdi_hal_test_app` / `f2838x_cm_pdi_hal_test_app` | **能**：`pdi_test_app.c` 加 HAL，依赖都在 C2000Ware 里；projectspec 的 defines 为 `CPU1`、`PDI_HAL_TEST`、`_FLASH`/`RAM` | 不含协议栈，只测 PDI |
| `f2838x_cpu1_allocate_ecat_to_cm` | **能** | 只做时钟、GPIO 和属主设置，然后启动 CM |
| `*_echoback_solution` / `*_foe_download*` / `*_cia402_solution`（CPU1 和 CM） | **不能**：目录里只有 `ccs/*.projectspec`，引用的是 `EXAMPLE_ROOT` 整个目录，C 源码要由 SSC 生成 | 需要 SSC Tool **V5.12**（“Only V5.12 is supported”，`ecat_ug.txt:553`）。用安装器解出的 `f2838x_ssc_config.xml` 导入后生成协议栈和 ESI（UG §2.3 和 §3.3）。“Beckhoff EtherCAT slave stack code is not provided in C2000Ware”（`ecat_ug.txt:345`）。ET9300 可在 ETG 会员区免费下载（Beckhoff ET9300 页面原文“ETG membership necessary”） |
| Echoback **demo**（预编译） | 不需要编译 | `ethercat_slave_ssc_and_demo_setup.exe` 是 BitRock InstallBuilder 安装器（本次只做了特征串识别，**没有运行**）。manifest 列出的内容是“Slave Stack Code Tool Configuration File (XML)”“Slave Stack Device Software and Hardware Files”“Echoback Demo/Example Images (OUT)”。UG 写明 demo 要配合“F2838x CPU1 EtherCAT Slave.xml”这个 ESI 使用（`ecat_ug.txt:476-499`） |
| ESI XML | C2000Ware 目录里**没有直接提供** | 由 SSC 生成，或者随安装器解出的 demo 一起给出 |

### 6.6 让它出现在我们主站里的最省事路线
1. （无需 SSC）用 cl2000 在我们自己的目录里直接编译 `f2838x_cpu1_pdi_hal_test_app`，用 FLASH 配置，以免掉电后丢失。源码清单见上表，链接用 `2838x_FLASH_lnk_cpu1.cmd` 加 `driverlib.lib`。**不能定义 `USE_20MHZ_XTAL`。**
2. 等板子空闲、用户同意后再加载到 CPU1。按硬规则 1，本 agent 不碰板子。
3. 主站用 LubanCat 加 USB 网卡直连 J5（§5.1），运行 SOEM 的 `slaveinfo`，应进入 S2 或 S3。
4. 先 `eepromtool <usbnic> 1 -r sii_backup.bin` 备份，再 `eepromtool <usbnic> 1 -w f2838x_cpu1_pdi_test_app.bin`（`third_party/SOEM/samples/eepromtool/eepromtool.c:453-461`）。也可以用 IgH 的 `ethercat sii_write`。然后断电重启，D1/D2 应常亮（表示 pass），slaveinfo 应显示 0x59D / 0x10003201。**这一步替代了 UG 里必须用 TwinCAT 或 EC‑Engineer 写 EEPROM 的步骤。**
5. 可选（S3b）：用一个独立补丁文件打开 PDI_EMULATION，让 ESM 能走到 OP，并在 GPIO127 上观察 SYNC0。
6. 要完整的 PDO echoback，有两条路：
   - 6a. 用户在 Windows 上运行 TI 安装器，拿到 demo `.out` 和 ESI（注意不要装进 C2000Ware，路径能否改未验证）。用 siitool 一类工具（例如 Synapticon siitool 的 fork，`./siitool -o x.bin x.xml`，未评估）或 TwinCAT，把 ESI 转成 SII bin，再用 eepromtool 写入，然后加载 demo。
   - 6b. 取得 ETG 账号和 SSC V5.12，按 UG §3.3 生成并编译源码版。
   - 6c. 另一个备选是 rt‑labs 的开源从站栈 SOES，需要自己写 F2838x 的 HAL 端口。搜索没有发现现成的 F2838x 端口，许可证要另行确认。
7. 阶段 2（CM 当主站）时，从站留在 **CPU1**，因为 CM 要跑主站。用 CPU1 版例程，加上我们自己合并的 CPU1 初始化（ESC 加 EMAC 引脚、SYSPLL/2 给 ECAT、启动 CM），见 §5.2。

---

## 7. 风险清单
1. **P0 和 P1 同时接入同一局域网会造成广播风暴**（§2.4）。
2. 有主站把 0x0100[0] 写成 0，而 P0 在家庭网上：ESC 会把全网广播原样反射回去，全网 MAC 漂移；两个 ESC 互相反射会形成风暴（§2.5）。
3. IgH 加 end0 经交换机：LubanCat 自身的 MAC 漂移，SSH 中断（§3.3）。
4. SOEM 默认的组播源 MAC 可能被交换机丢弃，Linux bridge 一定丢弃（§3.3、§5.3）。
5. 广播域里有多个 ESC 或多个主站：回帧重复，index 串扰（§3.7）。
6. 周期性 EtherCAT 跑在家庭网上会让 Wi‑Fi 瘫痪（§4.2）。
7. 单卡阶段 2 里 `ESC_initHW()` 改 AUXPLL，可能让 CM 超频（§5.2）。
8. 单卡阶段 2 是同源时钟，DC 漂移测试没有意义（§5.2）。
9. SOEM 的 Linux 端口会开 promisc，不能指向 end0（§5.0）。
10. 写 EEPROM 前没备份；或者写错 bin，CPU1 版和 CM 版的 product code 不同（§6.3）。
11. 原理图网表是脚本近似提取的，R133 的连接、R29/R33 是否贴片都是推断，需要上板目视确认（见检查清单）。

## 8. 参考
- Beckhoff ESC Datasheet Section I v2.5：`research/esc_datasheet/ethercat_esc_datasheet_sec1_technology_v2.5.pdf`（文本 `sec1.txt`）。Section II v3.0：`research/esc_datasheet/sec2.txt`。
- TI EtherCAT Slave Controller UG（C2000Ware 26.02）：`…\Ethercat\f2838x\docs\EtherCAT_Slave_Controller_User_Guide.pdf`。
- SPRUIL8B；DP83822 SNLS505H；controlCARD Rev.B 原理图和 BOM（见 §1）。
- Linux `net/bridge/br_input.c`（torvalds/linux master，`br_handle_frame()` 的源 MAC 检查）：https://github.com/torvalds/linux/blob/master/net/bridge/br_input.c
- etherlab‑users 2016‑02 关于在主站与从站之间使用交换机的讨论：https://lists.etherlab.org/pipermail/etherlab-users/2016-February/018092.html
- 802.11 组播和广播使用基本速率、没有 ACK：RFC 9119 https://www.rfc-editor.org/rfc/rfc9119
- ET9300 SSC 下载条件：https://www.beckhoff.com/en-au/products/i-o/ethercat-development-products/etxxxx-software/et9300.html
- TP‑Link Easy Smart 交换机端口镜像：https://www.tp-link.com/en/faq-527.html；镜像口仍收发普通流量的用户反馈：https://community.tp-link.com/en/home/forum/topic/185164
- siitool（ESI→SII，第三方 fork，未评估）：https://github.com/rolflussi/siitool

---

## 9. 最终推荐拓扑与硬件检查清单

### 9.1 推荐拓扑
```
现在（板子被占用）：
  LubanCat: [netns ecigh] ecsi0 <-veth-> ecmi0  (IgH/SOEM 仿真)       end0 —— 家庭网（只走 SSH，不碰）

阶段 1（LubanCat SOEM -> 28388 P0）：
  LubanCat end0 ──── 家庭交换机（只走 SSH）
  LubanCat USB-GbE(ecat0) ══直连网线══ 28388 J5(P0)      J6(P1) 空着
                    └─ tcpdump 在 ecat0 上抓

阶段 2（CM 主站 -> 同卡 P0）：
  28388 J4(CM EMAC, DP83822 addr1) ══直连网线(直通/交叉均可)══ J5(P0, DP83822 addr0)   J6 空着
  需要看线上帧时改成隔离小网：
  J4 ── [镜像交换机 p1] [p2] ── J5        [p3 mirror] ── LubanCat USB-GbE (tcpdump)
  （或 LubanCat 两块 USB 网卡 + tc mirred 透明转发）

只有当用户明确同意、且只做 slaveinfo 级别的短测试时，才可以：
  LubanCat end0 ── 家庭交换机 ── J5(P0)   （单 ESC、J6 空着、EC_PRIMARY_MAC 改为单播且 bit1=0、不跑周期 PDO）
```

### 9.2 硬件检查清单（板子空闲时逐项核对）
- [ ] 和另一个 agent / 用户确认：已经接手 28388 卡；局域网里没有别的 EtherCAT 主站；F28P65X 卡的 EtherCAT 口（如果有的话）没有接在家庭网上。
- [ ] **把 J5（P0）从家庭交换机上拔下来**（除非要做 §9.1 最后一种临时测试）。**确认 J6（P1）没有接任何东西。**
- [ ] 识别端口：J4=Ethernet（CM EMAC），J5=EtherCAT P0（双 RJ45 中靠上的那个，UG），J6=EtherCAT P1。
- [ ] 卡的版本是 MCU063B（25 MHz）。目视检查：R43 已贴、R39 未贴；R30/R34 已贴、R29/R33 未贴，即 PHY 时钟来自晶振。可选：用示波器在 TP4/TP5/TP6 看到 25 MHz（DSCope M454 可用，接探头前先问用户）。
- [ ] 供电：MCU 由 J3 的 micro‑USB 或底板供电，J1:A 只给隔离的 XDS100v2 供电（`E:\C2000\README.md` §3）。
- [ ] 准备 USB 3.0 千兆网卡（RTL8153 或 AX88179）1 块；如果要用方案 B 做内联转发，需要 2 块。插在 LubanCat 的 USB3 口上，确认网卡名，**不要动 end0**。
- [ ] 准备普通 Cat5e 网线 2 根（J4↔J5 一根，USB 网卡↔J5 一根）。可选：一台带端口镜像的智能交换机，只在隔离小网里用。
- [ ] 加载 ESC 固件之前，看 J5 的两个灯：右灯（PHY link）可能已经亮；左灯（ESC LINK/ACT，GPIO143）要等 ESC 初始化之后才工作。
- [ ] 用 cl2000 编好 `f2838x_cpu1_pdi_hal_test_app`（FLASH 配置，未定义 `USE_20MHZ_XTAL`），由用户授权后加载到 CPU1。
- [ ] 主站 `slaveinfo` → 应看到 1 个从站；先 `eepromtool … -r` 备份 SII，再写 `f2838x_cpu1_pdi_test_app.bin`（2048 B），然后断电重启；D1/D2 常亮；slaveinfo 显示 0x59D / 0x10003201。
- [ ] 主站读取 ESC 寄存器：0x0110（DL status：link 和 loop 状态、bit0 表示 EEPROM 已加载）、0x0518（PHY port status），确认 P0 是 100 Mbit/s 全双工链路，P1 是 closed。0x0300 起的错误计数器先清零再观察。
- [ ] 每次 ESC 在 CPU1 和 CM 之间换属主后，必须断电重启（UG 第 5 章）。
- [ ] 阶段 2 之前，先审查合并后的 CPU1 初始化代码：ECAT 时钟来自 SYSPLL/2；AUXPLL 保持 125 MHz，CMCLK=AUX/1；不调用原版 `ESC_initHW()` 里的 AUXPLL 设置；EMAC 的 PHY 复位（GPIO119）和掉电脚（GPIO108）拉高；MDIO 分频合理。
- [ ] 如果必须经过家庭交换机做短测试，另开一个 SSH 会话持续 ping 或保持交互，同时在另一台机器上观察 Wi‑Fi。一旦出现 SSH 卡顿或交换机灯狂闪，立即停止。

---

## 附录 A：本次实际执行的只读和被动操作（LubanCat）
- `ethtool end0`：1000 Mb/s 全双工；PHYAD 1；link partner 通告 10/100/1000，说明上游是千兆交换机。`ethtool -i end0`：st_gmac。`phy_id` 为 0x937c4032，驱动绑定的是 Generic PHY（网上资料指向 JLSemi JL2101，未核实）。
- `ip -br link`：end0 的 MAC 是 `<end0-mac>`，其中 0xe6 的 bit1=1，是 locally administered 地址；`addr_assign_type`=0。`/sys/class/net/end0/flags`=0x1003，没有 PROMISC，抓包前后相同。
- `modinfo`：r8152、ax88179_178a、asix、cdc_ether、act_mirred、sch_ingress、cls_matchall、veth 均为模块，bridge 内建。`lsusb -t`：有 5000M 的 xHCI 根集线器。
- 被动抓包（`tcpdump -p`，不开混杂模式，只收不发；结果在 `/root/ecat/cap/04_passive_end0.txt`，副本在 `research/04_work/lubancat_04_passive_end0.txt`）：
  - 2026‑12‑09T04:09:41（LubanCat 本地时间）起 20 s 内，**EtherType 0x88A4 为 0 帧**；
  - 随后 20 s 内广播加组播共约 120 帧，约 6 帧/秒，主要来自网关 <网关 MAC> 和两台主机。
- 上一次尝试留下的 `cap/end0_88a4_*.pcap` 都只有 24 B，即空 pcap，日志显示“0 packets captured”，说明当时也没有 EtherCAT 帧出现在 end0 上。

## 附录 B：本次在 PC 上新增或整理的文件
- `research/04_topology_and_slave.md`（本文）
- `research/04_work/sch_nets_04.txt`：EtherCAT、Ethernet、Support 三页的网表提取结果
- `research/04_work/scripts/xls_strings.py`：BOM xls 的字符串提取脚本。`schdoc_net.py`、`schdoc_recs.py` 是上次留下的，已核实可用
- `research/04_work/ref/`：spruil8b.txt、dp83822_snls505h.txt、bom_MCU063B_003_strings.txt，从 scratchpad 复制过来，因为 scratchpad 可能被清理
- `research/esc_datasheet/sec2.txt`：ESC Section II 文本，从 scratchpad 复制
- `research/04_work/lubancat_04_passive_end0.txt`：被动抓包记录
