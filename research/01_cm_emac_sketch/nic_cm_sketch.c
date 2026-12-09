//#############################################################################
// nic_cm_sketch.c -- polled raw-Ethernet NIC layer for an EtherCAT master
//                    (SOEM) on the F28388D CM core, built on the C2000Ware
//                    26.02 driverlib_cm Ethernet driver (prebuilt
//                    driverlib_cm.lib, unmodified).
//
// STATUS: compile-checked only (armcl -c, see build_armcl.log).
//         NOT linked, NOT run on hardware.
//         Reasoning + file:line citations: ../01_cm_emac.md
//
// Intended place in the tree (keeps SOEM upstream untouched):
//   cm/soem_port/oshw/cm/nicdrv.c  (our copy, derived from SOEM oshw/rtk)
//        -> calls nic_init()/nic_send()/nic_poll_recv()   (this file)
//   cm/soem_port/osal/cm/osal.c    -> nic_time_ns()
//
// Assumptions (see brief, section A/G):
//  - CPU1 has run Device_init(), SysCtl_setEnetClk(DIV_2, SYSPLL) (PTP clk
//    100 MHz), muxed the MII + MDIO pins, released the DP83822 power-down
//    (GPIO108) and reset (GPIO119) BEFORE the CM calls nic_init(). Either CPU1
//    boots the CM only after that, or both sides meet in IPC_sync(FLAG31)
//    (define NIC_WAIT_CPU1_SYNC).
//  - All nic_* functions are called from ONE execution context (no ISR
//    re-entry); therefore ptrCoreInterruptDisable/Enable are NULL.
//  - .bss (where this file's buffers and the driver's Ethernet_descArray /
//    Ethernet_device_struct live) is linked into S0..S3 or E0 RAM, never C0/C1.
//#############################################################################
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "driverlib_cm.h"
#include "cm.h"

#define NIC_PHY_ADDR        1U       // DP83822 U17: COL strap default -> PHYAD=1
#define NIC_BUF_SIZE        1536U    // >= 1518 (1514 + FCS); multiple of 32
#define NIC_RX_DESC         ETHERNET_DESCRIPTORS_NUM_RX_PER_CHANNEL // 8 (fixed)
#define NIC_TX_SLOTS        4U       // <= ETHERNET_DESCRIPTORS_NUM_TX_PER_CHANNEL
#define NIC_ETYPE_HI        0x88U
#define NIC_ETYPE_LO        0xA4U

// RX normal descriptor write-back, word 3 (DWC EQoS 4.x layout; the TI driver
// itself only uses PL = bits 14:0 and status = bits 31:15, ethernet.c:2906-2912)
#define NIC_RDES3_PL_M      0x00007FFFU
#define NIC_RDES3_ES        0x00008000U   // error summary
#define NIC_RDES3_LD        0x10000000U   // last descriptor  (masked away by
#define NIC_RDES3_FD        0x20000000U   // first descriptor  ethernet.c:2888)
#define NIC_RDES3_CTXT      0x40000000U   // context descriptor

// DP83822 registers (SNLS505H)
#define PHY_BMCR            0x00U
#define PHY_IDR1            0x02U
#define PHY_IDR2            0x03U
#define PHY_ANAR            0x04U
#define PHY_REGCR           0x0DU
#define PHY_ADDAR           0x0EU
#define PHY_PHYSTS          0x10U
#define PHY_SOR1            0x0467U       // extended: strap latch-in #1
#define PHYSTS_LINK         0x0001U
#define PHYSTS_10M          0x0002U
#define PHYSTS_FDX          0x0004U
#define PHYSTS_AN_DONE      0x0010U

//
// DMA-reachable buffers. Default CM .cmd files put .bss in S3RAM, which is
// fine; a dedicated section makes the placement explicit:
//     .nicbuf : > S2RAM, type=NOINIT
//
#pragma DATA_SECTION(nic_rxbuf, ".nicbuf")
#pragma DATA_ALIGN(nic_rxbuf, 32)
static uint8_t nic_rxbuf[NIC_RX_DESC][NIC_BUF_SIZE];
#pragma DATA_SECTION(nic_txbuf, ".nicbuf")
#pragma DATA_ALIGN(nic_txbuf, 32)
static uint8_t nic_txbuf[NIC_TX_SLOTS][NIC_BUF_SIZE];

