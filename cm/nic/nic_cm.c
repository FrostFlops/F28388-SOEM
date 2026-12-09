/*
 * nic_cm.c -- polled raw-Ethernet NIC layer for the F28388D CM EMAC.
 *             See nic_cm.h for the contract. Derived from
 *             research/01_cm_emac_sketch/nic_cm_sketch.c (reviewed again
 *             against the driver source for this file).
 *
 * Driver = C2000Ware 26.02 driverlib_cm (ethernet.c / ethernet.h), linked
 * from the prebuilt driverlib_cm.lib and NOT modified. Line numbers below
 * ("ETH.c:N") refer to
 *   C:/ti/C2000Ware_26_02_00_00/driverlib/f2838x/driverlib_cm/ethernet.c
 * and "ETH.h:N" to ethernet.h in the same folder.
 *
 * Status: run on hardware (hw/run1, hw/run3, hw/run4 RESULTS.md).
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "driverlib_cm.h"
#include "cm.h"
#include "nic_cm.h"

/* RX normal descriptor, write-back format, word 3 (DWC EQoS 4.x layout;
 * the driver itself uses PL = bits 14:0 and status bits 31:15, ETH.c:2906-
 * 2912, and CTXT = bit 30, ETH.h:572). */
#define RDES3_PL_M      0x00007FFFUL
#define RDES3_ES        0x00008000UL   /* error summary                     */
#define RDES3_LD        0x10000000UL   /* last descriptor  } masked away by */
#define RDES3_FD        0x20000000UL   /* first descriptor } ETH.c:2888     */
#define RDES3_CTXT      0x40000000UL   /* context descriptor                */

/* DP83822 (SNLS505H, section 8.6) */
#define PHY_BMCR        0x00U
#define PHY_BMSR        0x01U
#define PHY_IDR1        0x02U
#define PHY_IDR2        0x03U
#define PHY_ANAR        0x04U
#define PHY_ANLPAR      0x05U
#define PHY_REGCR       0x0DU
#define PHY_ADDAR       0x0EU
#define PHY_PHYSTS      0x10U
#define PHY_SOR1        0x0467U        /* extended: strap latch-in #1      */
#define PHYSTS_LINK     0x0001U
#define PHYSTS_10M      0x0002U
#define PHYSTS_FDX      0x0004U
#define PHYSTS_AN_DONE  0x0010U
#define DP83822_ID1     0x2000U        /* Table 8-3                        */
#define DP83822_ID2     0xA240U        /* Table 8-4, & 0xFFF0              */

#define TS_SENTINEL     0xFFFFFFFFUL   /* "no TX timestamp written back"   */

/* ---------------------------------------------------------------------- */
/* DMA-reachable buffers. C0/C1 RAM is CPU-only (SPRSP14E 8.3.8.8); E0/Sx  */
/* are reachable by the EMAC DMA (8.3.8.9). cm/link/cm_ecat_sections.cmd    */
/* puts both sections into E0RAM (16 KB): 8 x 1536 + NIC_TX_SLOTS x 1536.  */
/* ---------------------------------------------------------------------- */
#pragma DATA_SECTION(nic_rxbuf, ".nicbuf_rx")
#pragma DATA_ALIGN(nic_rxbuf, 32)
static uint8_t nic_rxbuf[NIC_RX_SLOTS][NIC_BUF_SIZE];

#pragma DATA_SECTION(nic_txbuf, ".nicbuf_tx")
#pragma DATA_ALIGN(nic_txbuf, 32)
static uint8_t nic_txbuf[NIC_TX_SLOTS][NIC_BUF_SIZE];

/* One Ethernet_Pkt_Desc per buffer: RX write-back overwrites des0, so the */
/* buffer address only survives in Ethernet_Pkt_Desc.dataBuffer (ETH.c:   */
/* 2973-2993 rewrites des0 from it on every submit).                        */
static Ethernet_Pkt_Desc nic_rxpkt[NIC_RX_SLOTS];
static Ethernet_Pkt_Desc nic_txpkt[NIC_TX_SLOTS];

typedef struct
{
    uint32_t seq;
    uint32_t busy;      /* owned by driver/DMA until pfcbFreePacket       */
    uint32_t ts_valid;
    uint32_t ts_req;
    uint64_t ts_ns;
} nic_txslot_t;

static nic_txslot_t     nic_txslot[NIC_TX_SLOTS];
static uint32_t         nic_txseq;
static uint32_t         nic_rxGiveIdx;
static Ethernet_Handle  nic_h;
static Ethernet_Device *nic_dev;          /* == &Ethernet_device_struct   */
static uint16_t         nic_rx_ethertype;
static uint8_t          nic_open_ok;
static nic_link_t       nic_link_state;

volatile nic_stats_t    g_nic_stats;
Ethernet_Statistics     g_nic_mmc;        /* MMC counters, accumulated     */

