/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * EtherCAT raw frame driver for the f2838x_cm port (one MAC, polled).
 *
 * Derived from oshw/linux/nicdrv.c of SOEM v2.0.1 (49fc34923b97): same
 * buffer / index state machine, same functions, same order of operations.
 * Differences, all at the boundary to the hardware:
 *  - the socket calls are replaced by the four functions of oshw_mac.h
 *    (copying, non-blocking; same model as the BSP hooks of oshw/rtk);
 *  - pthread mutexes are replaced by OSAL mutexes (osal_mutex_*());
 *  - ppoll() is gone: ecx_waitinframe_red() polls the MAC until the frame
 *    is there or the timer expires;
 *  - redundant mode is not supported (one EMAC): ecx_setupnic() with
 *    secondary != 0 returns 0;
 *  - hardening: a returned EtherCAT frame is only accepted if it is at
 *    least as long as the request (the copy below uses the request length,
 *    as upstream does; a short frame would otherwise leave stale bytes).
 *    EtherCAT slaves never shorten a frame, so valid frames are unaffected.
 *  - hardening (port option OSHW_F2838X_CM_RX_MATCH, default 1): a returned
 *    frame is only accepted for an index if it answers the request that
 *    is in that index's transmit buffer: same EtherCAT length, and its
 *    first datagram has the same command, ADO and length (ecx_rx_matches()
 *    below). Upstream pairs replies with requests by the 8-bit index only
 *    (oshw/linux/nicdrv.c:435), so a reply that comes back after its
 *    request timed out is taken by the next request that reuses the index
 *    (EC_MAXBUF = 4): seen on the host after a simulator freeze, where an
 *    old LRW reply was read as the AL status of every slave and check_state
 *    reconfigured slaves that were in OP. Slaves never change these
 *    fields (ADP is not compared: APxx / BRD / BWR increment it), so valid
 *    replies are unaffected. Not caught: an old reply of the same kind (an
 *    old LRW for a new LRW of the same group, an old AL status read for a
 *    new one) - it carries old but real data. Rejected frames are counted
 *    in port->rx_stale / ecx_f2838x_cm_rx_stale().
 *
 * Low level interface functions to send and receive EtherCAT packets.
 * EtherCAT has the property that packets are only send by the master,
 * and the send packets always return in the receive buffer.
 * There can be multiple packets "on the wire" before they return.
 * To combine the received packets with the original send packets a buffer
 * system is installed. The identifier is put in the index item of the
 * EtherCAT header. The index is stored and compared when a frame is received.
 * If there is a match the packet can be combined with the transmit packet
 * and returned to the higher level function.
 */

#include <string.h>

#include "oshw.h"
#include "osal.h"
#include "oshw_mac.h"

/** Redundancy modes */
enum
{
   /** No redundancy, single NIC mode */
   ECT_RED_NONE,
   /** Double redundant NIC connection */
   ECT_RED_DOUBLE
};

/** Primary source MAC address used for EtherCAT.
 * This address is not the MAC address used from the NIC.
 * EtherCAT does not care about MAC addressing, but it is used here to
 * differentiate the route the packet traverses through the EtherCAT
 * segment. This is needed to find out the packet flow in redundant
 * configurations. */
const uint16 priMAC[3] = EC_PRIMARY_MAC_ARRAY;
/** Secondary source MAC address used for EtherCAT. */
const uint16 secMAC[3] = EC_SECONDARY_MAC_ARRAY;

/** replies rejected by ecx_rx_matches(), all ports, since start */
static uint32 s_rx_stale_total;

uint32 ecx_f2838x_cm_rx_stale(void)
{
   return s_rx_stale_total;
}

/** 1 if the EtherCAT frame in the temporary receive buffer answers the
 * request in the transmit buffer of index idx (see the file header).
 * Offsets from the start of the EtherCAT header: 0-1 EtherCAT header
 * (length in bits 0-11), first datagram: 2 command, 3 index, 4-5 ADP,
 * 6-7 ADO, 8-9 length (bits 0-10) / circulating (bit 14) / more (bit 15).
 * The circulating bit may be set by a slave on the way, so it and the
 * reserved bits 11-13 are not compared. */
