/*
 * 02_soem_probe / port_bm : nicdrv.h for a single-NIC, polled, bare-metal
 * SOEM v2.0.1 port. RESEARCH PROBE ONLY.
 *
 * Layout constraints imposed by the SOEM core (it accesses these members
 * directly, see src/ec_base.c:86,112,139,164..528 and src/ec_main.c:271-279,
 * 2584-2762): txbuf[], txbuflength[], rxbuf[], txbuf2, txbuflength2, redport.
 * ecx_redportt must exist as a type (ecx_init_redundant() prototype).
 *
 * Derived from SOEM oshw/rtk/nicdrv.h (GPLv3 / commercial dual licence).
 */
#ifndef _nicdrvh_
#define _nicdrvh_

#ifdef __cplusplus
extern "C" {
#endif

/** Redundant port: kept only so the core compiles; not supported here. */
typedef struct
{
   int unused;
} ecx_redportt;

typedef struct
{
   /** rx buffers (EtherCAT part of the frame, Ethernet header stripped) */
   ec_bufT rxbuf[EC_MAXBUF];
   /** rx buffer state, see ec_bufstate (EC_BUF_EMPTY..EC_BUF_COMPLETE) */
   int rxbufstat[EC_MAXBUF];
   /** temporary receive buffer (one whole Ethernet frame) */
   ec_bufT tempinbuf;
   /** length of the frame in tempinbuf */
   int tempinbufs;
   /** transmit buffers (complete Ethernet frames) */
   ec_bufT txbuf[EC_MAXBUF];
   /** transmit lengths */
   int txbuflength[EC_MAXBUF];
   /** secondary/dummy tx buffer (only written by ecx_init_redundant) */
   ec_bufT txbuf2;
   int txbuflength2;
   /** last used frame index */
   uint8 lastidx;
   /** always NULL here (no redundancy) */
   ecx_redportt *redport;
   /** statistics */
   uint32 rxcnt;
   uint32 rxdrop;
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
int ecx_inframe(ecx_portt *port, uint8 idx, int stacknumber);
int ecx_waitinframe(ecx_portt *port, uint8 idx, int timeout);
int ecx_srconfirm(ecx_portt *port, uint8 idx, int timeout);

#ifdef __cplusplus
}
#endif

#endif