/* ---------------------------------------------------------------------- */
/* Driver callbacks (Ethernet_InitConfig.pfcb*). The driver's own          */
/* Ethernet_getPacketBuffer() hands out ONE shared descriptor over only 2  */
/* buffers (ETH.c:3941-3959) and is not weak, so we install our own.       */
/* ---------------------------------------------------------------------- */
static Ethernet_Pkt_Desc *nic_cbGetPacket(void)
{
    /* Called NIC_RX_SLOTS times by Ethernet_addPacketsIntoRxQueue() while
     * Ethernet_getHandle() fills the ring (ETH.c:2785-2794, no NULL check
     * on the function pointer itself). Hand out every buffer exactly once. */
    Ethernet_Pkt_Desc *p;

    if(nic_rxGiveIdx >= NIC_RX_SLOTS)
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
    /* Only used by Ethernet_removePacketsFromRxQueue() (ETH.c:3027), which
     * the polled path never calls; must still not be NULL. */
    (void)h;
    return(p);
}

static void nic_cbFreeTx(Ethernet_Handle h, Ethernet_Pkt_Desc *p)
{
    /* Called by Ethernet_removePacketsFromTxQueue() (ETH.c:2720-2722) with
     * h == handleApplication[0] == 0. The driver copies TDES0/TDES1 into
     * timeStampLow/High only if LD && TTSS (ETH.c:2694-2701). */
    uint32_t s = (uint32_t)p->pAppData;

    (void)h;
    if(s >= NIC_TX_SLOTS)
    {
        return;
    }
    if(p->timeStampHigh != TS_SENTINEL)
    {
        nic_txslot[s].ts_ns    = ((uint64_t)p->timeStampHigh * 1000000000ULL) +
                                 (uint64_t)p->timeStampLow;
        nic_txslot[s].ts_valid = 1U;
        g_nic_stats.tx_ts_ok++;
    }
    else
    {
        nic_txslot[s].ts_valid = 0U;
        if(nic_txslot[s].ts_req != 0U)
        {
            g_nic_stats.tx_ts_missing++;
        }
    }
    nic_txslot[s].busy = 0U;
    g_nic_stats.tx_reaped++;
}

/* ---------------------------------------------------------------------- */
/* MDIO. Ethernet_read/writePHYRegister() busy-wait on GB without timeout  */
/* (ETH.c:4889-4892, 4944-4947); one clause-22 access is ~64 MDC cycles,   */
/* i.e. ~64 us with CR=5 (CSR/124 at 125 MHz). Keep them out of the        */
/* real-time path.                                                          */
/* ---------------------------------------------------------------------- */
uint16_t nic_phy_read(uint16_t reg)
{
    return(Ethernet_readPHYRegister(EMAC_BASE, reg));
}

void nic_phy_write(uint16_t reg, uint16_t val)
{
    Ethernet_writePHYRegister(EMAC_BASE, (uint8_t)reg, val);
}

static uint16_t nic_phy_ext_read(uint16_t reg)
{
    /* SNLS505H 7.4.2.1: REGCR=0x001F, ADDAR=reg, REGCR=0x401F, read ADDAR */
    nic_phy_write(PHY_REGCR, 0x001FU);
    nic_phy_write(PHY_ADDAR, reg);
    nic_phy_write(PHY_REGCR, 0x401FU);
    return(nic_phy_read(PHY_ADDAR));
}

int nic_phy_read_all(nic_phy_regs_t *r)
{
    if(0U == nic_open_ok)
    {
        return(NIC_ERR_NOT_OPEN);
    }
    r->bmcr   = nic_phy_read(PHY_BMCR);
    (void)nic_phy_read(PHY_BMSR);           /* BMSR link bit is latched-low */
    r->bmsr   = nic_phy_read(PHY_BMSR);
    r->id1    = nic_phy_read(PHY_IDR1);
    r->id2    = nic_phy_read(PHY_IDR2);
    r->anar   = nic_phy_read(PHY_ANAR);
    r->anlpar = nic_phy_read(PHY_ANLPAR);
    r->physts = nic_phy_read(PHY_PHYSTS);
    r->sor1   = nic_phy_ext_read(PHY_SOR1);
    return(NIC_OK);
}

int nic_phy_restart_autoneg(uint16_t anar)
{
    if(0U == nic_open_ok)
    {
        return(NIC_ERR_NOT_OPEN);
    }
    nic_phy_write(PHY_ANAR, anar);          /* e.g. 0x0101: 100BASE-TX FD  */
    nic_phy_write(PHY_BMCR, 0x1200U);       /* AN enable + restart AN       */
    return(NIC_OK);
}

/* ---------------------------------------------------------------------- */
/* Time: IEEE 1588 system time as a 64-bit ns clock. Ethernet_getSysTimePTP */
/* (ETH.c:4170-4191) can return (sec-1, small ns) across a seconds carry,   */
/* so read sec / ns / sec.                                                  */
/* ---------------------------------------------------------------------- */
uint64_t nic_time_ns(void)
{
    uint32_t s1, ns, s2;

    do
    {
        s1 = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_SECONDS);
        ns = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_NANOSECONDS) &
             0x7FFFFFFFUL;
        s2 = HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_SECONDS);
    }
    while(s1 != s2);

    return(((uint64_t)s1 * 1000000000ULL) + (uint64_t)ns);
}

