/*
 * 02_soem_probe / port_bm : oshw.c for bare-metal SOEM v2.0.1 (RESEARCH PROBE).
 * Cortex-M4 is little-endian: network (big-endian) order needs a byte swap.
 * Derived from SOEM oshw/rtk/oshw.c (GPLv3 / commercial dual licence).
 */
#include "oshw.h"

uint16 oshw_htons(uint16 host)
{
   return (uint16)((host << 8) | (host >> 8));
}

uint16 oshw_ntohs(uint16 network)
{
   return (uint16)((network << 8) | (network >> 8));
}

ec_adaptert *oshw_find_adapters(void)
{
   return NULL; /* single fixed EMAC, nothing to enumerate */
}

void oshw_free_adapters(ec_adaptert *adapter)
{
   (void)adapter;
}
