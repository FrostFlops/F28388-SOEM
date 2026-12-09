/*
 * Compatibility shim: lets the UNMODIFIED upstream SOEM files
 *   oshw/rtk/nicdrv.c, oshw/rtk/nicdrv.h, oshw/rtk/oshw.h
 * compile on the bare-metal F28388D CM. They only need rt-kernel's mutex API
 * (mtx_t / mtx_create / mtx_lock / mtx_unlock, see nicdrv.c:91-93,125-127,
 * 197,223,286,300,378,435). Bare metal, single execution context => no-ops.
 * If SOEM calls are ever made from an ISR and from main() concurrently, replace
 * these with PRIMASK save/restore critical sections.
 * It also uses three other rt-kernel/lwIP names:
 *   close()  nicdrv.c:161,165  only if sockhandle >= 0; rtk never opens one (-1)
 *   ASSERT() nicdrv.c:297      only in the redundancy path (CM has 1 EMAC)
 *   ntohs()  nicdrv.c:413,425  map to the port's oshw_ntohs()
 * Research probe only (03_alt_masters.md section "upstream split").
 */
#ifndef CM_SHIM_KERN_H
#define CM_SHIM_KERN_H
typedef struct { int unused; } mtx_t;
extern mtx_t cm_shim_dummy_mtx;
#define mtx_create()   (&cm_shim_dummy_mtx)
#define mtx_destroy(m) ((void)(m))
#define mtx_lock(m)    ((void)(m))
#define mtx_unlock(m)  ((void)(m))
/* defined after the mutex block so the include guard stays simple */
#define close(fd)  ((void)(fd))
#define ASSERT(x)  do { if (!(x)) { for (;;) { } } } while (0)  /* trap */
#define ntohs(x)   oshw_ntohs(x)
#endif