/* ---------------------------------------------------------------------- */
static void nic_rx_kick(void)
{
    uint32_t st = HWREG(EMAC_BASE + ETHERNET_O_DMA_CH0_STATUS);
    uint32_t clr = st & (ETHERNET_DMA_CH0_STATUS_RI |
                         ETHERNET_DMA_CH0_STATUS_RBU);

    g_nic_stats.dma_status_or |= st;    /* sticky record for the debugger  */
    if(0U != (st & ETHERNET_DMA_CH0_STATUS_RBU))
    {
        /* RX DMA met a software-owned descriptor and suspended. RBU and AIS
         * must be cleared together (driver comment, ETH.c:1218-1226). */
        g_nic_stats.rx_rbu++;
        clr |= ETHERNET_DMA_CH0_STATUS_AIS;
    }
    if(0U != (st & ETHERNET_DMA_CH0_STATUS_FBE))
    {
        /* Fatal bus error: the DMA stopped. Count each event once; the
         * driver has no recovery for it short of a new nic_open(). */
        g_nic_stats.dma_fbe++;
        clr |= ETHERNET_DMA_CH0_STATUS_FBE | ETHERNET_DMA_CH0_STATUS_AIS;
    }
    if(0U != clr)
    {
        /* status bits are write-1-to-clear (ETH.c:3258-3265 writes STATUS) */
        Ethernet_clearDMAChannelInterrupt(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
                                          clr | ETHERNET_DMA_CH0_STATUS_NIS);
    }
    /* Same tail value as Ethernet_getHandle() (one past the CH0 ring,
     * ETH.c:1839-1844). Ethernet_submitRxPacket() never writes the tail
     * pointer (ETH.c:2967-3002); a tail write resumes a suspended RX DMA
     * (the driver's own RBU recovery does the same, ETH.c:1295-1313). */
    Ethernet_writeRxDescTailPointer(EMAC_BASE, ETHERNET_DMA_CHANNEL_NUM_0,
                                    &nic_dev->rxDesc[NIC_RX_SLOTS]);
}

