/* port_rtkshim: stand-in for rt-kernel <kern/kern.h>, only what SOEM's
 * oshw/rtk/{nicdrv.c,nicdrv.h,oshw.h} use. RESEARCH PROBE. */
#ifndef ECSHIM_KERN_H
#define ECSHIM_KERN_H
#include <stdint.h>
#include <stddef.h>
#include "lwip/inet.h"
typedef struct ecshim_mtx mtx_t;          /* opaque */
mtx_t *mtx_create(void);
void mtx_destroy(mtx_t *m);
void mtx_lock(mtx_t *m);                  /* bare metal: mask the cyclic IRQ (nesting) */
void mtx_unlock(mtx_t *m);
void ecshim_assert_fail(const char *file, int line);
#define ASSERT(x) do { if (!(x)) ecshim_assert_fail(__FILE__, __LINE__); } while (0)
/* only reached when sockhandle >= 0, which never happens in this port */
#define close(fd) ((void)(fd))
#endif
