/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * F2838x CM EMAC glue: implements the port-internal MAC interface
 * (oshw_mac.h) on top of the polled NIC layer nic_cm.c (C2000Ware 26.02
 * driverlib_cm Ethernet driver, unmodified, + DP83822 PHY on the
 * TMDSCNCD28388D controlCARD, connector J4).
 *
 * This is the only file of the port that knows about the EMAC; it does not
 * include any SOEM header. Everything runs in one execution context, except
 * in the cyclic-interrupt build (OSAL_F2838X_CM_LOCK_BASEPRI != 0, see the
 * port's osal_defs.h): there the process-data exchange calls send/recv from
 * a timer interrupt while the rest of SOEM runs in thread mode, so every
 * call into the (non re-entrant) NIC layer that touches the DMA rings or
 * the DMA status is made with that interrupt masked: nic_send(), nic_recv()
 * and nic_service(). The slot wait in oshw_mac_send() and the MDIO accesses
 * of nic_link_update() (~64 us each, registers the interrupt never uses)
 * stay unmasked. The default build compiles exactly the code it did before.
 *
 * Preconditions (done by CPU1 before it boots the CM, see the project's
 * CPU1 companion): ENETCLK running, MII/MDIO pins muxed to the EMAC, PHY
 * out of power-down/reset. Without the PHY's MII clocks nic_open() hangs
 * in the driver's DMA soft reset.
 *
 * All waits here are bounded by iteration counts with DEVICE_DELAY_US()
 * (CPU cycles), not by a clock: they end even if a time base (EMAC PTP
 * time, IPC counter) were not running.
 */

#include <stdint.h>
#include <string.h>
#include "oshw_mac.h"
#include "oshw_mac_f2838x_emac.h"
#include "driverlib_cm.h"
#include "cm.h"          /* DEVICE_DELAY_US */
#include "nic_cm.h"
#include "osal_defs.h"   /* port header (not SOEM): OSAL_F2838X_CM_LOCK_BASEPRI */

#if OSAL_F2838X_CM_LOCK_BASEPRI
#define EMAC_LOCK_DECL uint32_t emac_key;
#define EMAC_LOCK()    (emac_key = osal_f2838x_cm_irq_lock())
#define EMAC_UNLOCK()  osal_f2838x_cm_irq_unlock(emac_key)
#else
#define EMAC_LOCK_DECL
#define EMAC_LOCK()    ((void)0)
#define EMAC_UNLOCK()  ((void)0)
#endif

volatile oshw_mac_emac_status_t g_oshw_mac_emac = {
   OSHW_MAC_EMAC_QUIET_MS,                  /* quiet_ms        */
   OSHW_MAC_EMAC_LINK_MS,                   /* link_timeout_ms */
   0U,                                      /* force_tx        */
   {0x02U, 0x00U, 0x00U, 0x00U, 0x28U, 0x38U}, /* nic_mac: locally administered */
   {0U, 0U},
   OSHW_MAC_ST_CLOSED,
   0
};

static uint32_t emac_nonecat0;   /* g_nic_stats.rx_filtered when TX was armed */

/* Every frame the MAC accepted (promiscuous: every frame on the wire),
 * including those lost because the 8-slot RX ring was full (RBU) or that
 * the MTL/DMA dropped (counters updated by nic_service()). */
static uint32_t emac_rx_total(void)
{
   return g_nic_stats.rx_frames + g_nic_stats.rx_filtered +
          g_nic_stats.rx_err_es + g_nic_stats.rx_err_frag +
          g_nic_stats.rx_runt + g_nic_stats.rx_too_long +
          g_nic_stats.rx_rbu + g_nic_stats.rx_dma_missed +
          g_nic_stats.rx_mtl_missed + g_nic_stats.rx_mtl_ovf;
}

static void emac_link_to_status(const nic_link_t *lk)
{
   g_oshw_mac_emac.link_up = lk->up;
   g_oshw_mac_emac.speed100 = lk->speed100;
   g_oshw_mac_emac.full_duplex = lk->full_duplex;
   g_oshw_mac_emac.link_changes = lk->changes;
}

static int emac_link_ok(void)
{
   return (g_oshw_mac_emac.link_up != 0U) && (g_oshw_mac_emac.speed100 != 0U) &&
          (g_oshw_mac_emac.full_duplex != 0U);
}

static void emac_trip(uint32_t why)
{
   g_oshw_mac_emac.guard_why = why;
   g_oshw_mac_emac.guard_trips++;
   g_oshw_mac_emac.state = OSHW_MAC_ST_GUARD;
}

static void emac_dma_fail(uint32_t why)
{
   if (g_oshw_mac_emac.dma_error == OSHW_MAC_DMA_OK)
   {
      g_oshw_mac_emac.dma_error = why;
   }
   g_oshw_mac_emac.state = OSHW_MAC_ST_DMA_ERROR;
}

/* A DMA fatal bus error stops the channel; nic_cm has no recovery short of
 * a new nic_open(). */
static void emac_check_dma(void)
{
   if ((g_nic_stats.dma_fbe != 0U) &&
       ((g_oshw_mac_emac.state == OSHW_MAC_ST_RUNNING) ||
        (g_oshw_mac_emac.state == OSHW_MAC_ST_GUARD)))
   {
      emac_dma_fail(OSHW_MAC_DMA_FBE);
   }
}

/* Runtime guard: a non-EtherCAT frame means we are not on a dedicated
 * EtherCAT segment (LAN, switch): stop transmitting. */
static void emac_check_guard(void)
{
   if ((g_oshw_mac_emac.force_tx == 0U) &&
       (g_oshw_mac_emac.state == OSHW_MAC_ST_RUNNING) &&
       (g_nic_stats.rx_filtered != emac_nonecat0))
   {
      emac_trip(OSHW_MAC_GUARD_NON_ECAT);
   }
}

int oshw_mac_init(const uint8_t *mac_address)
{
   nic_config_t nc;
   nic_link_t lk;
   uint32_t rx0, i, n;
   uint8_t scratch[64];
   int rc;

   /* mac_address = SOEM's primary *source* address (a route marker, see
    * nicdrv.c); the EMAC's own address only feeds its DA filter, and
    * EtherCAT frames come back as broadcasts. Keep nic_mac. */
   (void)mac_address;

   g_oshw_mac_emac.state = OSHW_MAC_ST_CLOSED;
   g_oshw_mac_emac.guard_why = OSHW_MAC_GUARD_NONE;
   g_oshw_mac_emac.quiet_rx = 0U;
   g_oshw_mac_emac.dma_error = OSHW_MAC_DMA_OK;
   g_oshw_mac_emac.tx_stalls = 0U;

   /* MII, PHY 1, MDIO CR=5 (~1 MHz), 0x88A4 only, ANAR 100FD, promiscuous
    * (so that the quiet window and the guard see every frame on the wire) */
   nic_default_config(&nc);
   nc.mac[0] = g_oshw_mac_emac.nic_mac[0];
   nc.mac[1] = g_oshw_mac_emac.nic_mac[1];
   nc.mac[2] = g_oshw_mac_emac.nic_mac[2];
   nc.mac[3] = g_oshw_mac_emac.nic_mac[3];
   nc.mac[4] = g_oshw_mac_emac.nic_mac[4];
   nc.mac[5] = g_oshw_mac_emac.nic_mac[5];
   rc = nic_open(&nc);
   g_oshw_mac_emac.nic_rc = rc;
   if (rc != NIC_OK)
   {
      g_oshw_mac_emac.state = OSHW_MAC_ST_NIC_ERROR;
      return -1;
   }

   /* link: nic_link_update() also programs FES/DM/CST and re-enables RE/TE;
    * one MDIO poll every ~10 ms */
   n = (g_oshw_mac_emac.link_timeout_ms / 10U) + 1U;
   g_oshw_mac_emac.lw_polls = 0U;
   g_oshw_mac_emac.lw_up_reads = 0U;
   g_oshw_mac_emac.lw_physts_or = 0U;
   g_oshw_mac_emac.lw_physts_and = 0xFFFFU;
   for (i = 0U; i < n; i++)
   {
      (void)nic_link_update(&lk);
      emac_link_to_status(&lk);
      if (i == 0U)
      {
         g_oshw_mac_emac.lw_physts_first = lk.physts;
      }
      g_oshw_mac_emac.lw_polls++;
      g_oshw_mac_emac.lw_physts_last = lk.physts;
      g_oshw_mac_emac.lw_physts_or |= lk.physts;
      g_oshw_mac_emac.lw_physts_and &= lk.physts;
      if ((lk.physts & 0x0001U) != 0U)
      {
         g_oshw_mac_emac.lw_up_reads++;
      }
      if (lk.up != 0U)
      {
         break;
      }
      DEVICE_DELAY_US(10000);
   }
   g_oshw_mac_emac.lw_bmcr_last = nic_phy_read(0x00U);
   (void)nic_phy_read(0x01U);                  /* BMSR link bit is latched-low */
   g_oshw_mac_emac.lw_bmsr_last = nic_phy_read(0x01U);
   if (lk.up == 0U)
   {
      g_oshw_mac_emac.state = OSHW_MAC_ST_NO_LINK;
      return -1;
   }
   if (!emac_link_ok())
   {
      g_oshw_mac_emac.state = OSHW_MAC_ST_BAD_LINK;
      return -1;
   }
   /* diagnostic only (one MDIO read): what the link partner advertises */
   g_oshw_mac_emac.phy_anlpar = nic_phy_read(0x05U);

   /* listen before talk */
   g_oshw_mac_emac.state = OSHW_MAC_ST_QUIET;
   if (g_oshw_mac_emac.force_tx == 0U)
   {
      nic_service();           /* read (and clear) the missed-frame counters */
      rx0 = emac_rx_total();
      n = g_oshw_mac_emac.quiet_ms * 10U;   /* ~100 us per iteration */
      for (i = 0U; i < n; i++)
      {
         (void)nic_recv(scratch, sizeof(scratch)); /* drain, counters only */
         if ((i % 10U) == 0U)
         {
            nic_service();                  /* missed-frame counters, ~1 ms */
         }
         DEVICE_DELAY_US(100);
      }
      nic_service();
      g_oshw_mac_emac.quiet_rx = emac_rx_total() - rx0;
      if (g_oshw_mac_emac.quiet_rx != 0U)
      {
         emac_trip(OSHW_MAC_GUARD_QUIET_RX);
         return -1;
      }
   }

   emac_nonecat0 = g_nic_stats.rx_filtered;
   g_oshw_mac_emac.state = OSHW_MAC_ST_RUNNING;
   return 0;
}

int oshw_mac_send(const void *frame, size_t len)
{
   uint32_t waited = 0U;
   int rc;
   EMAC_LOCK_DECL

   emac_check_dma();
   emac_check_guard();
   if ((g_oshw_mac_emac.state != OSHW_MAC_ST_RUNNING) || !emac_link_ok())
   {
      g_oshw_mac_emac.tx_blocked++;
      return -1;
   }
   for (;;)
   {
      EMAC_LOCK();
      rc = nic_send(frame, (uint32_t)len, 0U, NULL);
      EMAC_UNLOCK();
      if (rc != NIC_ERR_BUSY)
      {
         break;
      }
      /* both TX slots still owned by the DMA: one full frame takes
       * 123 us at 100 Mbit/s, so this ends quickly unless the MAC stalls */
      g_oshw_mac_emac.tx_busy_waits++;
      if (waited >= OSHW_MAC_EMAC_TX_WAIT_US)
      {
         break;
      }
      DEVICE_DELAY_US(1);
      waited++;
   }
   if (rc == NIC_ERR_BUSY)
   {
      /* No slot freed within the wait: the DMA does not complete frames
       * (fatal bus error, no MII TX clock). Give up after a few such sends
       * instead of costing OSHW_MAC_EMAC_TX_WAIT_US on every frame. */
      g_oshw_mac_emac.tx_stalls++;
      if (g_oshw_mac_emac.tx_stalls >= OSHW_MAC_EMAC_TX_STALL_MAX)
      {
         emac_dma_fail(OSHW_MAC_DMA_TX_STALL);
      }
   }
   else if (rc >= 0)
   {
      g_oshw_mac_emac.tx_stalls = 0U;
   }
   if (rc < 0)
   {
      g_oshw_mac_emac.tx_fail++;
      return -1;
   }
   g_oshw_mac_emac.tx_frames++;
   return rc;
}

int oshw_mac_recv(void *buffer, size_t buffer_length)
{
   int rc;
   EMAC_LOCK_DECL

   if ((g_oshw_mac_emac.state != OSHW_MAC_ST_RUNNING) &&
       (g_oshw_mac_emac.state != OSHW_MAC_ST_GUARD))
   {
      return -1;
   }
   EMAC_LOCK();
   rc = nic_recv(buffer, (uint32_t)buffer_length); /* EtherType 0x88A4 only */
   EMAC_UNLOCK();
   emac_check_guard();
   if (rc > 0)
   {
      g_oshw_mac_emac.rx_frames++;
      return rc;
   }
   return (rc == 0) ? 0 : -1;
}

void oshw_mac_close(void)
{
   /* nic_cm has no close: stop handing frames to the EMAC */
   g_oshw_mac_emac.state = OSHW_MAC_ST_CLOSED;
}

int oshw_mac_emac_service(void)
{
   nic_link_t lk;
   int changed;
   EMAC_LOCK_DECL

   if (nic_is_open() == 0)
   {
      return 0;
   }
   g_oshw_mac_emac.service_calls++;
   EMAC_LOCK();
   nic_service();
   EMAC_UNLOCK();
   changed = nic_link_update(&lk);
   if (changed < 0)
   {
      return 0;
   }
   emac_link_to_status(&lk);
   emac_check_dma();
   emac_check_guard();
   return changed;
}
