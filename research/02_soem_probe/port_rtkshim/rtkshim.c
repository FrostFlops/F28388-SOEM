/* port_rtkshim: implementation of the rt-kernel shims + the three driver
 * hooks oshw/rtk/oshw.h:23-25 declares. RESEARCH PROBE (compile/link only).
 * mtx_*: single-context version (no-ops with a nesting counter); a real
 * port with a cyclic ISR would mask that IRQ here (e.g. via BASEPRI). */
#include <string.h>
#include "kern/kern.h"
#include "oshw.h"
#include "ecbm_hal.h"

struct ecshim_mtx { volatile uint32_t depth; };
static struct ecshim_mtx ecshim_mtx_pool[8];
static unsigned ecshim_mtx_used;
volatile const char *ecshim_assert_file;
volatile int ecshim_assert_line;

mtx_t *mtx_create(void)
{
   /* rtk nicdrv.c creates its 3 mutexes twice (lines 91-93 and 125-127) */
   if (ecshim_mtx_used < (sizeof(ecshim_mtx_pool) / sizeof(ecshim_mtx_pool[0])))
      return &ecshim_mtx_pool[ecshim_mtx_used++];
   return &ecshim_mtx_pool[0];
}
void mtx_destroy(mtx_t *m) { (void)m; }
void mtx_lock(mtx_t *m) { m->depth++; }
void mtx_unlock(mtx_t *m) { m->depth--; }
void ecshim_assert_fail(const char *file, int line)
{
   ecshim_assert_file = file;
   ecshim_assert_line = line;
   for (;;) { }
}

int oshw_mac_init(const uint8_t *mac_address)
{
   /* rtk nicdrv passes priMAC (uint16[3], host order) cast to bytes */
   return ecbm_hal_mac_init(mac_address);
}
int oshw_mac_send(const void *payload, size_t tot_len)
{
   return ecbm_hal_mac_send(payload, (int)tot_len);
}
int oshw_mac_recv(void *buffer, size_t buffer_length)
{
   return ecbm_hal_mac_recv(buffer, (int)buffer_length);
}