static Ethernet_Pkt_Desc nic_rxpkt[NIC_RX_DESC];   // one struct per buffer!
static Ethernet_Pkt_Desc nic_txpkt[NIC_TX_SLOTS];
static volatile uint8_t  nic_txbusy[NIC_TX_SLOTS];
static uint32_t          nic_rxGiveIdx;
static Ethernet_Handle   nic_h;
static Ethernet_Device  *nic_dev;                  // == &Ethernet_device_struct

// Not declared in ethernet.h, but exported by driverlib_cm.lib (ethernet.c:5273)
extern void Ethernet_setMACPacketFilter(uint32_t base, uint32_t flags);

//-----------------------------------------------------------------------------
// Driver callbacks (function pointers in Ethernet_InitConfig). The driver's
// own Ethernet_getPacketBuffer() hands out ONE shared Ethernet_Pkt_Desc and
// only 2 buffers (ethernet.c:67,158,3941-3959), so it is not usable here.
//-----------------------------------------------------------------------------
static Ethernet_Pkt_Desc *nic_cbGetPacket(void)
{
    // Called NIC_RX_DESC times by Ethernet_addPacketsIntoRxQueue() while
    // Ethernet_getHandle() fills the RX ring: hand out each buffer once.
    Ethernet_Pkt_Desc *p;

    if(nic_rxGiveIdx >= NIC_RX_DESC)
    {
        return(NULL);
    }
    p = &nic_rxpkt[nic_rxGiveIdx];
    (void)memset(p, 0, sizeof(*p));
    p->dataBuffer   = nic_rxbuf[nic_rxGiveIdx];
    p->bufferLength = NIC_BUF_SIZE;
    p->dataOffset   = 0U;
    nic_rxGiveIdx++;
    return(p);
}

static Ethernet_Pkt_Desc *nic_cbRxPacket(Ethernet_Handle h,
                                         Ethernet_Pkt_Desc *p)
{
    // Unused on the polled path (we never call
    // Ethernet_removePacketsFromRxQueue()), but must not be NULL because
    // ethernet.c:3027 calls it without a check.
    (void)h;
    return(p);
}

static void nic_cbFreeTx(Ethernet_Handle h, Ethernet_Pkt_Desc *p)
{
    (void)h;                                // driver passes 0 here
    nic_txbusy[(uint32_t)p->pAppData] = 0U;
}

//-----------------------------------------------------------------------------
// MDIO helpers (blocking: one clause-22 access is ~64 MDC cycles, i.e.
// ~32 us at 2 MHz -- never call these inside the real-time cycle).
//-----------------------------------------------------------------------------
static uint16_t nic_phy_ext_read(uint16_t reg)
{
    Ethernet_writePHYRegister(EMAC_BASE, PHY_REGCR, 0x001FU); // addr, DEVAD 31
    Ethernet_writePHYRegister(EMAC_BASE, PHY_ADDAR, reg);
    Ethernet_writePHYRegister(EMAC_BASE, PHY_REGCR, 0x401FU); // data, no inc
    return(Ethernet_readPHYRegister(EMAC_BASE, PHY_ADDAR));
}

int nic_link_ok(void)                        // background task, e.g. 10 Hz
{
    uint16_t s = Ethernet_readPHYRegister(EMAC_BASE, PHY_PHYSTS);
    return(((s & (PHYSTS_LINK | PHYSTS_10M | PHYSTS_FDX)) ==
            (PHYSTS_LINK | PHYSTS_FDX)) ? 1 : 0);
}

