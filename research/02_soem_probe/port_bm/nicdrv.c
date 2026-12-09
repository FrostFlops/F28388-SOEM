/*
 * 02_soem_probe / port_bm : single-NIC, polled, lock-free nicdrv for SOEM
 * v2.0.1 on bare metal. RESEARCH PROBE ONLY (compiled/linked, never run).
 *
 * Buffer/index state machine (identical to oshw/linux/nicdrv.c and
 * oshw/rtk/nicdrv.c; states from include/soem/ec_type.h:149-162):
 *
 *   EMPTY --ecx_getindex()--> ALLOC --ecx_outframe()--> TX
 *   TX --frame with this index read while waiting for THIS idx--> COMPLETE
 *   TX --frame with this index read while waiting for ANOTHER idx--> RCVD
 *   RCVD --ecx_inframe(idx)--> COMPLETE
 *   any --ecx_setbufstat(EMPTY) by the caller (ec_base.c / ec_main.c)--> EMPTY
 *   TX --send failed--> EMPTY  (linux variant, nicdrv.c:291-294)
 *
 * Derived from SOEM oshw/rtk/nicdrv.c (GPLv3 / commercial dual licence).
 */
#include <string.h>
#include "osal.h"
#include "oshw.h"
#include "ecbm_hal.h"

#ifndef MIN
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif

const uint16 priMAC[3] = EC_PRIMARY_MAC_ARRAY;
const uint16 secMAC[3] = EC_SECONDARY_MAC_ARRAY;

static void ecx_clear_rxbufstat(int *rxbufstat)
{
   int i;
   for (i = 0; i < EC_MAXBUF; i++)
   {
      rxbufstat[i] = EC_BUF_EMPTY;
   }
}

int ecx_setupnic(ecx_portt *port, const char *ifname, int secondary)
{
   int i;
   uint8_t mac[6];
   (void)ifname; /* single EMAC: name ignored */

   if (secondary)
   {
      return 0; /* redundancy not supported in this port */
   }
   port->lastidx = 0;
   port->redport = NULL;
   port->rxcnt = 0;
   port->rxdrop = 0;
   ecx_clear_rxbufstat(&(port->rxbufstat[0]));
   for (i = 0; i < EC_MAXBUF; i++)
   {
      ec_setupheader(&(port->txbuf[i]));
   }
   ec_setupheader(&(port->txbuf2));

   for (i = 0; i < 3; i++)
   {
      mac[2 * i] = (uint8_t)(priMAC[i] >> 8);
      mac[2 * i + 1] = (uint8_t)(priMAC[i] & 0xff);
   }
   return (ecbm_hal_mac_init(mac) == 0) ? 1 : 0;
}

int ecx_closenic(ecx_portt *port)
{
   (void)port;
   ecbm_hal_mac_close();
   return 0;
}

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

uint8 ecx_getindex(ecx_portt *port)
{
   uint8 idx;
   uint8 cnt;

   idx = port->lastidx + 1;
   if (idx >= EC_MAXBUF)
   {
      idx = 0;
   }
   cnt = 0;
   while ((port->rxbufstat[idx] != EC_BUF_EMPTY) && (cnt < EC_MAXBUF))
   {
      idx++;
      cnt++;
      if (idx >= EC_MAXBUF)
      {
         idx = 0;
      }
   }
   /* NOTE (upstream behaviour): if all EC_MAXBUF buffers are busy, a busy
    * index is silently reused. Size EC_MAXBUF >= max frames in flight. */
   port->rxbufstat[idx] = EC_BUF_ALLOC;
   port->lastidx = idx;
   return idx;
}

void ecx_setbufstat(ecx_portt *port, uint8 idx, int bufstat)
{
   port->rxbufstat[idx] = bufstat;
}

int ecx_outframe(ecx_portt *port, uint8 idx, int stacknumber)
{
   int rval;

   if (stacknumber)
   {
      return -1;
   }
   port->rxbufstat[idx] = EC_BUF_TX;
   rval = ecbm_hal_mac_send(port->txbuf[idx], port->txbuflength[idx]);
   if (rval < 0)
   {
      port->rxbufstat[idx] = EC_BUF_EMPTY;
   }
   return rval;
}

