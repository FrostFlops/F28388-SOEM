# 接线（以此为准）

## 历史（2026-12-09 上午）
```
        上级交换机 S1（家庭局域网，private /24）
        ├── 鲁班猫-4 end0（<lubancat-ip>，SSH 管理口）
        ├── ACZ7015 / Zynq-7015 PS 网口
        └── 下级交换机 S2
             ├── F28388D controlCARD（J4，以及本应接上的 EtherCAT P0）
             └── F28P65 controlCARD（EtherCAT 口）
```
S1 和 S2 级联，在同一个二层广播域里。实测 28388 的 J5(P0)、J6(P1) 都没有 link：DL Status 0x0110=0x5500，GPIO148/149=1。

## 新接线（2026-12-09，本会话与 Zynq7015-TCL 会话商定，由用户插线）
EtherCAT 一律不进局域网。分成两段，各自独立，可以同时测：

```
段 1（Zynq 会话负责，F28P65 板子归 Zynq 会话）：
  Zynq PS 网口（现在接交换机的那个，不是 PL 网口）════直连════ F28P65 EtherCAT P0 / IN 口
  （TMDSCNCD28P65X：有两个网口那一侧上面那个口，依据 f28p65x EtherCAT SubordinateDevice UG 4.3 节）
                            F28P65 P1 / OUT 口空着

段 2（本会话负责，F28388D 归本会话）：
  28388 J4（CM EMAC，主站）════直连════ 28388 J5（EtherCAT P0，CPU1 上的 ESC 从站）
                                       28388 J6（P1）空着
  两片都是 DP83822，Auto-MDIX 已开，直通线或交叉线都可以

局域网（S1/S2）：只剩鲁班猫 end0（SSH）和其他家用设备，没有任何 EtherCAT 口
```

- 28388 段的固件分工：CPU1 跑 ESC 从站初始化，ECAT 时钟取 SYSPLL/2，AUXPLL 保持 125 MHz 给 CM；还负责配置 EMAC 引脚、启动 CM。CM 跑 SOEM 主站。
- 同源时钟：J4 PHY、P0 PHY 和 MCU 共用一个 25 MHz 晶振，这一段上 DC 漂移补偿测不出问题，要测得换独立时钟的主站（例如以后鲁班猫加 USB 网卡）。
## 串链（2026-12-09 下午，用户提议，两个会话商定）
```
链头线（谁测谁插）：Zynq PS ──┐
                      28388 J4 ──┴─→ F28P65 P0(IN，两网口侧上面那个)
固定线：F28P65 P1(OUT，两网口侧下面那个) ════→ 28388 J5(P0)；28388 J6 空着
```
- 站 1 = F28P65 ESC（独立晶振），站 2 = 28388 ESC（CPU1 flash 里的 ecat_cpu1_esc，PDI emulation 开）。
- 默认链头线插 Zynq PS。28388 的 CM 要当主站时，把链头线从 Zynq PS 拔下插到 28388 J4。
- 没插链头线的主站没有 link，不会发帧；两边都有“先静默再发”的防护。
- F28P65 跑的是 RAM 里的 pdi_hal_test，断电后由 Zynq 会话重新加载；P1 引脚由 f28p65x HAL 初始化。
- 两片 ESC 时钟独立，可以测 DC 漂移补偿。

- 以后有 USB 网卡时：鲁班猫的 USB 网卡可以接任意一段空着的 P1/OUT 口（链尾），在那里跑 esc_sim 模拟从站或抓包；end0 不动。
