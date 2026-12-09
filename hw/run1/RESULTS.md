# 上板第 1 次：CM 原始 EtherCAT 探针 → 自家 ESC（2026-12-09）

## 接线
28388 J4（CM EMAC，DP83822 addr 1）用一根网线直连 J5（ESC P0），J6 空着，这一段不接局域网。

## 镜像（这个目录里是快照，烧写的就是这两个）
| 核 | 文件 | sha256 |
|---|---|---|
| CPU1 | `ecat_cpu1_esc/CPU1_FLASH/ecat_cpu1_esc.out`（伴随固件 + `cpu1_esc/esc_cpu1.c`，PDI emulation 开） | 02a9c737…401d |
| CM | `ecat_cm_probe/CM_FLASH/ecat_cm_probe.out` | 8c87bb71…5b2c |

命令：
```
python c2k.py run E:/C2000/ecat_master/hw/run1/ecat_cpu1_esc E:/C2000/ecat_master/hw/run1/ecat_cm_probe --board f28388d --any-out --baud 115200 --uart-seconds 25 --expect "link up 100 Mbit/s full" --expect "wkc=1"
```
c2k：两个镜像都 programmed + verified；CPU1 启动了 CM；expect 全部命中，ok=true。

## 串口输出（节选）
```
C1: ecat_cpu1 companion, SYSCLK=200000000 CMCLK=125000000 config=FLASH
C1: ESC init flags=0x000B          (CLOCKED | MEM_INIT | PDI_EMU；EEPROM 空白，未加载，符合预期)
C1: ENETCLK=100MHz, J4 MII pinmux, PHY reset pulsed, flags=0x003F; booting CM from flash sector 0
CM 0.001 phy(open) id=2000:a240 bmcr=1000 bmsr=7849 anar=0101 ... sor1=0fcf
CM 2.069 link up 100 Mbit/s full duplex, AN complete
CM 7.069 quiet for 5000 ms: sending one BRD every 100 ms
CM 7.069 reply idx=1 wkc=1 adp=0x0001 data=0x0091 len=60 rtt_us=25.400 (ipc 26.485) tx_ts=hw
CM 45.001 st=5 link=1/100FD tx=380 rx=380 to=0 wkc=1 rtt_us=25.160/25.251/25.400 hwrtt_avg_us=15.736 late=0 dup=0 ecat_other=0 non_ecat=0 rbu=0 miss=0 guard=0
```

## 结论
- **F28388D 的普通以太网（CM EMAC + J4 上的 DP83822）可以当 EtherCAT 主站发收帧**：BRD 由片上 ESC 处理并回环，WKC=1，数据 0x0091 = ESC 类型寄存器。
- 380/380 帧，零超时、零重复、零 CRC/丢帧计数。
- 软件 RTT（发送前读 PTP 时间 → 轮询看到回帧）25.16–25.40 µs，抖动约 ±0.12 µs；硬件 RTT（TTSE 发送时间戳 → 轮询看到回帧）平均 15.7 µs。对比：Zynq GEM → F28P65 同类测量 16.7–21.3 µs。
- TTSE 对普通（非 PTP）帧也给发送时间戳（`tx_ts=hw`），README §10 的开放问题已回答。
- PHY strap 锁存值 SOR1=0x0FCF（README 推断约 0x0FC3），链路 2.07 s 建立。
- 同源时钟：PTP 与 IPC 计数器走速一致，DC 漂移在这一段测不出来。