//-----------------------------------------------------------------------------
// 64-bit monotonic ns from the IEEE 1588 system time (digital rollover).
// Ethernet_getSysTimePTP() (ethernet.c:4185-4190) can return (sec-1, small ns)
// when the second rolls between its two register reads; read sec/ns/sec.
//-----------------------------------------------------------------------------
uint64_t nic_time_ns(void)
{
    uint32_t s1, ns, s2;

    do
    {
        s1 = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_SECONDS);
        ns = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_NANOSECONDS) &
             0x7FFFFFFFU;
        s2 = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_SECONDS);
    }
    while(s1 != s2);

    return(((uint64_t)s1 * 1000000000ULL) + (uint64_t)ns);
}

//-----------------------------------------------------------------------------
static void nic_rx_kick(void)
{
    uint32_t st = HWREG(EMAC_BASE + ETHERNET_O_DMA_CH0_STATUS);

    if(0U != (st & ETHERNET_DMA_CH0_STATUS_RBU))
    {
        // RX DMA suspended: it met a descriptor owned by software.
        // RBU and AIS must be cleared together (ethernet.c:1218-1226).
        Ethernet_clearDMAChannelInterrupt(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
                                          ETHERNET_DMA_CH0_STATUS_RBU |
                                          ETHERNET_DMA_CH0_STATUS_AIS);
    }
    if(0U != (st & (ETHERNET_DMA_CH0_STATUS_RI | ETHERNET_DMA_CH0_STATUS_NIS)))
    {
        Ethernet_clearDMAChannelInterrupt(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
                                          ETHERNET_DMA_CH0_STATUS_RI |
                                          ETHERNET_DMA_CH0_STATUS_NIS);
    }
    // Same value as Ethernet_getHandle() (one past the ring, ethernet.c:1839-
    // 1844). Ethernet_submitRxPacket() never writes the tail pointer
    // (ethernet.c:2967-3002); a tail write resumes a suspended RX DMA
    // (ethernet.c:1305-1313).
    Ethernet_writeRxDescTailPointer(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
                                    &nic_dev->rxDesc[NIC_RX_DESC]);
}

static void nic_tx_reap(void)
{
    Ethernet_DescCh *tx = &nic_dev->dmaObj.txDma[ETHERNET_DMA_CHANNEL_NUM_0];
    uint32_t i;

    if(0U == tx->descQueue.count)
    {
        return;
    }
    // Ethernet_removePacketsFromTxQueue() frees EVERY queued packet without
    // looking at the OWN bit (ethernet.c:2656-2756, 6319-6324), so call it
    // only when the hardware has released all TX descriptors.
    for(i = 0U; i < tx->descMax; i++)
    {
        if(0U != (((volatile Ethernet_HW_descriptor *)tx->descFirst)[i].des3 &
                  ETHERNET_DESC_OWNER))
        {
            return;
        }
    }
    Ethernet_removePacketsFromTxQueue(tx, ETHERNET_COMPLETION_NORMAL);
    Ethernet_clearDMAChannelInterrupt(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
                                      ETHERNET_DMA_CH0_STATUS_TI |
                                      ETHERNET_DMA_CH0_STATUS_TBU |
                                      ETHERNET_DMA_CH0_STATUS_NIS);
}

