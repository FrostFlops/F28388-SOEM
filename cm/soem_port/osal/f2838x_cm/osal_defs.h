/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * OSAL definitions for the TI F2838x CM core (Cortex-M4F used without FPU,
 * bare metal, single execution context, TI Arm compiler armcl / tiarmclang).
 *
 * Port "f2838x_cm" of SOEM v2 (written against v2.0.1, 49fc34923b97).
 * Layout and contract mirror osal/linux/osal_defs.h: the core needs
 * ec_timet (members tv_sec / tv_nsec), OSAL_PACKED*, EC_PRINT,
 * OSAL_THREAD_* and osal_mutext.
 *
 * Time base: the 64-bit IPC free-running counter of the F2838x (clocked by
 * SYSCLK, shared by CPU1/CPU2/CM), read through C2000Ware driverlib_cm.
 * See osal.c.
 */

#ifndef _osal_defs_
#define _osal_defs_

#ifdef __cplusplus
extern "C" {
#endif

/* osal.h includes this file BEFORE <stdint.h> (osal/osal.h:14-16) */
#include <stdint.h>
#include <stddef.h>

/* Debug output. EC_DEBUG is the upstream CMake option (passed as a compile
 * definition, CMakeLists.txt "target_compile_definitions ... EC_DEBUG").
 * There is no stdout on the CM: the application provides the sink. */
#ifdef EC_DEBUG
void osal_f2838x_cm_debug_printf(const char *fmt, ...);
#define EC_PRINT osal_f2838x_cm_debug_printf
#else
#define EC_PRINT(...) \
   do                 \
   {                  \
   } while (0)
#endif

/* TI armcl (relaxed/GCC-extension mode, the default) and tiarmclang both
 * accept the GCC attribute in the position SOEM uses it
 * ("typedef struct OSAL_PACKED { ... }"). The resulting sizes are checked
 * at compile time in oshw.c. */
#ifndef OSAL_PACKED
#define OSAL_PACKED_BEGIN
#define OSAL_PACKED __attribute__((__packed__))
#define OSAL_PACKED_END
#endif

/* The TI Arm run-time library has no <sys/time.h>; its struct timespec uses
 * an unsigned 32-bit time_t. SOEM subtracts timestamps
 * (osal_timespecsub) and the 2000-01-01 epoch (src/ec_dc.c:270), so use a
 * signed type of our own. Only tv_sec / tv_nsec are used by SOEM. */
typedef struct
{
   int32_t tv_sec;  /**< seconds */
   int32_t tv_nsec; /**< nanoseconds, 0..999999999 */
} osal_f2838x_cm_timet;

#define ec_timet            osal_f2838x_cm_timet

/* No threads on this port (osal_thread_create() fails; EC_MAX_MAPT must be
 * 1, checked in oshw.c). */
#define OSAL_THREAD_HANDLE  void *
#define OSAL_THREAD_FUNC    void
#define OSAL_THREAD_FUNC_RT void

/* Single execution context (default, OSAL_F2838X_CM_LOCK_BASEPRI == 0): the
 * "mutex" is a lock-depth counter that only exists to catch unbalanced
 * lock/unlock in a debugger. It does NOT protect anything: SOEM must not be
 * called from an interrupt. Such misuse is counted
 * (osal_f2838x_cm_mutex_misuse()).
 *
 * Cyclic interrupt (OSAL_F2838X_CM_LOCK_BASEPRI != 0, research/02 section
 * 7.3 phase B): the process-data exchange runs in ONE timer interrupt whose
 * NVIC priority is masked by BASEPRI = OSAL_F2838X_CM_LOCK_BASEPRI, the
 * rest of SOEM runs in thread mode. A lock in thread mode raises BASEPRI to
 * that value (nesting over all mutexes, the outermost unlock restores the
 * previous BASEPRI), so the interrupt never preempts a holder; a lock in
 * handler mode does nothing (thread mode cannot run meanwhile). Misuse
 * counted: a held mutex locked again in thread mode, or a mutex found held
 * from handler mode (= the interrupt was not masked by the lock, i.e. its
 * priority does not match OSAL_F2838X_CM_LOCK_BASEPRI). */
typedef struct
{
   volatile uint32_t depth;
} osal_f2838x_cm_mutext;

#define osal_mutext         osal_f2838x_cm_mutext

/* ---------------------------------------------------------------------- */
/* Port-specific extensions (not part of osal.h; used by the application)  */
/* ---------------------------------------------------------------------- */

/** Default IPC counter rate = SYSCLK of the C2000Ware 26.02 defaults. */
#ifndef OSAL_F2838X_CM_COUNTER_HZ
#define OSAL_F2838X_CM_COUNTER_HZ 200000000UL
#endif

/** osal_current_time() = this offset + time since boot. 946684800 s is
 *  2000-01-01T00:00:00Z in Unix time, so the EtherCAT DC system time that
 *  ecx_configdc() derives from it (src/ec_dc.c:269-271) starts near 0. */
#ifndef OSAL_F2838X_CM_EPOCH_OFFSET_S
#define OSAL_F2838X_CM_EPOCH_OFFSET_S 946684800L
#endif

/** Set the IPC counter rate in Hz (= SYSCLK). Call once before ecx_init(). */
void osal_f2838x_cm_set_counter_hz(uint32_t hz);
/** Current IPC counter rate in Hz. */
uint32_t osal_f2838x_cm_counter_hz(void);
/** Raw 64-bit IPC counter (monotonic, never wraps in practice). */
uint64_t osal_f2838x_cm_ticks(void);
/** Monotonic time in ns since an unspecified point (counter start). */
uint64_t osal_f2838x_cm_time_ns(void);
/** Optional hook called repeatedly while osal_usleep() /
 *  osal_monotonic_sleep() busy-wait. It must not call SOEM. NULL = none. */
void osal_f2838x_cm_set_idle_hook(void (*hook)(void));
/** Number of osal_mutex_lock() calls made from an exception/interrupt
 *  handler or on a mutex already held (i.e. SOEM re-entered). Must stay 0;
 *  the no-op mutexes of this port do not protect against either.
 *  With OSAL_F2838X_CM_LOCK_BASEPRI: see osal_f2838x_cm_mutext above. */
uint32_t osal_f2838x_cm_mutex_misuse(void);

/** BASEPRI value of the SOEM mutexes. 0 (default): single execution
 *  context, no-op mutexes. Otherwise the cyclic interrupt's priority byte
 *  (Cortex-M4 with 3 priority bits: 0x20, 0x40, ... 0xE0); the interrupt
 *  must be configured with exactly this priority (NVIC priority level =
 *  value >> 5) so that a lock masks it. */
#ifndef OSAL_F2838X_CM_LOCK_BASEPRI
#define OSAL_F2838X_CM_LOCK_BASEPRI 0
#endif
#if (OSAL_F2838X_CM_LOCK_BASEPRI != 0) && \
    (((OSAL_F2838X_CM_LOCK_BASEPRI & 0x1F) != 0) || (OSAL_F2838X_CM_LOCK_BASEPRI > 0xE0))
#error "OSAL_F2838X_CM_LOCK_BASEPRI: 0 or a priority byte 0x20..0xE0 (3 priority bits)"
#endif
#if OSAL_F2838X_CM_LOCK_BASEPRI
/** Critical section against the cyclic interrupt (for the port's MAC glue
 *  and the application's main loop): raises BASEPRI to
 *  OSAL_F2838X_CM_LOCK_BASEPRI, returns the previous value; nestable.
 *  Harmless in the interrupt itself. */
uint32_t osal_f2838x_cm_irq_lock(void);
/** End of the critical section: restores the value lock() returned. */
void osal_f2838x_cm_irq_unlock(uint32_t key);
#endif

#ifdef __cplusplus
}
#endif

#endif