static void nic_tx_reap(void)
{
    Ethernet_DescCh *tx = &nic_dev->dmaObj.txDma[ETHERNET_DMA_CHANNEL_NUM_0];
    volatile Ethernet_HW_descriptor *d =
        (volatile Ethernet_HW_descriptor *)tx->descFirst;
    uint32_t i;

    if(0U == tx->descQueue.count)
    {
        return;
    }
    /* Ethernet_removePacketsFromTxQueue() frees EVERY queued packet using
     * the software count only, without looking at OWN (ETH.c:2656-2756,
     * Ethernet_HW_descQueueGetCount ETH.c:6319-6324). So call it only once
     * the DMA has released every TX descriptor of the channel. */
    for(i = 0U; i < tx->descMax; i++)
    {
        if(0U != (d[i].des3 & ETHERNET_DESC_OWNER))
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

/* ---------------------------------------------------------------------- */
/* Bounded clock checks. The driver busy-waits without a timeout on the DMA */
/* soft reset (needs the PHY's MII TX/RX clocks, ETH.c:3147-3160) and on    */
/* TSINIT / TSADDREG (need ENETCLK, ETH.c:4150-4163, 4283-4289). A missing  */
/* clock (CPU1 companion not run, stale handshake block, PHY in reset)      */
/* would hang the CM there, so do the same steps first with a timeout.      */
/* Waits count CPU cycles (DEVICE_DELAY_US), not a clock that might stop.   */
/* ---------------------------------------------------------------------- */
static int nic_probe_mii_clocks(void)
{
    uint32_t i;

    /* Same sequence as Ethernet_initInterface() (ETH.c:709-745): clock on,
     * CTRLSTS = key | MII | external clock (latched at the module reset),
     * peripheral reset, DMA soft reset. CM_init() already enabled the clock
     * (CM_enableAllPeripherals), so the register writes cannot fault. */
    Platform_enablePeripheral((uint32_t)SYSCTL_PERIPH_CLK_ENET);
    HWREG(EMAC_SS_BASE + ETHERNETSS_O_CTRLSTS) =
        ((((uint32_t)ETHERNET_SS_CTRLSTS_WRITE_KEY_VALUE <<
           ETHERNETSS_CTRLSTS_WRITE_KEY_S) & ETHERNETSS_CTRLSTS_WRITE_KEY_M) |
         ((uint32_t)ETHERNET_SS_PHY_INTF_SEL_MII <<
          ETHERNETSS_CTRLSTS_PHY_INTF_SEL_S) |
         ((uint32_t)ETHERNET_SS_CLK_SRC_EXTERNAL <<
          ETHERNET_SS_CTRLSTS_CLK_SRC_SEL_S));
    Platform_resetPeripheral((uint32_t)SYSCTL_PERIPH_RES_ENET);
    HWREG(EMAC_BASE + ETHERNET_O_DMA_MODE) = ETHERNET_DMA_MODE_SWR;
    for(i = 0U; i <= (NIC_CLK_PROBE_US / 10U); i++)
    {
        if(0U == (HWREG(EMAC_BASE + ETHERNET_O_DMA_MODE) & ETHERNET_DMA_MODE_SWR))
        {
            return(NIC_OK);
        }
        DEVICE_DELAY_US(10);
    }
    return(NIC_ERR_NO_MII_CLK);
}

static int nic_probe_ptp_clock(void)
{
    uint32_t i;

    /* TSINIT loads the system time from the update registers; it self-
     * clears after a few PTP reference clock cycles. The driver's setters
     * overwrite TIMESTAMP_CONTROL afterwards (ETH.c:4033). */
    HWREG(EMAC_BASE + ETHERNET_O_MAC_TIMESTAMP_CONTROL) =
                                        ETHERNET_MAC_TIMESTAMP_CONTROL_TSENA;
    HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_SECONDS_UPDATE)     = 0U;
    HWREG(EMAC_BASE + ETHERNET_O_MAC_SYSTEM_TIME_NANOSECONDS_UPDATE) = 0U;
    HWREG(EMAC_BASE + ETHERNET_O_MAC_TIMESTAMP_CONTROL) |=
                                        ETHERNET_MAC_TIMESTAMP_CONTROL_TSINIT;
    for(i = 0U; i <= (NIC_CLK_PROBE_US / 10U); i++)
    {
        if(0U == (HWREG(EMAC_BASE + ETHERNET_O_MAC_TIMESTAMP_CONTROL) &
                  ETHERNET_MAC_TIMESTAMP_CONTROL_TSINIT))
        {
            return(NIC_OK);
        }
        DEVICE_DELAY_US(10);
    }
    return(NIC_ERR_NO_PTP_CLK);
}

/* ---------------------------------------------------------------------- */
void nic_default_config(nic_config_t *c)
{
    (void)memset(c, 0, sizeof(*c));
    c->mac[0] = 0x02U;                 /* locally administered, unicast    */
    c->phy_addr          = 1U;         /* U17 strap default (TI ex2:195-199) */
    c->mdio_cr           = 5U;         /* TI ex2:193 / ex3:285              */
    c->rx_ethertype      = 0x88A4U;
    c->anar              = 0x0101U;    /* 100BASE-TX full duplex only       */
    c->phy_id_timeout_ms = 2000U;
    c->tx_store_forward  = 1U;
    c->rx_store_forward  = 1U;
    c->ptp_fine_update   = 0U;
    c->rx_promisc        = 1U;         /* see nic_cm.h "RX address filter" */
}

int nic_is_open(void)
{
    return((int)nic_open_ok);
}

int nic_open(const nic_config_t *c)
{
    Ethernet_InitInterfaceConfig ic;
    Ethernet_InitConfig *cfg;
    uint32_t t, macLo, macHi;
    uint16_t id1 = 0U, id2 = 0U;
    int rc;

    if((NULL == c) || (c->phy_addr > 31U) || (c->mdio_cr > 15U))
    {
        return(NIC_ERR_PARAM);
    }
    nic_open_ok = 0U;
    (void)memset((void *)&g_nic_stats, 0, sizeof(g_nic_stats));
    (void)memset(&g_nic_mmc, 0, sizeof(g_nic_mmc));
    (void)memset(nic_txslot, 0, sizeof(nic_txslot));
    (void)memset(&nic_link_state, 0, sizeof(nic_link_state));
    /* E0 has ECC: write every buffer word once before the DMA touches it */
    (void)memset(nic_rxbuf, 0, sizeof(nic_rxbuf));
    (void)memset(nic_txbuf, 0, sizeof(nic_txbuf));
    nic_rx_ethertype = c->rx_ethertype;

    /*
     * 1. Interface. memset first: TI's examples leave clockSel and the RevMII
     *    addresses uninitialised; Ethernet_initInterface() shifts clockSel
     *    into ETHERNETSS_CTRLSTS (ETH.c:722-729).
     *    ptrCoreInterrupt* = NULL: with TI's Interrupt_*InProcessor hooks the
     *    driver unconditionally re-enables interrupts (e.g. ETH.c:2636-2639).
     */
    (void)memset(&ic, 0, sizeof(ic));
    ic.ssbase        = EMAC_SS_BASE;
    ic.enet_base     = EMAC_BASE;
    ic.phyMode       = ETHERNET_SS_PHY_INTF_SEL_MII;
    ic.clockSel      = ETHERNET_SS_CLK_SRC_EXTERNAL;
    ic.peripheralNum = SYSCTL_PERIPH_CLK_ENET;   /* == SYSCTL_PERIPH_RES_ENET */
    ic.ptrPlatformPeripheralEnable = &Platform_enablePeripheral;
    ic.ptrPlatformPeripheralReset  = &Platform_resetPeripheral;
    ic.ptrPlatformInterruptEnable  = NULL;
    ic.ptrPlatformInterruptDisable = NULL;
    ic.ptrCoreInterruptDisable     = NULL;
    ic.ptrCoreInterruptEnable      = NULL;
    ic.interruptNum[ETHERNET_GENERIC_INTERRUPT] = INT_EMAC;
    ic.interruptNum[ETHERNET_TX_INTR_CH0]       = INT_EMAC_TX0;
    ic.interruptNum[ETHERNET_TX_INTR_CH1]       = INT_EMAC_TX1;
    ic.interruptNum[ETHERNET_RX_INTR_CH0]       = INT_EMAC_RX0;
    ic.interruptNum[ETHERNET_RX_INTR_CH1]       = INT_EMAC_RX1;

    /* Ethernet_initInterface() contains the DMA soft reset and spins until
     * it finishes, which needs the PHY's MII TX/RX clocks: prove first,
     * with a timeout, that it does finish. */
    rc = nic_probe_mii_clocks();
    if(NIC_OK != rc)
    {
        return(rc);
    }
    cfg = Ethernet_initInterface(ic);
    Ethernet_getInitConfig(cfg);

    /*
     * 2. Configuration, edited through cfg (== &Ethernet_device_struct.
     *    initConfig, ETH.c:753): getHandle() reads chInfo from there
     *    (ETH.c:1827-1837), not from the pointer it is given.
     */
    cfg->numChannels = 1U;                                     /* CH0 only */
    cfg->chInfo[ETHERNET_CH_DIR_RX][0].dmaBufferSize = NIC_BUF_SIZE / 4U;
    if(0U == c->tx_store_forward)
    {
        cfg->chInfo[ETHERNET_CH_DIR_TX][0].storeNForward =
                                         ETHERNET_MTL_TXQ_OPMODE_TSF_DISABLE;
    }
    if(0U == c->rx_store_forward)
    {
        cfg->chInfo[ETHERNET_CH_DIR_RX][0].storeNForward =
                                         ETHERNET_MTL_RX_Q_OP_MODE_RSF_DISABLE;
    }
    cfg->pfcbGetPacket         = &nic_cbGetPacket;
    cfg->pfcbRxPacket          = &nic_cbRxPacket;
    cfg->pfcbFreePacket        = &nic_cbFreeTx;
    cfg->pfcbDeletePackets     = NULL;
    cfg->pfcbLPIPacketReceived = NULL;
    /* RX address filter: getInitConfig() leaves PR/PM/RA off (ETH.c:799-
     * 813), i.e. the MAC itself drops multicast and unicast to other MACs
     * before the DMA, and nothing would count them. With rx_promisc (the
     * default) PR is set so every frame reaches the ring and is counted;
     * the TX safety checks of the callers depend on that (nic_cm.h). The
     * EtherType filter in nic_recv() is unchanged. getHandle() writes this
     * struct into MAC_PACKET_FILTER after the module reset (ETH.c:1886-
     * 1887, |= on a register that is 0 after the reset). */
    cfg->macFilterConfig.promiscuousMode =
        (0U != c->rx_promisc) ? ETHERNET_ENABLE : ETHERNET_DISABLE;
    nic_rxGiveIdx = 0U;

    if(ETHERNET_RET_SUCCESS !=
       Ethernet_getHandle((Ethernet_Handle)1, cfg, &nic_h))
    {
        return(NIC_ERR_DRIVER);
    }
    nic_dev = (Ethernet_Device *)nic_h;
    if(nic_rxGiveIdx != NIC_RX_SLOTS)
    {
        return(NIC_ERR_RXFILL);
    }
    if(((0U != c->rx_promisc) ? ETHERNET_MAC_PACKET_FILTER_PR : 0U) !=
       (HWREG(EMAC_BASE + ETHERNET_O_MAC_PACKET_FILTER) &
        ETHERNET_MAC_PACKET_FILTER_PR))
    {
        return(NIC_ERR_FILTER);
    }

    /*
     * 3. MDIO. getHandle() left CR=0b1000 (CSR/4 = 31.25 MHz at 125 MHz,
     *    above the DP83822's 25 MHz) and PA=0 (ETH.c:1891-1894).
     *    configureMDIO() overwrites the register, configurePHYAddress() ORs
     *    (ETH.c:4813-4830): call in this order, exactly once.
     */
    Ethernet_configureMDIO(EMAC_BASE, 0U, (uint32_t)c->mdio_cr, 0U);
    Ethernet_configurePHYAddress(EMAC_BASE, c->phy_addr);

    /* 4. MAC address 0 (getHandle() wrote 04:03:02:01:06:05, ETH.c:1866-
     *    1870); byte order as Ethernet_setMACAddr() expects (ETH.c:3571). */
    macLo = (uint32_t)c->mac[0] | ((uint32_t)c->mac[1] << 8) |
            ((uint32_t)c->mac[2] << 16) | ((uint32_t)c->mac[3] << 24);
    macHi = (uint32_t)c->mac[4] | ((uint32_t)c->mac[5] << 8);
    Ethernet_setMACAddr(EMAC_BASE, 0U, macHi, macLo, ETHERNET_CHANNEL_0);

    /*
     * 5. IEEE 1588 system time (spins on TSINIT / TSADDREG: needs ENETCLK,
     *    proven first with a timeout by nic_probe_ptp_clock()).
     *    Digital rollover. No TSENALL / TSIPENA / TSIPV4ENA: no RX frame is
     *    timestamped, so no RX context descriptors appear in the ring.
     */
    rc = nic_probe_ptp_clock();
    if(NIC_OK != rc)
    {
        return(rc);
    }
    if(0U != c->ptp_fine_update)
    {
        /* 100 MHz * 2^31/2^32 = 50 M updates/s * 20 ns = 1 s/s */
        Ethernet_setConfigTimestampPTP(EMAC_BASE,
                                       ETHERNET_MAC_TIMESTAMP_CONTROL_TSCTRLSSR |
                                       ETHERNET_MAC_TIMESTAMP_CONTROL_TSCFUPDT,
                                       20.0F);
        Ethernet_enableSysTimePTP(EMAC_BASE);
        Ethernet_setAddend(EMAC_BASE, 0x80000000UL);
    }
    else
    {
        /* as TI ethernet_ex4_ptp_basic_master.c:274-291: coarse, 10 ns */
        Ethernet_setConfigTimestampPTP(EMAC_BASE,
                                       ETHERNET_MAC_TIMESTAMP_CONTROL_TSCTRLSSR,
                                       10.0F);
        Ethernet_enableSysTimePTP(EMAC_BASE);
    }
    Ethernet_setSysTimePTP(EMAC_BASE, 0U, 0U);

    nic_open_ok = 1U;
    nic_rx_kick();

    /* 6. Wait for the PHY to answer (>= 2 ms after RESET_N release). */
    for(t = 0U; t < c->phy_id_timeout_ms; t++)
    {
        id1 = nic_phy_read(PHY_IDR1);
        id2 = nic_phy_read(PHY_IDR2);
        if((DP83822_ID1 == id1) && (DP83822_ID2 == (id2 & 0xFFF0U)))
        {
            break;
        }
        DEVICE_DELAY_US(1000);
    }
    if((DP83822_ID1 != id1) || (DP83822_ID2 != (id2 & 0xFFF0U)))
    {
        return(NIC_ERR_PHY_ID);         /* nic stays open: RX/TX usable    */
    }

    /* 7. Advertisement (EtherCAT needs 100BASE-TX FD). */
    if(0U != c->anar)
    {
        (void)nic_phy_restart_autoneg(c->anar);
    }
    return(NIC_OK);
}

/* ---------------------------------------------------------------------- */
int nic_link_update(nic_link_t *l)
{
    uint16_t s;
    uint8_t up, sp100, fdx, an;
    int changed = 0;

    if(0U == nic_open_ok)
    {
        return(NIC_ERR_NOT_OPEN);
    }
    /* PHYSTS.0 is a copy of the BMSR link bit, which is latched low (RC)
     * and is not cleared by reading PHYSTS (DP83822 SNLS505H Table 8-16,
     * research/04_work/ref/dp83822_snls505h.txt:3840-3845). After the AN
     * restart in nic_open() the latch holds "link down" until BMSR is read,
     * so without this read PHYSTS never shows the link (found on hardware
     * 2026-12-09: 601 polls, PHYSTS.0 = 0 while BMSR said link up). */
    (void)nic_phy_read(PHY_BMSR);
    s     = nic_phy_read(PHY_PHYSTS);                 /* Table 8-16 */
    up    = (uint8_t)((0U != (s & PHYSTS_LINK)) ? 1U : 0U);
    sp100 = (uint8_t)((0U == (s & PHYSTS_10M)) ? 1U : 0U);
    fdx   = (uint8_t)((0U != (s & PHYSTS_FDX)) ? 1U : 0U);
    an    = (uint8_t)((0U != (s & PHYSTS_AN_DONE)) ? 1U : 0U);

    if((up != nic_link_state.up) ||
       ((0U != up) && ((sp100 != nic_link_state.speed100) ||
                       (fdx != nic_link_state.full_duplex))))
    {
        changed = 1;
        nic_link_state.changes++;
        if(0U != up)
        {
            /* MAC speed / duplex / CRC strip. The driver and TI's examples
             * set neither FES nor CST (bits: hw_emac.h:313-347; setters are
             * |= / &=~, ETH.c:5294-5302). */
            Ethernet_clearMACConfiguration(EMAC_BASE,
                                           ETHERNET_MAC_CONFIGURATION_RE |
                                           ETHERNET_MAC_CONFIGURATION_TE);
            if(0U != sp100)
            {
                Ethernet_setMACConfiguration(EMAC_BASE,
                                             ETHERNET_MAC_CONFIGURATION_FES);
            }
            else
            {
                Ethernet_clearMACConfiguration(EMAC_BASE,
                                               ETHERNET_MAC_CONFIGURATION_FES);
            }
            if(0U != fdx)
            {
                Ethernet_setMACConfiguration(EMAC_BASE,
                                             ETHERNET_MAC_CONFIGURATION_DM);
            }
            else
            {
                Ethernet_clearMACConfiguration(EMAC_BASE,
                                               ETHERNET_MAC_CONFIGURATION_DM);
            }
            Ethernet_setMACConfiguration(EMAC_BASE,
                                         ETHERNET_MAC_CONFIGURATION_CST |
                                         ETHERNET_MAC_CONFIGURATION_RE |
                                         ETHERNET_MAC_CONFIGURATION_TE);
        }
    }
    nic_link_state.up          = up;
    nic_link_state.speed100    = sp100;
    nic_link_state.full_duplex = fdx;
    nic_link_state.an_complete = an;
    nic_link_state.physts      = s;
    if(NULL != l)
    {
        *l = nic_link_state;
    }
    return(changed);
}

/* ---------------------------------------------------------------------- */
int nic_send(const void *frame, uint32_t len, uint32_t flags,
             uint32_t *ticket)
{
    Ethernet_DescCh *tx;
    Ethernet_Pkt_Desc *d;
    uint32_t s, rc;

    if(0U == nic_open_ok)
    {
        return(NIC_ERR_NOT_OPEN);
    }
    if((NULL == frame) || (len < 14U) || (len > NIC_MAX_FRAME))
    {
        return(NIC_ERR_LEN);
    }
    nic_tx_reap();
    for(s = 0U; (s < NIC_TX_SLOTS) && (0U != nic_txslot[s].busy); s++)
    {
    }
    if(NIC_TX_SLOTS == s)
    {
        g_nic_stats.tx_busy++;
        return(NIC_ERR_BUSY);
    }
    (void)memcpy(nic_txbuf[s], frame, len);

    d = &nic_txpkt[s];
    (void)memset(d, 0, sizeof(*d));      /* extendedFlags MUST be 0: CTXT    */
                                         /* path otherwise (ETH.c:2322)      */
    d->dataBuffer     = nic_txbuf[s];
    d->dataOffset     = 0U;
    d->bufferLength   = len;
    d->validLength    = len;             /* -> TDES2 buffer length (2565)   */
    d->pktLength      = len;             /* -> TDES3 FL + MTU check (926)   */
    d->numPktFrags    = 1U;              /* checked at ETH.c:957-961        */
    d->pktChannel     = ETHERNET_DMA_CHANNEL_NUM_0;
    d->nextPacketDesc = NULL;
    /* CRC_PAD_INS (=0): MAC pads to 60 B and appends the FCS; SA_NO_INS (=0):
     * the SA in the frame is sent as is (ETH.h:540-551). */
    d->flags          = ETHERNET_PKT_FLAG_SOP | ETHERNET_PKT_FLAG_EOP |
                        ETHERNET_PKT_FLAG_SA_NO_INS |
                        ETHERNET_PKT_FLAG_CRC_PAD_INS;
    if(0U != (flags & NIC_SEND_TX_TIMESTAMP))
    {
        d->flags |= ETHERNET_PKT_FLAG_TTSE;  /* -> TDES2.TTSE (ETH.c:2577) */
    }
    d->timeStampLow   = TS_SENTINEL;     /* overwritten only if TTSS        */
    d->timeStampHigh  = TS_SENTINEL;
    d->pAppData       = (void *)s;

    nic_txseq++;
    nic_txslot[s].seq      = nic_txseq;
    nic_txslot[s].busy     = 1U;
    nic_txslot[s].ts_valid = 0U;
    nic_txslot[s].ts_req   = flags & NIC_SEND_TX_TIMESTAMP;

    /* Non-blocking: queues on waitQueue and posts to the ring if there is
     * room and descFirst[indexWrite] is not DMA-owned (ETH.c:981-983,
     * 2291-2305). It returns SUCCESS even if the frame stays queued. */
    rc = Ethernet_sendPacket(nic_h, d);
    if(ETHERNET_RET_SUCCESS != rc)
    {
        nic_txslot[s].busy = 0U;
        g_nic_stats.tx_err++;
        g_nic_stats.tx_last_err = rc;
        return(NIC_ERR_SEND);
    }
    tx = &nic_dev->dmaObj.txDma[ETHERNET_DMA_CHANNEL_NUM_0];
    if(0U != tx->waitQueue.count)
    {
        /* would only be posted at the next removePacketsFromTxQueue()
         * (ETH.c:2767-2771): count it, it means NIC_TX_SLOTS is too big */
        g_nic_stats.tx_waitq++;
    }
    g_nic_stats.tx_frames++;
    if(NULL != ticket)
    {
        *ticket = (nic_txseq << 4) | s;
    }
    return((int)len);
}

int nic_tx_result(uint32_t ticket, uint64_t *hw_ts_ns)
{
    uint32_t s = ticket & 0xFU;

    /* the ticket carries 28 bits of the sequence number (see nic_send) */
    if((s >= NIC_TX_SLOTS) || ((nic_txslot[s].seq & 0x0FFFFFFFUL) != (ticket >> 4)))
    {
        return(NIC_TX_GONE);
    }
    if(0U != nic_txslot[s].busy)
    {
        return(NIC_TX_PENDING);
    }
    if(0U != nic_txslot[s].ts_valid)
    {
        if(NULL != hw_ts_ns)
        {
            *hw_ts_ns = nic_txslot[s].ts_ns;
        }
        return(NIC_TX_DONE_TS);
    }
    return(NIC_TX_DONE);
}

/* ---------------------------------------------------------------------- */
int nic_recv(void *buf, uint32_t maxlen)
{
    Ethernet_DescCh *rx;
    volatile Ethernet_HW_descriptor *ring;
    Ethernet_Pkt_Desc *p, *q;
    const uint8_t *f;
    uint32_t d3, len;
    uint16_t etype;
    uint8_t ctxt;
    int ret = 0;

    if(0U == nic_open_ok)
    {
        return(NIC_ERR_NOT_OPEN);
    }
    rx   = &nic_dev->dmaObj.rxDma[ETHERNET_DMA_CHANNEL_NUM_0];
    ring = (volatile Ethernet_HW_descriptor *)rx->descFirst;

    while(0 == ret)
    {
        /* Peek RDES3 before the driver masks FD/LD/CTXT (ETH.c:2888). The
         * descriptor is software-owned once OWN=0, so it cannot change
         * between this read and the driver's. */
        d3 = ring[rx->indexRead].des3;
        if(0U != (d3 & ETHERNET_DESC_OWNER))
        {
            break;                                 /* nothing (more)       */
        }
        p = Ethernet_retrieveRxPacket(rx, ETHERNET_COMPLETION_NORMAL);
        if(NULL == p)
        {
            break;
        }
        ctxt = p->nextBufferDiscarded;
        len  = d3 & RDES3_PL_M;
        f    = &p->dataBuffer[p->dataOffset];

        if((d3 & (RDES3_FD | RDES3_LD | RDES3_CTXT)) != (RDES3_FD | RDES3_LD))
        {
            g_nic_stats.rx_err_frag++;
        }
        else if(0U != (d3 & RDES3_ES))
        {
            g_nic_stats.rx_err_es++;
        }
        else if(len < 14U)
        {
            g_nic_stats.rx_runt++;
        }
        else
        {
            etype = (uint16_t)(((uint16_t)f[12] << 8) | (uint16_t)f[13]);
            if((0U != nic_rx_ethertype) && (etype != nic_rx_ethertype))
            {
                g_nic_stats.rx_filtered++;
            }
            else if(len > maxlen)
            {
                g_nic_stats.rx_too_long++;
            }
            else
            {
                (void)memcpy(buf, f, len);
                ret = (int)len;
                g_nic_stats.rx_frames++;
            }
        }

        /* Give the same buffer back (OWN=1). retrieveRxPacket() only ever
         * sets nextBufferDiscarded (ETH.c:2940), so clear it here. */
        p->nextBufferDiscarded = 0U;
        Ethernet_submitRxPacket(rx, p);
        if(0U != ctxt)
        {
            /* The driver also consumed the following context descriptor
             * (indexRead += 2, descCount -= 2) but popped only one packet
             * (ETH.c:2915-2945). Re-arm that slot's buffer too, as
             * Ethernet_removePacketsFromRxQueue() does (ETH.c:3043-3056). */
            g_nic_stats.rx_ctxt++;
            q = Ethernet_performPopOnPacketQueue(&rx->descQueue);
            if(NULL != q)
            {
                q->nextBufferDiscarded = 0U;
                Ethernet_submitRxPacket(rx, q);
            }
        }
    }
    nic_rx_kick();
    return(ret);
}

/* ---------------------------------------------------------------------- */
void nic_service(void)
{
    uint32_t v;

    if(0U == nic_open_ok)
    {
        return;
    }
    g_nic_stats.service_calls++;
    nic_tx_reap();
    /* Missed-frame counters. DWC EQoS documents both as cleared on read;
     * not verified on this device (if they are not, these sums overcount). */
    v = HWREG(EMAC_BASE + ETHERNET_O_DMA_CH0_MISS_FRAME_CNT);
    g_nic_stats.rx_dma_missed += v & ETHERNET_DMA_CH0_MISS_FRAME_CNT_MFC_M;
    v = HWREG(EMAC_BASE + ETHERNET_O_MTL_RXQ0_MISSED_PACKET_OVERFLOW_CNT);
    g_nic_stats.rx_mtl_ovf += v &
        ETHERNET_MTL_RXQ0_MISSED_PACKET_OVERFLOW_CNT_OVFPKTCNT_M;
    g_nic_stats.rx_mtl_missed +=
        (v & ETHERNET_MTL_RXQ0_MISSED_PACKET_OVERFLOW_CNT_MISPKTCNT_M) >>
        ETHERNET_MTL_RXQ0_MISSED_PACKET_OVERFLOW_CNT_MISPKTCNT_S;
}

void nic_update_mmc(void)
{
    /* Ethernet_getStatistics() ADDS the reset-on-read MMC registers into the
     * caller's struct (ETH.c:1744-1777; RSTONRD set by getHandle, 1897). */
    if(0U != nic_open_ok)
    {
        (void)Ethernet_getStatistics(nic_h, &g_nic_mmc);
    }
}