//-----------------------------------------------------------------------------
// nic_init: returns 0 on 100M-FD link, <0 on error
//-----------------------------------------------------------------------------
int nic_init(const uint8_t mac[6])
{
    Ethernet_InitInterfaceConfig ic;
    Ethernet_InitConfig *cfg;
    uint32_t t, macLo, macHi;
    uint16_t id1 = 0U, id2 = 0U, physts = 0U, sor1;

#ifdef NIC_WAIT_CPU1_SYNC
    //
    // 0. Wait until CPU1 has muxed the pins, set ENETCLK and released the
    //    PHY (CPU1 calls IPC_sync(IPC_CPU1_L_CM_R, IPC_FLAG31) afterwards).
    //    Without MII clocks the DMA soft reset in Ethernet_initInterface()
    //    can spin forever (ethernet.c:3152-3159).
    //
    IPC_sync(IPC_CM_L_CPU1_R, IPC_FLAG31);
#endif

    //
    // 1. Interface: MII, platform hooks. memset: the TI examples leave
    //    clockSel / local/remotePhyAddress uninitialised (stack garbage is
    //    shifted into ETHERNETSS_CTRLSTS, ethernet.c:722-729).
    //
    (void)memset(&ic, 0, sizeof(ic));
    ic.ssbase        = EMAC_SS_BASE;
    ic.enet_base     = EMAC_BASE;
    ic.phyMode       = ETHERNET_SS_PHY_INTF_SEL_MII;
    ic.clockSel      = ETHERNET_SS_CLK_SRC_EXTERNAL;
    ic.peripheralNum = SYSCTL_PERIPH_CLK_ENET;   // == SYSCTL_PERIPH_RES_ENET
    ic.ptrPlatformPeripheralEnable = &Platform_enablePeripheral;
    ic.ptrPlatformPeripheralReset  = &Platform_resetPeripheral;
    ic.ptrPlatformInterruptEnable  = NULL;       // polled: NVIC untouched
    ic.ptrPlatformInterruptDisable = NULL;
    ic.ptrCoreInterruptDisable     = NULL;       // else PRIMASK gets cleared
    ic.ptrCoreInterruptEnable      = NULL;       // inside the driver
    ic.interruptNum[ETHERNET_GENERIC_INTERRUPT] = INT_EMAC;
    ic.interruptNum[ETHERNET_TX_INTR_CH0]       = INT_EMAC_TX0;
    ic.interruptNum[ETHERNET_TX_INTR_CH1]       = INT_EMAC_TX1;
    ic.interruptNum[ETHERNET_RX_INTR_CH0]       = INT_EMAC_RX0;
    ic.interruptNum[ETHERNET_RX_INTR_CH1]       = INT_EMAC_RX1;

    cfg = Ethernet_initInterface(ic);    // == &Ethernet_device_struct.initConfig
    Ethernet_getInitConfig(cfg);

    //
    // 2. Driver configuration. Must be edited through cfg: getHandle() reads
    //    the per-channel chInfo from Ethernet_device_struct.initConfig
    //    (ethernet.c:1827-1837), not from the pointer passed in.
    //
    cfg->numChannels = 1U;                                   // only CH0
    cfg->chInfo[ETHERNET_CH_DIR_RX][0].dmaBufferSize =
                                  NIC_BUF_SIZE / 4U;         // RBSZ, 4-byte units
    // Optional (lower latency, see brief section D):
    // cfg->chInfo[ETHERNET_CH_DIR_TX][0].storeNForward =
    //                              ETHERNET_MTL_TXQ_OPMODE_TSF_DISABLE;
    // cfg->chInfo[ETHERNET_CH_DIR_RX][0].storeNForward =
    //                              ETHERNET_MTL_RX_Q_OP_MODE_RSF_DISABLE;
    cfg->pfcbGetPacket     = &nic_cbGetPacket;
    cfg->pfcbRxPacket      = &nic_cbRxPacket;
    cfg->pfcbFreePacket    = &nic_cbFreeTx;
    cfg->pfcbDeletePackets = NULL;
    // macFilterConfig default (ethernet.c:799-813): broadcast accepted,
    // perfect DA filter on MAC address 0, no SA filter, no promiscuous.
    nic_rxGiveIdx = 0U;

    if(ETHERNET_RET_SUCCESS !=
       Ethernet_getHandle((Ethernet_Handle)1, cfg, &nic_h))
    {
        return(-1);
    }
    nic_dev = (Ethernet_Device *)nic_h;
    if(nic_rxGiveIdx != NIC_RX_DESC)
    {
        return(-2);                       // RX ring not completely filled
    }

    //
    // 3. MDIO: getHandle() left CR=0b1000 (CSR/4 ~31 MHz) and PA=0
    //    (ethernet.c:1891-1894). CR=1 -> CSR/62 ~2.0 MHz at 125 MHz.
    //    configureMDIO() overwrites the register, configurePHYAddress() ORs,
    //    so call them in this order, once (ethernet.c:4820-4830).
    //
    Ethernet_configureMDIO(EMAC_BASE, 0U, 1U, 0U);
    Ethernet_configurePHYAddress(EMAC_BASE, NIC_PHY_ADDR);

    //
    // 4. Wait for the PHY (>= 2 ms after RESET_N, 200 ms after power-up).
    //
    for(t = 0U; t < 2000U; t++)
    {
        id1 = Ethernet_readPHYRegister(EMAC_BASE, PHY_IDR1);
        id2 = Ethernet_readPHYRegister(EMAC_BASE, PHY_IDR2);
        if((0x2000U == id1) && (0xA240U == (id2 & 0xFFF0U)))
        {
            break;
        }
        DEVICE_DELAY_US(1000);
    }
    if(0x2000U != id1)
    {
        return(-3);
    }
    sor1 = nic_phy_ext_read(PHY_SOR1);    // expect 0x0FC3 (all strap defaults)
    (void)sor1;

    //
    // 5. Advertise 100BASE-TX FD only, restart AN, wait for link.
    //
    Ethernet_writePHYRegister(EMAC_BASE, PHY_ANAR, 0x0101U);
    Ethernet_writePHYRegister(EMAC_BASE, PHY_BMCR, 0x1200U);
    for(t = 0U; t < 5000U; t++)
    {
        physts = Ethernet_readPHYRegister(EMAC_BASE, PHY_PHYSTS);
        if((PHYSTS_LINK | PHYSTS_AN_DONE) ==
           (physts & (PHYSTS_LINK | PHYSTS_AN_DONE)))
        {
            break;
        }
        DEVICE_DELAY_US(1000);
    }
    if((0U == (physts & PHYSTS_LINK)) || (0U != (physts & PHYSTS_10M)) ||
       (0U == (physts & PHYSTS_FDX)))
    {
        return(-4);                       // EtherCAT needs 100 Mbit/s FD
    }

    //
    // 6. MAC speed/duplex/CRC strip (neither driver nor examples set FES/CST).
    //
    Ethernet_clearMACConfiguration(EMAC_BASE, ETHERNET_MAC_CONFIGURATION_RE |
                                              ETHERNET_MAC_CONFIGURATION_TE);
    Ethernet_setMACConfiguration(EMAC_BASE, ETHERNET_MAC_CONFIGURATION_FES |
                                            ETHERNET_MAC_CONFIGURATION_DM |
                                            ETHERNET_MAC_CONFIGURATION_CST);
    Ethernet_setMACConfiguration(EMAC_BASE, ETHERNET_MAC_CONFIGURATION_RE |
                                            ETHERNET_MAC_CONFIGURATION_TE);

    //
    // 7. MAC address 0 (getHandle() wrote 04:03:02:01:06:05, ethernet.c:1866).
    //    Only matters for unicast DA; EtherCAT replies use broadcast DA.
    //
    macLo = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) |
            ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24);
    macHi = (uint32_t)mac[4] | ((uint32_t)mac[5] << 8);
    Ethernet_setMACAddr(EMAC_BASE, 0U, macHi, macLo, ETHERNET_CHANNEL_0);
    // Promiscuous is NOT needed; if ever wanted:
    // Ethernet_setMACPacketFilter(EMAC_BASE, ETHERNET_MAC_PACKET_FILTER_PR);

    //
    // 8. IEEE 1588 system time as free-running ns clock: fine update,
    //    PTP clk 100 MHz (CPU1 SysCtl_setEnetClk DIV_2), SSINC 20 ns,
    //    addend 2^31 -> 50 MHz effective, digital rollover.
    //    These spin on TSINIT/TSADDREG: the PTP clock MUST already run.
    //
    Ethernet_setConfigTimestampPTP(EMAC_BASE,
                                   ETHERNET_MAC_TIMESTAMP_CONTROL_TSCTRLSSR |
                                   ETHERNET_MAC_TIMESTAMP_CONTROL_TSCFUPDT,
                                   20.0F);
    Ethernet_enableSysTimePTP(EMAC_BASE);
    Ethernet_setAddend(EMAC_BASE, 0x80000000U);
    Ethernet_setSysTimePTP(EMAC_BASE, 0U, 0U);

    nic_rx_kick();
    return(0);
}

