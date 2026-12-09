/*
 * 02_soem_probe / port_bm : oshw.h for bare-metal SOEM v2.0.1 (RESEARCH PROBE).
 * Derived from SOEM oshw/rtk/oshw.h (GPLv3 / commercial dual licence).
 */
#ifndef _oshw_
#define _oshw_

#ifdef __cplusplus
extern "C" {
#endif

#include "soem/soem.h"
#include "nicdrv.h"

uint16 oshw_htons(uint16 host);
uint16 oshw_ntohs(uint16 network);

ec_adaptert *oshw_find_adapters(void);
void oshw_free_adapters(ec_adaptert *adapter);

#ifdef __cplusplus
}
#endif

#endif
