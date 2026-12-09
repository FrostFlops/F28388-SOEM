/*
 * nic_cm.h -- polled raw-Ethernet NIC layer for the F28388D CM EMAC
 *             (C2000Ware 26.02 driverlib_cm, prebuilt driverlib_cm.lib,
 *             UNMODIFIED) + the DP83822 PHY behind controlCARD J4.
 *
 * Purpose: the hardware contract an EtherCAT master needs (SOEM's rtk port
 * reduces it to oshw_mac_init / oshw_mac_send / oshw_mac_recv):
 *   nic_open()   -> oshw_mac_init()
 *   nic_send()   -> oshw_mac_send()    (copies the frame, non-blocking)
 *   nic_recv()   -> oshw_mac_recv()    (copies the frame, non-blocking)
 *   nic_time_ns()-> osal time base     (EMAC IEEE-1588 system time)
 * This file does not depend on SOEM, SOEM does not depend on it: the
 * future cm/soem_port/ glue maps one onto the other.
 *
 * Execution model: everything is polled from ONE context (no ISR, the
 * driver's critical-section hooks are NULL). Not re-entrant.
 *
 * Preconditions (done by the CPU1 companion, see cm/cpu1/cpu1_main.c):
 * ENETCLK running (PTP reference, NIC_PTP_REF_HZ), the 17 MII/MDIO pins
 * muxed to the EMAC, PHY out of power-down and reset. The driver itself
 * would spin forever without them (Ethernet_resetModule() on the DMA soft
 * reset without MII clocks, ethernet.c:3147-3160; the PTP setters without
 * ENETCLK, ethernet.c:4150-4163, 4283-4289), so nic_open() first runs the
 * same soft reset / TSINIT with a timeout and returns NIC_ERR_NO_MII_CLK /
 * NIC_ERR_NO_PTP_CLK instead of hanging.
 *
 * RX address filter: promiscuous by default (cfg.rx_promisc = 1, like
 * SOEM's linux nicdrv.c:166 IFF_PROMISC). EtherCAT replies are broadcasts
 * and would pass the driver's default filter anyway; promiscuous mode is
 * there so that EVERY frame on the wire (multicast, unicast to other MACs)
 * reaches the RX ring and is counted (g_nic_stats.rx_filtered for non-
 * EtherCAT frames). The TX safety checks of the probe and of the SOEM glue
 * rely on that count. nic_recv() still delivers only rx_ethertype.
 *
 * Status: run on hardware (hw/run1, hw/run3, hw/run4 RESULTS.md; cm/README.md).
 */
#ifndef NIC_CM_H
#define NIC_CM_H

#include <stdint.h>

/* ---- return codes ---------------------------------------------------- */
#define NIC_OK               0
#define NIC_ERR_PARAM      (-1)
#define NIC_ERR_DRIVER     (-2)   /* Ethernet_getHandle() failed            */
#define NIC_ERR_RXFILL     (-3)   /* RX ring could not be filled            */
#define NIC_ERR_PHY_ID     (-4)   /* no DP83822 ID at the PHY address       */
#define NIC_ERR_NOT_OPEN   (-5)
#define NIC_ERR_BUSY       (-6)   /* all TX slots still owned by the DMA    */
#define NIC_ERR_SEND       (-7)   /* Ethernet_sendPacket() rejected it      */
#define NIC_ERR_LEN        (-8)
#define NIC_ERR_NO_MII_CLK (-9)   /* DMA soft reset did not finish: no MII  */
                                  /* TX/RX clocks (pins / PHY not set up)   */
#define NIC_ERR_NO_PTP_CLK (-10)  /* TSINIT did not finish: no ENETCLK      */
#define NIC_ERR_FILTER     (-11)  /* MAC_PACKET_FILTER read-back mismatch   */

/* ---- sizes ----------------------------------------------------------- */
#define NIC_MAX_FRAME      1514U  /* DA..payload, without FCS              */
#define NIC_BUF_SIZE       1536U  /* per DMA buffer; RBSZ = this / 4 units  */
#ifndef NIC_TX_SLOTS
#define NIC_TX_SLOTS       2U     /* <= 8; buffers live in section .nicbuf_tx */
#endif
#define NIC_RX_SLOTS       8U     /* fixed by the prebuilt driver (ethernet.h:466) */

/* PTP reference clock the SSINC values in nic_open() assume (ENETCLK =
 * SYSPLL / 2 set by the CPU1 companion). Callers compare it with the clock
 * CPU1 publishes before calling nic_open(). */
#define NIC_PTP_REF_HZ     100000000UL

/* Upper bound of the bounded clock checks in nic_open() (MII clocks via the
 * DMA soft reset, ENETCLK via TSINIT). Both finish within a few clock
 * cycles when the clock runs. Counted with DEVICE_DELAY_US (CPU cycles). */
#ifndef NIC_CLK_PROBE_US
#define NIC_CLK_PROBE_US   20000U
#endif

/* ---- nic_send() flags -------------------------------------------------- */
#define NIC_SEND_TX_TIMESTAMP  0x1U   /* request a hardware TX timestamp (TTSE) */