//-----------------------------------------------------------------------------
// nic_send: queue one complete Ethernet frame (DA..payload, no FCS; the MAC
// pads to 60 bytes and appends the FCS). The data is COPIED (SOEM reuses its
// txbuf). Returns len, 0 if all TX slots busy (caller may retry), <0 error.
//-----------------------------------------------------------------------------
int nic_send(const void *buf, int len)
{
    uint32_t s;
    Ethernet_Pkt_Desc *d;

    if((len < 14) || (len > 1514))
    {
        return(-1);
    }
    nic_tx_reap();
    for(s = 0U; (s < NIC_TX_SLOTS) && (0U != nic_txbusy[s]); s++)
    {
    }
    if(NIC_TX_SLOTS == s)
    {
        return(0);
    }
    (void)memcpy(nic_txbuf[s], buf, (size_t)len);

    d = &nic_txpkt[s];
    (void)memset(d, 0, sizeof(*d));          // extendedFlags MUST be 0
    d->dataBuffer     = nic_txbuf[s];
    d->dataOffset     = 0U;
    d->bufferLength   = (uint32_t)len;
    d->validLength    = (uint32_t)len;      // -> TDES2 buffer length
    d->pktLength      = (uint32_t)len;      // -> TDES3 FL, MTU check
    d->numPktFrags    = 1U;
    d->pktChannel     = ETHERNET_DMA_CHANNEL_NUM_0;
    d->nextPacketDesc = NULL;
    d->flags          = ETHERNET_PKT_FLAG_SOP | ETHERNET_PKT_FLAG_EOP |
                        ETHERNET_PKT_FLAG_SA_NO_INS |
                        ETHERNET_PKT_FLAG_CRC_PAD_INS;
    d->pAppData       = (void *)s;
    nic_txbusy[s] = 1U;

    if(ETHERNET_RET_SUCCESS != Ethernet_sendPacket(nic_h, d))
    {
        nic_txbusy[s] = 0U;
        return(-2);
    }
    return(len);
}