static int ecx_rx_matches(const ec_stackT *stack, uint8 idx)
{
#if OSHW_F2838X_CM_RX_MATCH
   const uint8 *rx = &(*stack->tempbuf)[ETH_HEADERSIZE];
   const uint8 *tx = &(*stack->txbuf)[idx][ETH_HEADERSIZE];

   if ((rx[0] != tx[0]) || (((rx[1] ^ tx[1]) & 0x0FU) != 0U))
   {
      return 0;                               /* EtherCAT length */
   }
   if ((rx[2] != tx[2]) || (rx[6] != tx[6]) || (rx[7] != tx[7]))
   {
      return 0;                               /* command, ADO */
   }
   if ((rx[8] != tx[8]) || (((rx[9] ^ tx[9]) & 0x87U) != 0U))
   {
      return 0;                               /* datagram length, more */
   }
   return 1;
#else
   (void)stack;
   (void)idx;
   return 1;
#endif
}

static void ecx_count_stale(ecx_portt *port)
{
   port->rx_stale++;
   s_rx_stale_total++;
}

static void ecx_clear_rxbufstat(int *rxbufstat)
{
   int i;
   for (i = 0; i < EC_MAXBUF; i++)
   {
      rxbufstat[i] = EC_BUF_EMPTY;
   }
}

/** Basic setup to connect NIC to the MAC driver.
 * @param[in] port        = port context struct
 * @param[in] ifname      = Name of NIC device (not used: there is one EMAC)
 * @param[in] secondary   = if >0 then use secondary stack instead of primary
 * @return >0 if succeeded
 */
int ecx_setupnic(ecx_portt *port, const char *ifname, int secondary)
{
   int i;
   uint8_t mac[6];

   (void)ifname;
   if (secondary)
   {
      /* one EMAC only: no redundant mode on this port */
      return 0;
   }

   port->getindex_mutex = osal_mutex_create();
   port->tx_mutex = osal_mutex_create();
   port->rx_mutex = osal_mutex_create();
   port->lastidx = 0;
   port->redstate = ECT_RED_NONE;
   port->stack.txbuf = &(port->txbuf);
   port->stack.txbuflength = &(port->txbuflength);
   port->stack.tempbuf = &(port->tempinbuf);
   port->stack.rxbuf = &(port->rxbuf);
   port->stack.rxbufstat = &(port->rxbufstat);
   port->stack.rxsa = &(port->rxsa);
   port->stack.rxcnt = 0;
   port->tempinbufs = 0;
   port->tx_errors = 0;
   port->rx_short = 0;
   port->rx_other = 0;
   port->rx_stale = 0;
   ecx_clear_rxbufstat(&(port->rxbufstat[0]));

   /* primary source MAC as bytes, in wire order */
   for (i = 0; i < 3; i++)
   {
      mac[2 * i] = (uint8_t)(priMAC[i] >> 8);
      mac[(2 * i) + 1] = (uint8_t)(priMAC[i] & 0xffU);
   }
   if (oshw_mac_init(mac) != 0)
   {
      return 0;
   }

   /* setup ethernet headers in tx buffers so we don't have to repeat it */
   for (i = 0; i < EC_MAXBUF; i++)
   {
      ec_setupheader(&(port->txbuf[i]));
      port->rxbufstat[i] = EC_BUF_EMPTY;
   }
   ec_setupheader(&(port->txbuf2));

   return 1;
}

/** Close the MAC
 * @param[in] port        = port context struct
 * @return 0
 */
int ecx_closenic(ecx_portt *port)
{
   oshw_mac_close();
   osal_mutex_destroy(port->getindex_mutex);
   osal_mutex_destroy(port->tx_mutex);
   osal_mutex_destroy(port->rx_mutex);
   port->getindex_mutex = NULL;
   port->tx_mutex = NULL;
   port->rx_mutex = NULL;

   return 0;
}

/** Fill buffer with ethernet header structure.
 * Destination MAC is always broadcast.
 * Ethertype is always ETH_P_ECAT.
 * @param[out] p = buffer
 */
