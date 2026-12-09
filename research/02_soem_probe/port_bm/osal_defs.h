/*
 * 02_soem_probe / port_bm : bare-metal, single-threaded OSAL definitions for
 * SOEM v2.0.1 on the F28388D CM core (Cortex-M4, TI armcl 20.2.7).
 *
 * RESEARCH PROBE ONLY: used to compile + link SOEM with armcl/armlnk and to
 * measure footprint/stack. It has never run on hardware.
 *
 * Derived from SOEM osal/rtk/osal_defs.h (dual-licensed GPLv3 / commercial,
 * see third_party/SOEM/LICENSE.md).
 */
#ifndef _osal_defs_
#define _osal_defs_

#ifdef __cplusplus
extern "C" {
#endif

/* osal.h includes this file BEFORE <stdint.h>, so pull it in here. */
#include <stdint.h>
#include <stddef.h>

#ifdef EC_DEBUG
#include <stdio.h>
#define EC_PRINT printf
#else
#define EC_PRINT(...) \
   do                 \
   {                  \
   } while (0)
#endif

/* armcl (relaxed/GCC-extension mode, the default) accepts the GNU packed
 * attribute; verified by compiling the core (see probe2.sh). */
#ifndef OSAL_PACKED
#define OSAL_PACKED_BEGIN
#define OSAL_PACKED __attribute__((__packed__))
#define OSAL_PACKED_END
#endif

/* ec_timet must provide members tv_sec / tv_nsec: they are used by name in
 * osal.h macros, src/ec_dc.c:270-271, src/ec_print.c:312 and the samples.
 * TI ARM 20.2.7 has no <sys/time.h>; its struct timespec uses an UNSIGNED
 * 32-bit time_t unless __TI_TIME_USES_64 is defined, so use our own signed
 * type instead (osal_timespecsub() may produce negative intermediates). */
typedef struct
{
   int32_t tv_sec;
   int32_t tv_nsec;
} ecbm_timespec_t;
#define ec_timet            ecbm_timespec_t

/* No threads: thread handles are dummies, osal_thread_create*() fail. */
#define OSAL_THREAD_HANDLE  void *
#define OSAL_THREAD_FUNC    void
#define OSAL_THREAD_FUNC_RT void

/* The core only stores/passes osal_mutext pointers (src/ec_main.c:358,380),
 * it never dereferences them. */
#define osal_mutext         uint8_t

#ifdef __cplusplus
}
#endif

#endif