int ecx_outframe_red(ecx_portt *port, uint8 idx)
{
   ec_etherheadert *ehp;
   ehp = (ec_etherheadert *)&(port->txbuf[idx]);
   ehp->sa1 = oshw_htons(priMAC[1]);
   return ecx_outframe(port, idx, 0);
}

/* Non-blocking: fetch at most ONE frame from the EMAC into tempinbuf. */
static int ecx_recvpkt(ecx_portt *port)
{
   int bytesrx = ecbm_hal_mac_recv(port->tempinbuf, (int)sizeof(port->tempinbuf));
   port->tempinbufs = bytesrx;
   return (bytesrx > 0);
}

int ecx_inframe(ecx_portt *port, uint8 idx, int stacknumber)
{
   uint16 l;
   int rval;
   uint8 idxf;
   ec_etherheadert *ehp;
   ec_comt *ecp;
   ec_bufT *rxbuf;

   if (stacknumber || (idx >= EC_MAXBUF))
   {
      return EC_NOFRAME;
   }
   rval = EC_NOFRAME;
   rxbuf = &(port->rxbuf[idx]);
   if (port->rxbufstat[idx] == EC_BUF_RCVD)
   {
      /* already received while waiting for another index */
      l = (*rxbuf)[0] + ((uint16)((*rxbuf)[1] & 0x0f) << 8);
      rval = ((*rxbuf)[l] + ((uint16)(*rxbuf)[l + 1] << 8));
      port->rxbufstat[idx] = EC_BUF_COMPLETE;
   }
   else if (ecx_recvpkt(port))
   {
      rval = EC_OTHERFRAME;
      ehp = (ec_etherheadert *)(port->tempinbuf);
      if (ehp->etype == oshw_htons(ETH_P_ECAT))
      {
         port->rxcnt++;
         ecp = (ec_comt *)(&port->tempinbuf[ETH_HEADERSIZE]);
         l = etohs(ecp->elength) & 0x0fff;
         idxf = ecp->index;
         /* upstream drops frames whose WKC offset is out of bounds; this
          * port additionally requires the received frame to be at least as
          * long as the transmitted one (upstream copies txbuflength bytes). */
         if ((l <= EC_BUFSIZE - 2) && (idxf < EC_MAXBUF) &&
             (port->tempinbufs >= port->txbuflength[idxf]))
         {
            if (idxf == idx)
            {
               memcpy(rxbuf, &port->tempinbuf[ETH_HEADERSIZE], port->txbuflength[idx] - ETH_HEADERSIZE);
               rval = ((*rxbuf)[l] + ((uint16)((*rxbuf)[l + 1]) << 8));
               port->rxbufstat[idx] = EC_BUF_COMPLETE;
            }
            else if (port->rxbufstat[idxf] == EC_BUF_TX)
            {
               memcpy(&(port->rxbuf[idxf]), &port->tempinbuf[ETH_HEADERSIZE], port->txbuflength[idxf] - ETH_HEADERSIZE);
               port->rxbufstat[idxf] = EC_BUF_RCVD;
            }
            else
            {
               port->rxdrop++; /* late/unknown index */
            }
         }
         else
         {
            port->rxdrop++;
         }
      }
   }
   return rval;
}

static int ecx_waitinframe_red(ecx_portt *port, uint8 idx, osal_timert *timer)
{
   int wkc;
   do
   {
      wkc = ecx_inframe(port, idx, 0);
   } while ((wkc <= EC_NOFRAME) && (osal_timer_is_expired(timer) == FALSE));
   return wkc;
}

int ecx_waitinframe(ecx_portt *port, uint8 idx, int timeout)
{
   osal_timert timer;
   osal_timer_start(&timer, timeout);
   return ecx_waitinframe_red(port, idx, &timer);
}

int ecx_srconfirm(ecx_portt *port, uint8 idx, int timeout)
{
   int wkc = EC_NOFRAME;
   osal_timert timer;

   osal_timer_start(&timer, timeout);
   do
   {
      osal_timert read_timer;
      ecx_outframe_red(port, idx);
      osal_timer_start(&read_timer, MIN(timeout, EC_TIMEOUTRET));
      wkc = ecx_waitinframe_red(port, idx, &read_timer);
   } while ((wkc <= EC_NOFRAME) && (osal_timer_is_expired(&timer) == FALSE));

   return wkc;
}