//-----------------------------------------------------------------------------
// nic_poll_recv: copy the next received EtherType-0x88A4 frame into buf.
// Returns frame length without FCS (CST=1), 0 if nothing pending. Frames of
// other EtherTypes, errored and multi-buffer frames are dropped.
//-----------------------------------------------------------------------------
int nic_poll_recv(void *buf, int maxlen)
{
    Ethernet_DescCh *rx = &nic_dev->dmaObj.rxDma[ETHERNET_DMA_CHANNEL_NUM_0];
    volatile Ethernet_HW_descriptor *hw;
    Ethernet_Pkt_Desc *p;
    uint32_t d3, len;
    int ret = 0;

    while(0 == ret)
    {
        hw = &((volatile Ethernet_HW_descriptor *)rx->descFirst)[rx->indexRead];
        d3 = hw->des3;                           // peek before the driver
        if(0U != (d3 & ETHERNET_DESC_OWNER))     // masks FD/LD (2888)
        {
            break;                               // nothing (more) received
        }
        p = Ethernet_retrieveRxPacket(rx, ETHERNET_COMPLETION_NORMAL);
        if(NULL == p)
        {
            break;
        }
        len = d3 & NIC_RDES3_PL_M;               // FCS already stripped (CST)
        if(((NIC_RDES3_FD | NIC_RDES3_LD) ==
            (d3 & (NIC_RDES3_FD | NIC_RDES3_LD | NIC_RDES3_CTXT))) &&
           (0U == (d3 & NIC_RDES3_ES)) &&
           (len >= 14U) && (len <= (uint32_t)maxlen) &&
           (NIC_ETYPE_HI == p->dataBuffer[p->dataOffset + 12U]) &&
           (NIC_ETYPE_LO == p->dataBuffer[p->dataOffset + 13U]))
        {
            (void)memcpy(buf, &p->dataBuffer[p->dataOffset], (size_t)len);
            ret = (int)len;
        }
        p->nextBufferDiscarded = 0U;
        Ethernet_submitRxPacket(rx, p);          // same buffer back, OWN=1
    }
    nic_rx_kick();
    return(ret);
}
