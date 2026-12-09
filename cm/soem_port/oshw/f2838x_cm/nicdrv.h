/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * Headerfile for nicdrv.c (port f2838x_cm).
 *
 * Same types and functions as oshw/linux/nicdrv.h of SOEM v2.0.1; the
 * socket handles are gone and the three locks are OSAL mutexes
 * (osal_mutex_create()), so this file depends on nothing but SOEM.
 * Included by soem/soem.h after ec_type.h (ec_bufT, EC_MAXBUF are known).
 */

#ifndef _nicdrvh_
#define _nicdrvh_

#ifdef __cplusplus
extern "C" {
#endif

/** Port option: accept a returned frame for an index only if it answers
 * the request in that index's transmit buffer (EtherCAT length, first
 * datagram's command, ADO and length; nicdrv.c ecx_rx_matches()).
 * 1 (default) = on; 0 = index-only matching as upstream. */
#ifndef OSHW_F2838X_CM_RX_MATCH
#define OSHW_F2838X_CM_RX_MATCH 1
#endif

/** pointer structure to Tx and Rx stacks */
typedef struct
{
   /** tx buffer */
   ec_bufT (*txbuf)[EC_MAXBUF];
   /** tx buffer lengths */
   int (*txbuflength)[EC_MAXBUF];
   /** temporary receive buffer */
   ec_bufT *tempbuf;
   /** rx buffers */
   ec_bufT (*rxbuf)[EC_MAXBUF];
   /** rx buffer status fields */
   int (*rxbufstat)[EC_MAXBUF];
   /** received MAC source address (middle word) */
   int (*rxsa)[EC_MAXBUF];
   /** number of received frames */
   uint64 rxcnt;
} ec_stackT;

/** pointer structure to buffers for redundant port.
 * The F2838x CM has one EMAC: ecx_setupnic(..., secondary = TRUE) fails,
 * so this type only exists because the core's prototypes use it. */
typedef struct
{
   ec_stackT stack;
   /** rx buffers */
   ec_bufT rxbuf[EC_MAXBUF];
   /** rx buffer status */
   int rxbufstat[EC_MAXBUF];
   /** rx MAC source address */
   int rxsa[EC_MAXBUF];
   /** temporary rx buffer */
   ec_bufT tempinbuf;
} ecx_redportt;

/** pointer structure to buffers, vars and mutexes for port instantiation */
typedef struct
{
   ec_stackT stack;
   /** rx buffers */
   ec_bufT rxbuf[EC_MAXBUF];
   /** rx buffer status */
   int rxbufstat[EC_MAXBUF];
   /** rx MAC source address */
   int rxsa[EC_MAXBUF];
   /** temporary rx buffer */
   ec_bufT tempinbuf;
   /** temporary rx buffer status (bytes received by the last read) */
   int tempinbufs;
   /** transmit buffers */
   ec_bufT txbuf[EC_MAXBUF];
   /** transmit buffer lengths */
   int txbuflength[EC_MAXBUF];
   /** temporary tx buffer */
   ec_bufT txbuf2;
   /** temporary tx buffer length */
   int txbuflength2;
   /** last used frame index */
   uint8 lastidx;
   /** current redundancy state */
   int redstate;
   /** pointer to redundancy port and buffers */
   ecx_redportt *redport;
   /** OSAL mutexes (osal_mutex_create()) */
   void *getindex_mutex;
   void *tx_mutex;
   void *rx_mutex;
   /** port statistics (not used by the SOEM core) */
   uint32 tx_errors;  /**< oshw_mac_send() failures      */
   uint32 rx_short;   /**< EtherCAT frames shorter than the request */
   uint32 rx_other;   /**< non-EtherCAT frames            */
   uint32 rx_stale;   /**< EtherCAT frames that do not answer the request
                           of their index (OSHW_F2838X_CM_RX_MATCH)    */
} ecx_portt;

extern const uint16 priMAC[3];
extern const uint16 secMAC[3];

void ec_setupheader(void *p);
int ecx_setupnic(ecx_portt *port, const char *ifname, int secondary);
int ecx_closenic(ecx_portt *port);
void ecx_setbufstat(ecx_portt *port, uint8 idx, int bufstat);
uint8 ecx_getindex(ecx_portt *port);
int ecx_outframe(ecx_portt *port, uint8 idx, int stacknumber);
int ecx_outframe_red(ecx_portt *port, uint8 idx);
int ecx_waitinframe(ecx_portt *port, uint8 idx, int timeout);
int ecx_srconfirm(ecx_portt *port, uint8 idx, int timeout);
/** port extension: replies rejected by the request match (all ports, since
 * start; see OSHW_F2838X_CM_RX_MATCH) */
uint32 ecx_f2838x_cm_rx_stale(void);

#ifdef __cplusplus
}
#endif

#endif