void ec_setupheader(void *p)
{
   ec_etherheadert *bp;
   bp = p;
   bp->da0 = oshw_htons(0xffff);
   bp->da1 = oshw_htons(0xffff);
   bp->da2 = oshw_htons(0xffff);
   bp->sa0 = oshw_htons(priMAC[0]);
   bp->sa1 = oshw_htons(priMAC[1]);
   bp->sa2 = oshw_htons(priMAC[2]);
   bp->etype = oshw_htons(ETH_P_ECAT);
}

/** Get new frame identifier index and allocate corresponding rx buffer.
 * @param[in] port        = port context struct
 * @return new index.
 */
uint8 ecx_getindex(ecx_portt *port)
{
   uint8 idx;
   uint8 cnt;

   osal_mutex_lock(port->getindex_mutex);

   idx = port->lastidx + 1;
   /* index can't be larger than buffer array */
   if (idx >= EC_MAXBUF)
   {
      idx = 0;
   }
   cnt = 0;
   /* try to find unused index */
   while ((port->rxbufstat[idx] != EC_BUF_EMPTY) && (cnt < EC_MAXBUF))
   {
      idx++;
      cnt++;
      if (idx >= EC_MAXBUF)
      {
         idx = 0;
      }
   }
   port->rxbufstat[idx] = EC_BUF_ALLOC;
   if (port->redstate != ECT_RED_NONE)
      port->redport->rxbufstat[idx] = EC_BUF_ALLOC;
   port->lastidx = idx;

   osal_mutex_unlock(port->getindex_mutex);

   return idx;
}

/** Set rx buffer status.
 * @param[in] port        = port context struct
 * @param[in] idx      = index in buffer array
 * @param[in] bufstat  = status to set
 */
void ecx_setbufstat(ecx_portt *port, uint8 idx, int bufstat)
{
   port->rxbufstat[idx] = bufstat;
   if (port->redstate != ECT_RED_NONE)
      port->redport->rxbufstat[idx] = bufstat;
}

/** Transmit buffer over the MAC (non blocking).
 * @param[in] port        = port context struct
 * @param[in] idx         = index in tx buffer array
 * @param[in] stacknumber  = 0=Primary 1=Secondary stack
 * @return >0 on success, -1 on error
 */
int ecx_outframe(ecx_portt *port, uint8 idx, int stacknumber)
{
   int lp, rval;
   ec_stackT *stack;

   if (!stacknumber)
   {
      stack = &(port->stack);
   }
   else
   {
      stack = &(port->redport->stack);
   }
   lp = (*stack->txbuflength)[idx];
   (*stack->rxbufstat)[idx] = EC_BUF_TX;
   rval = oshw_mac_send((*stack->txbuf)[idx], (size_t)lp);
   if (rval < 0)
   {
      (*stack->rxbufstat)[idx] = EC_BUF_EMPTY;
      port->tx_errors++;
      rval = -1;
   }

   return rval;
}

/** Transmit buffer over the MAC (non blocking).
 * @param[in] port        = port context struct
 * @param[in] idx = index in tx buffer array
 * @return >0 on success, -1 on error
 */
int ecx_outframe_red(ecx_portt *port, uint8 idx)
{
   ec_etherheadert *ehp;
   int rval;

   ehp = (ec_etherheadert *)&(port->txbuf[idx]);
   /* rewrite MAC source address 1 to primary */
   ehp->sa1 = oshw_htons(priMAC[1]);
   /* transmit over primary MAC */
   rval = ecx_outframe(port, idx, 0);
   /* no secondary MAC on this port: redstate is always ECT_RED_NONE */

   return rval;
}

/** Non blocking read of the MAC. Put frame in temporary buffer.
 * @param[in] port        = port context struct
 * @param[in] stacknumber = 0=primary 1=secondary stack
 * @return >0 if frame is available and read
 */
static int ecx_recvpkt(ecx_portt *port, int stacknumber)
{
   int lp, bytesrx;
   ec_stackT *stack;

   if (!stacknumber)
   {
      stack = &(port->stack);
   }
   else
   {
      stack = &(port->redport->stack);
   }
   lp = sizeof(port->tempinbuf);
   bytesrx = oshw_mac_recv((*stack->tempbuf), (size_t)lp);
   port->tempinbufs = bytesrx;

   return (bytesrx > 0);
}

