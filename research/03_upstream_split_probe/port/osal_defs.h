/*
 * SOEM OSAL definitions for the bare-metal F28388D CM (Cortex-M4).
 * PORT-OWNED file (not from upstream). Modelled on upstream osal/rtk/osal_defs.h.
 * Research probe only.
 */
#ifndef _osal_defs_
#define _osal_defs_
#include <stdint.h>
#include <stddef.h>
#ifdef EC_DEBUG
#include <stdio.h>
#define EC_PRINT printf
#else
#define EC_PRINT(...) do { } while (0)
#endif
#ifndef OSAL_PACKED
#define OSAL_PACKED_BEGIN
#define OSAL_PACKED __attribute__((__packed__))
#define OSAL_PACKED_END
#endif
/* TI ARM RTS has no <sys/time.h>; tv_sec/tv_nsec names are used by osal.h
 * macros and by src/ec_dc.c, so provide our own signed struct. */
typedef struct { int32_t tv_sec; int32_t tv_nsec; } cm_timespec_t;
#define ec_timet            cm_timespec_t
#define OSAL_THREAD_HANDLE  void *
#define OSAL_THREAD_FUNC    void
#define OSAL_THREAD_FUNC_RT void
#define osal_mutext         void *
#endif