/* ---- nic_tx_result() return values ----------------------------------- */
#define NIC_TX_PENDING     0      /* DMA still owns the frame / not reaped */
#define NIC_TX_DONE        1      /* sent, no hardware timestamp            */
#define NIC_TX_DONE_TS     2      /* sent, *hw_ts_ns valid                  */
#define NIC_TX_GONE      (-1)     /* ticket unknown (slot reused)           */

typedef struct
{
    uint8_t  mac[6];          /* written to MAC address 0 (DA filter)       */
    uint8_t  phy_addr;        /* DP83822 U17 on the controlCARD: 1          */
    uint8_t  mdio_cr;         /* MAC_MDIO_ADDRESS.CR; 5 as in TI ex2/ex3    */
    uint16_t rx_ethertype;    /* deliver only this EtherType; 0 = all       */
    uint16_t anar;            /* PHY ANAR to advertise; 0 = leave the PHY   */
    uint32_t phy_id_timeout_ms;
    uint8_t  tx_store_forward;/* 1: TSF (driver default) 0: threshold mode  */
    uint8_t  rx_store_forward;/* 1: RSF (driver default) 0: threshold mode  */
    uint8_t  ptp_fine_update; /* 0: coarse, SSINC 10 ns (TI ex4); 1: fine, addend 2^31, SSINC 20 ns */
    uint8_t  rx_promisc;      /* 1 (default): MAC_PACKET_FILTER.PR, every  */
                              /* frame reaches the ring and is counted     */
} nic_config_t;

typedef struct
{
    uint16_t bmcr, bmsr, id1, id2, anar, anlpar, physts, sor1;
} nic_phy_regs_t;

typedef struct
{
    uint8_t  up;              /* PHYSTS.0                                   */
    uint8_t  speed100;        /* !PHYSTS.1                                  */
    uint8_t  full_duplex;     /* PHYSTS.2                                   */
    uint8_t  an_complete;     /* PHYSTS.4                                   */
    uint16_t physts;          /* raw                                        */
    uint16_t pad;
    uint32_t changes;         /* link transitions seen by nic_link_update() */
} nic_link_t;

typedef struct
{
    /* TX */
    uint32_t tx_frames;       /* accepted by Ethernet_sendPacket()          */
    uint32_t tx_busy;         /* nic_send() found no free slot              */
    uint32_t tx_err;          /* Ethernet_sendPacket() != SUCCESS           */
    uint32_t tx_waitq;        /* frame left in the driver's waitQueue       */
    uint32_t tx_reaped;       /* completions (pfcbFreePacket calls)         */
    uint32_t tx_ts_ok;        /* completions with TTSS timestamp            */
    uint32_t tx_ts_missing;   /* TTSE requested but no timestamp            */
    uint32_t tx_last_err;     /* last driver error code                     */
    /* RX */
    uint32_t rx_frames;       /* delivered to the caller                    */
    uint32_t rx_filtered;     /* good frames with another EtherType         */
    uint32_t rx_err_es;       /* RDES3.ES set                               */
    uint32_t rx_err_frag;     /* not FD+LD in one descriptor                */
    uint32_t rx_ctxt;         /* context descriptor consumed (timestamp)    */
    uint32_t rx_runt;         /* < 14 bytes                                 */
    uint32_t rx_too_long;     /* > caller's buffer                          */
    uint32_t rx_rbu;          /* DMA_CH0_STATUS.RBU seen (ring was full)    */
    /* hardware counters (accumulated by nic_service, assumed clear-on-read) */
    uint32_t rx_dma_missed;   /* DMA_CH0_MISS_FRAME_CNT.MFC                 */
    uint32_t rx_mtl_ovf;      /* MTL_RXQ0_MISSED_PACKET_OVERFLOW_CNT.OVFPKTCNT */
    uint32_t rx_mtl_missed;   /* ... .MISPKTCNT                             */
    uint32_t dma_fbe;         /* DMA_CH0_STATUS.FBE (fatal bus error) seen  */
    uint32_t dma_status_or;   /* OR of every DMA_CH0_STATUS value read      */
    uint32_t service_calls;
} nic_stats_t;

extern volatile nic_stats_t g_nic_stats;

void     nic_default_config(nic_config_t *cfg);
int      nic_open(const nic_config_t *cfg);
int      nic_is_open(void);
int      nic_phy_read_all(nic_phy_regs_t *regs);     /* ~9 MDIO accesses  */
uint16_t nic_phy_read(uint16_t reg);
void     nic_phy_write(uint16_t reg, uint16_t val);
int      nic_phy_restart_autoneg(uint16_t anar);
int      nic_link_update(nic_link_t *link);          /* 1 = state changed */
int      nic_send(const void *frame, uint32_t len, uint32_t flags,
                  uint32_t *ticket);
int      nic_tx_result(uint32_t ticket, uint64_t *hw_ts_ns);
int      nic_recv(void *buf, uint32_t maxlen);
void     nic_service(void);
uint64_t nic_time_ns(void);
void     nic_update_mmc(void);   /* accumulates MMC counters into g_nic_mmc */

#endif /* NIC_CM_H */