/** Non blocking receive frame function. Uses RX buffer and index to combine
 * read frame with transmitted frame. To compensate for received frames that
 * are out-of-order all frames are stored in their respective indexed buffer.
 * If a frame was placed in the buffer previously, the function retrieves it
 * from that buffer index without calling ec_recvpkt. If the requested index
 * is not already in the buffer it calls ec_recvpkt to fetch it. There are
 * three options now, 1 no frame read, so exit. 2 frame read but other
 * than requested index, store in buffer and exit. 3 frame read with matching
 * index, store in buffer, set completed flag in buffer status and exit.
 *
 * @param[in] port        = port context struct
 * @param[in] idx         = requested index of frame
 * @param[in] stacknumber = 0=primary 1=secondary stack
 * @return Workcounter if a frame is found with corresponding index, otherwise
 * EC_NOFRAME or EC_OTHERFRAME.
 */
int ecx_inframe(ecx_portt *port, uint8 idx, int stacknumber)
{
   uint16 l;
   int rval;
   uint8 idxf;
   ec_etherheadert *ehp;
   ec_comt *ecp;
   ec_stackT *stack;
   ec_bufT *rxbuf;

   if (!stacknumber)
   {
      stack = &(port->stack);
   }
   else
   {
      stack = &(port->redport->stack);
   }
   rval = EC_NOFRAME;
   rxbuf = &(*stack->rxbuf)[idx];
   /* check if requested index is already in buffer ? */
   if ((idx < EC_MAXBUF) && ((*stack->rxbufstat)[idx] == EC_BUF_RCVD))
   {
      l = (*rxbuf)[0] + ((uint16)((*rxbuf)[1] & 0x0f) << 8);
      /* return WKC - offset was bounds-checked on buffer insertion */
      rval = ((*rxbuf)[l] + ((uint16)(*rxbuf)[l + 1] << 8));
      /* mark as completed */
      (*stack->rxbufstat)[idx] = EC_BUF_COMPLETE;
   }
   else
   {
      osal_mutex_lock(port->rx_mutex);
      /* check again if requested index is already in buffer ?
       * other task might have reveived it befor we grabbed mutex */
      if ((idx < EC_MAXBUF) && ((*stack->rxbufstat)[idx] == EC_BUF_RCVD))
      {
         l = (*rxbuf)[0] + ((uint16)((*rxbuf)[1] & 0x0f) << 8);
         /* return WKC - offset was bounds-checked on buffer insertion */
         rval = ((*rxbuf)[l] + ((uint16)(*rxbuf)[l + 1] << 8));
         /* mark as completed */
         (*stack->rxbufstat)[idx] = EC_BUF_COMPLETE;
      }
      /* non blocking call to retrieve frame from the MAC */
      else if (ecx_recvpkt(port, stacknumber))
      {
         rval = EC_OTHERFRAME;
         ehp = (ec_etherheadert *)(stack->tempbuf);
         /* check if it is an EtherCAT frame */
         if (ehp->etype == oshw_htons(ETH_P_ECAT))
         {
            stack->rxcnt++;
            ecp = (ec_comt *)(&(*stack->tempbuf)[ETH_HEADERSIZE]);
            l = etohs(ecp->elength) & 0x0fff;
            if (l <= EC_BUFSIZE - 2) /* Drop packet if wkc offset is outside bounds */
            {
               idxf = ecp->index;
               /* found index equals requested index ? */
               if (idxf == idx)
               {
                  if (port->tempinbufs < (*stack->txbuflength)[idx])
                  {
                     /* shorter than the request: not a valid answer */
                     port->rx_short++;
                  }
                  else if (!ecx_rx_matches(stack, idx))
                  {
                     /* answers another request that used this index */
                     ecx_count_stale(port);
                  }
                  else
                  {
                     /* yes, put it in the buffer array (strip ethernet header) */
                     memcpy(rxbuf, &(*stack->tempbuf)[ETH_HEADERSIZE], (*stack->txbuflength)[idx] - ETH_HEADERSIZE);
                     /* return WKC */
                     rval = ((*rxbuf)[l] + ((uint16)((*rxbuf)[l + 1]) << 8));
                     /* mark as completed */
                     (*stack->rxbufstat)[idx] = EC_BUF_COMPLETE;
                     /* store MAC source word 1 for redundant routing info */
                     (*stack->rxsa)[idx] = oshw_ntohs(ehp->sa1);
                  }
               }
               else
               {
                  /* check if index exist and someone is waiting for it */
                  if (idxf < EC_MAXBUF && (*stack->rxbufstat)[idxf] == EC_BUF_TX)
                  {
                     if (port->tempinbufs < (*stack->txbuflength)[idxf])
                     {
                        port->rx_short++;
                     }
                     else if (!ecx_rx_matches(stack, idxf))
                     {
                        ecx_count_stale(port);
                     }
                     else
                     {
                        rxbuf = &(*stack->rxbuf)[idxf];
                        /* put it in the buffer array (strip ethernet header) */
                        memcpy(rxbuf, &(*stack->tempbuf)[ETH_HEADERSIZE], (*stack->txbuflength)[idxf] - ETH_HEADERSIZE);
                        /* mark as received */
                        (*stack->rxbufstat)[idxf] = EC_BUF_RCVD;
                        (*stack->rxsa)[idxf] = oshw_ntohs(ehp->sa1);
                     }
                  }
                  else
                  {
                     /* strange things happened */
                  }
               }
            }
         }
         else
         {
            port->rx_other++;
         }
      }
      osal_mutex_unlock(port->rx_mutex);
   }

   /* WKC if matching frame found */
   return rval;
}

