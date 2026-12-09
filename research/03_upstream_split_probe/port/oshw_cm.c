/*
 * SOEM OSHW glue for the F28388D CM. PORT-OWNED file.
 * Implements the oshw_* functions that upstream oshw/rtk/oshw.h declares and
 * that upstream oshw/rtk/nicdrv.c calls (nicdrv.c:95,263,325). The actual
 * EMAC work is delegated to a separate NIC driver (cm_nic_*), which is the
 * only layer that uses C2000Ware driverlib. Research probe only.
 */
#include "oshw.h"

extern int cm_nic_init(const uint8_t *mac);                 /* NIC driver */
extern int cm_nic_send(const void *frame, size_t len);      /* NIC driver */
extern int cm_nic_recv(void *buf, size_t buflen);           /* NIC driver, >0 = bytes, 0 = none */

mtx_t cm_shim_dummy_mtx;   /* backing object for the kern/kern.h shim */

int oshw_mac_init(const uint8_t *mac_address) { return cm_nic_init(mac_address); }
int oshw_mac_send(const void *payload, size_t tot_len) { return cm_nic_send(payload, tot_len); }
int oshw_mac_recv(void *buffer, size_t buffer_length) { return cm_nic_recv(buffer, buffer_length); }
uint16 oshw_htons(uint16 host) { return (uint16)((host << 8) | (host >> 8)); }   /* CM is little endian */
uint16 oshw_ntohs(uint16 network) { return (uint16)((network << 8) | (network >> 8)); }
ec_adaptert *oshw_find_adapters(void) { return NULL; }
void oshw_free_adapters(ec_adaptert *adapter) { (void)adapter; }
