/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * Application-facing extras of the F2838x CM EMAC glue
 * (oshw_mac_f2838x_emac.c): defaults, a status/control block for the
 * debugger and a low-rate service call. Not used by SOEM itself.
 *
 * TX safety (EtherCAT frames are broadcasts that every ESC forwards; the
 * master must be wired DIRECTLY to the first slave, never through a switch
 * or into a LAN). The checks below are a heuristic safety net; the safety
 * itself comes from the wiring:
 *  1. oshw_mac_init() waits for a 100 Mbit/s full-duplex link, then listens
 *     for quiet_ms (10 s). If any frame arrives in that window (a direct
 *     cable to an ESC is silent, a LAN normally is not) init fails and
 *     nothing is sent. "Any frame" holds because nic_open() puts the MAC in
 *     promiscuous mode (nic_config_t.rx_promisc): with the driver's default
 *     address filter the MAC drops multicast and unicast to other MACs
 *     before they can be counted, and only broadcasts would be seen. A LAN
 *     that happens to be silent for the whole window still passes.
 *  2. While running, any received non-EtherCAT frame trips the guard and
 *     blocks all further transmission. It cannot stop the burst of
 *     broadcast writes that ecx_config_init() sends in its first
 *     milliseconds: only check 1 protects against those.
 * force_tx = 1 skips both checks (never do this with J4 on a LAN).
 *
 * DMA failure: a DMA fatal bus error, or no free TX slot on
 * OSHW_MAC_EMAC_TX_STALL_MAX consecutive sends, moves the glue to
 * OSHW_MAC_ST_DMA_ERROR; every later send then fails at once instead of
 * spinning OSHW_MAC_EMAC_TX_WAIT_US per frame. There is no automatic
 * recovery (it would need nic_open() and a new quiet window).
 */

#ifndef _oshw_mac_f2838x_emac_
#define _oshw_mac_f2838x_emac_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#ifndef OSHW_MAC_EMAC_QUIET_MS
#define OSHW_MAC_EMAC_QUIET_MS    10000U  /**< listen-before-talk window   */
#endif
#ifndef OSHW_MAC_EMAC_LINK_MS
#define OSHW_MAC_EMAC_LINK_MS      6000U  /**< wait for link in init       */
#endif
#ifndef OSHW_MAC_EMAC_TX_WAIT_US
#define OSHW_MAC_EMAC_TX_WAIT_US    500U  /**< max wait for a free TX slot */
#endif
#ifndef OSHW_MAC_EMAC_TX_STALL_MAX
#define OSHW_MAC_EMAC_TX_STALL_MAX    4U  /**< consecutive sends without a */
#endif                                    /**< free TX slot -> DMA_ERROR   */

/* g_oshw_mac_emac.state */
#define OSHW_MAC_ST_CLOSED     0U
#define OSHW_MAC_ST_NIC_ERROR  1U  /* nic_open() failed (see nic_rc)          */
#define OSHW_MAC_ST_NO_LINK    2U  /* no link within link_timeout_ms          */
#define OSHW_MAC_ST_BAD_LINK   3U  /* link is not 100 Mbit/s full duplex      */
#define OSHW_MAC_ST_QUIET      4U  /* listening before the first TX           */
#define OSHW_MAC_ST_RUNNING    5U  /* TX allowed                              */
#define OSHW_MAC_ST_GUARD      6U  /* TX blocked by the guard (see guard_why) */
#define OSHW_MAC_ST_DMA_ERROR  7U  /* DMA fatal bus error / TX stalled (dma_error) */

/* g_oshw_mac_emac.dma_error */
#define OSHW_MAC_DMA_OK            0U
#define OSHW_MAC_DMA_FBE           1U  /* DMA_CH0_STATUS.FBE (g_nic_stats.dma_fbe) */
#define OSHW_MAC_DMA_TX_STALL      2U  /* TX slots not released by the DMA     */

/* g_oshw_mac_emac.guard_why */
#define OSHW_MAC_GUARD_NONE        0U
#define OSHW_MAC_GUARD_QUIET_RX    1U  /* frames received while listening    */
#define OSHW_MAC_GUARD_NON_ECAT    2U  /* non-EtherCAT frame while running   */

typedef struct
{
   /* control: may be changed (debugger / application) before ecx_init() */
   uint32_t quiet_ms;
   uint32_t link_timeout_ms;
   uint32_t force_tx;
   uint8_t  nic_mac[6];       /**< address written to the EMAC (DA filter) */
   uint8_t  pad[2];
   /* status */
   uint32_t state;            /**< OSHW_MAC_ST_*                         */
   int32_t  nic_rc;           /**< last nic_open() result (NIC_*)        */
   uint32_t link_up;
   uint32_t speed100;
   uint32_t full_duplex;
   uint32_t link_changes;
   uint32_t guard_why;        /**< OSHW_MAC_GUARD_*                      */
   uint32_t guard_trips;
   uint32_t quiet_rx;         /**< frames seen during the quiet window   */
   uint32_t tx_frames;        /**< frames handed to the EMAC             */
   uint32_t tx_blocked;       /**< oshw_mac_send() refused (state/guard) */
   uint32_t tx_busy_waits;    /**< polls waiting for a free TX slot      */
   uint32_t tx_fail;          /**< nic_send() errors                     */
   uint32_t rx_frames;        /**< EtherCAT frames handed to SOEM        */
   uint32_t service_calls;
   uint32_t dma_error;        /**< OSHW_MAC_DMA_*                        */
   uint32_t tx_stalls;        /**< consecutive sends without a free slot */
   uint32_t phy_anlpar;       /**< link partner ability (PHY reg 5) after */
                              /**< link-up; recorded only, not checked   */
   /* link-wait diagnostics (oshw_mac_init): PHYSTS seen while waiting */
   uint32_t lw_polls;         /**< PHYSTS reads during the link wait      */
   uint32_t lw_up_reads;      /**< ... of which had PHYSTS.0 (link) set   */
   uint32_t lw_physts_first;
   uint32_t lw_physts_last;
   uint32_t lw_physts_or;
   uint32_t lw_physts_and;
   uint32_t lw_bmcr_last;     /**< BMCR / BMSR at the end of the wait     */
   uint32_t lw_bmsr_last;
} oshw_mac_emac_status_t;

extern volatile oshw_mac_emac_status_t g_oshw_mac_emac;

/** Low-rate housekeeping (link status via MDIO, TX reaping, missed-frame
 *  counters). Several MDIO accesses of ~64 us each: call it from the slack
 *  of the cycle, e.g. every 100 ms, never inside a time-critical section.
 *  Returns 1 if the link state changed. */
int oshw_mac_emac_service(void);

#ifdef __cplusplus
}
#endif

#endif
