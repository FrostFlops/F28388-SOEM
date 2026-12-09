/* 02_soem_probe link probe: stand-in for the board layer (no hardware access).
 * Only exists so armlnk can resolve symbols and report SOEM's own footprint. */
#include <stdint.h>
#include <string.h>
#include "ecbm_hal.h"

static volatile uint64_t fake_us;
static volatile uint8_t sink[1518];

uint64_t ecbm_hal_time_us(void) { return fake_us++; }
void ecbm_hal_idle(void) { }
int ecbm_hal_mac_init(const uint8_t mac[6]) { (void)mac; return 0; }
void ecbm_hal_mac_close(void) { }
int ecbm_hal_mac_send(const void *frame, int len)
{
   if (len > (int)sizeof(sink)) return -1;
   memcpy((void *)sink, frame, (size_t)len);
   return len;
}
int ecbm_hal_mac_recv(void *buf, int maxlen) { (void)buf; (void)maxlen; return 0; }
