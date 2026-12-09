/*
 * 02_soem_probe: minimal bare-metal osal_defs.h used ONLY to test-compile the
 * SOEM v2.0.1 core with TI armcl 20.2.7 and to measure struct sizes.
 * It is NOT the real port (no code here runs anywhere).
 */
#ifndef _osal_defs_
#define _osal_defs_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#ifdef EC_DEBUG
#include <stdio.h>
#define EC_PRINT printf
#else
#define EC_PRINT(...) \
   do                 \
   {                  \
   } while (0)
#endif

#ifndef OSAL_PACKED
#define OSAL_PACKED_BEGIN
#define OSAL_PACKED __attribute__((__packed__))
#define OSAL_PACKED_END
#endif

/* ec_timet must have tv_sec / tv_nsec members: osal.h macros, ec_dc.c:270-271,
 * ec_print.c:312 and the samples access them by name. Signed 32-bit seconds. */
typedef struct
{
   int32_t tv_sec;
   int32_t tv_nsec;
} osal_bm_timespec_t;
#define ec_timet            osal_bm_timespec_t

#define OSAL_THREAD_HANDLE  void *
#define OSAL_THREAD_FUNC    void
#define OSAL_THREAD_FUNC_RT void

/* single-threaded: dummy mutex object */
#define osal_mutext         uint32_t

#ifdef __cplusplus
}
#endif

#endif