/** Blocking receive frame function. Polls the MAC until the frame with the
 * requested index is in, or the timer expires. (Upstream's redundant-mode
 * decision tree is not needed: this port has one MAC.)
 *
 * @param[in] port        = port context struct
 * @param[in] idx = requested index of frame
 * @param[in] timer = absolute timeout time
 * @return Workcounter if a frame is found with corresponding index, otherwise
 * EC_NOFRAME.
 */
static int ecx_waitinframe_red(ecx_portt *port, uint8 idx, osal_timert *timer)
{
   int wkc = EC_NOFRAME;

   do
   {
      wkc = ecx_inframe(port, idx, 0);
      /* wait for the frame to arrive or timeout */
   } while ((wkc <= EC_NOFRAME) && !osal_timer_is_expired(timer));

   /* return WKC or EC_NOFRAME (or EC_OTHERFRAME, as upstream) */
   return wkc;
}

/** Blocking receive frame function. Calls ec_waitinframe_red().
 * @param[in] port        = port context struct
 * @param[in] idx       = requested index of frame
 * @param[in] timeout   = timeout in us
 * @return Workcounter if a frame is found with corresponding index, otherwise
 * EC_NOFRAME.
 */
int ecx_waitinframe(ecx_portt *port, uint8 idx, int timeout)
{
   int wkc;
   osal_timert timer;

   osal_timer_start(&timer, timeout);
   wkc = ecx_waitinframe_red(port, idx, &timer);

   return wkc;
}

/** Blocking send and receive frame function. Used for non processdata frames.
 * A datagram is build into a frame and transmitted via this function. It waits
 * for an answer and returns the workcounter. The function retries if time is
 * left and the result is WKC=0 or no frame received.
 *
 * The function calls ec_outframe_red() and ec_waitinframe_red().
 *
 * @param[in] port        = port context struct
 * @param[in] idx      = index of frame
 * @param[in] timeout  = timeout in us
 * @return Workcounter or EC_NOFRAME
 */
int ecx_srconfirm(ecx_portt *port, uint8 idx, int timeout)
{
   int wkc = EC_NOFRAME;
   osal_timert timer1, timer2;

   osal_timer_start(&timer1, timeout);
   do
   {
      /* tx frame on primary */
      ecx_outframe_red(port, idx);
      if (timeout < EC_TIMEOUTRET)
      {
         osal_timer_start(&timer2, timeout);
      }
      else
      {
         /* normally use partial timeout for rx */
         osal_timer_start(&timer2, EC_TIMEOUTRET);
      }
      /* get frame from primary */
      wkc = ecx_waitinframe_red(port, idx, &timer2);
      /* wait for answer with WKC>=0 or otherwise retry until timeout */
   } while ((wkc <= EC_NOFRAME) && !osal_timer_is_expired(&timer1));

   return wkc;
}
