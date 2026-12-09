/* compile-only stub for footprint measurement (research/03_alt_masters.md) */
#ifndef _osal_defs_
#define _osal_defs_
#include <stdint.h>
#define EC_PRINT(...) do { } while (0)
#ifndef OSAL_PACKED
#define OSAL_PACKED_BEGIN
#define OSAL_PACKED __attribute__((__packed__))
#define OSAL_PACKED_END
#endif
typedef struct { int32_t tv_sec; int32_t tv_nsec; } cm_timespec_t;
#define ec_timet            cm_timespec_t
#define OSAL_THREAD_HANDLE  void *
#define OSAL_THREAD_FUNC    void
#define OSAL_THREAD_FUNC_RT void
#define osal_mutext         void *
#endif
