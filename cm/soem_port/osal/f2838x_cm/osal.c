/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * OSAL for the TI F2838x CM core, bare metal, one execution context.
 *
 * Semantics follow osal/linux/osal.c of SOEM v2.0.1; only the mechanisms
 * differ:
 *  - time: the 64-bit IPC free-running counter (SYSCLK, 200 MHz with the
 *    C2000Ware 26.02 defaults) via driverlib_cm IPC_getCounter(). It needs
 *    no set-up, is shared by all cores and does not wrap in practice
 *    (2^64 / 200 MHz = 2900 years). Reading COUNTERL latches COUNTERH, so
 *    every read is done with interrupts masked (PRIMASK).
 *  - sleep: busy wait on that counter (optional idle hook).
 *  - threads: not available (osal_thread_create*() return 0 = failure).
 *  - mutexes: no-op lock-depth counters from a static pool (single
 *    context; nothing in SOEM runs concurrently on this port). Misuse is
 *    counted, not prevented: a lock taken in an exception/interrupt
 *    handler, or a lock of a mutex that is already held (SOEM never nests
 *    its non-recursive mutexes, so that means another context preempted
 *    the holder), increments osal_f2838x_cm_mutex_misuse(). A port that
 *    calls SOEM from an ISR needs real mutexes (e.g. BASEPRI) instead:
 *    OSAL_F2838X_CM_LOCK_BASEPRI != 0 builds exactly that (osal_defs.h;
 *    the default build compiles the single-context code unchanged).
 *  - malloc/free: the C run-time heap. The SOEM v2.0.1 core does not call
 *    osal_malloc(); with --gen_func_subsections the RTS heap is only linked
 *    if the application calls it.
 */

#include "osal.h"
#include <stdlib.h>
#include "driverlib_cm.h"

/* ns per counter tick in Q32 fixed point */
#define OSAL_NS_Q32(hz) ((uint64_t)((1000000000ULL << 32) / (uint64_t)(hz)))

#ifndef OSAL_F2838X_CM_MUTEX_POOL
#define OSAL_F2838X_CM_MUTEX_POOL 16
#endif

static uint32_t osal_hz = OSAL_F2838X_CM_COUNTER_HZ;
static uint64_t osal_ns_q32 = OSAL_NS_Q32(OSAL_F2838X_CM_COUNTER_HZ);
/* the conversion keeps (whole seconds, counter value at that second) */
static uint64_t osal_base_ticks;
static int32_t osal_base_sec;
static void (*osal_idle_hook)(void);

static osal_mutext osal_mutex_pool[OSAL_F2838X_CM_MUTEX_POOL];
static uint8_t osal_mutex_used[OSAL_F2838X_CM_MUTEX_POOL];
static volatile uint32_t osal_mutex_misuse_count;

/* Active exception number (0 = thread mode), read from SCB ICSR.VECTACTIVE
 * (same information as IPSR, no intrinsic needed). A host build provides
 * its own definition before this point. */
#ifndef OSAL_F2838X_CM_ACTIVE_EXCEPTION
#define OSAL_F2838X_CM_ACTIVE_EXCEPTION() \
   (HWREG(NVIC_BASE + NVIC_O_ICSR) & NVIC_ICSR_VECTACTIVE_M)
#endif

static uint32_t osal_irq_save(void)
{
   /* previous PRIMASK: 0 = interrupts were enabled */
   return CPU_setPRIMASK();
}

static void osal_irq_restore(uint32_t primask)
{
   if (primask == 0U)
   {
      (void)CPU_clearPRIMASK();
   }
}

uint64_t osal_f2838x_cm_ticks(void)
{
   uint64_t t;
   uint32_t pm = osal_irq_save();
   t = IPC_getCounter(IPC_CM_L_CPU1_R);
   osal_irq_restore(pm);
   return t;
}

void osal_f2838x_cm_set_counter_hz(uint32_t hz)
{
   uint64_t t, d, n;
   uint32_t pm;

   if ((hz < 1000000UL) || (hz > 500000000UL))
   {
      return; /* implausible for SYSCLK: keep the current rate */
   }
   pm = osal_irq_save();
   /* keep the time continuous and monotonic across the rate change:
    * rescale the part of the current second already elapsed, rounded up
    * plus one tick, so the next reading is never earlier than the last
    * one (each truncation loses < 1 ns, one tick is >= 2 ns here) */
   t = IPC_getCounter(IPC_CM_L_CPU1_R);
   d = t - osal_base_ticks;
   if (d >= (uint64_t)osal_hz)
   {
      n = d / (uint64_t)osal_hz;
      osal_base_sec += (int32_t)n;
      d -= n * (uint64_t)osal_hz;
   }
   /* d < old hz <= 5e8 and hz <= 5e8: the product fits in 64 bits */
   d = (((d * (uint64_t)hz) + (uint64_t)osal_hz - 1U) / (uint64_t)osal_hz) + 1U;
   if (d >= (uint64_t)hz)
   {
      d -= (uint64_t)hz;
      osal_base_sec++;
   }
   osal_base_ticks = t - d;
   osal_hz = hz;
   osal_ns_q32 = OSAL_NS_Q32(hz);
   osal_irq_restore(pm);
}

uint32_t osal_f2838x_cm_counter_hz(void)
{
   return osal_hz;
}

void osal_f2838x_cm_set_idle_hook(void (*hook)(void))
{
   osal_idle_hook = hook;
}

/* Monotonic time as (s, ns). One 64-bit division per elapsed second, a
 * multiply otherwise. */
static void osal_now(ec_timet *ts)
{
   uint64_t t, d, n;
   uint32_t pm = osal_irq_save();

   t = IPC_getCounter(IPC_CM_L_CPU1_R);
   d = t - osal_base_ticks;
   if (d >= (uint64_t)osal_hz)
   {
      n = d / (uint64_t)osal_hz;
      osal_base_sec += (int32_t)n;
      osal_base_ticks += n * (uint64_t)osal_hz;
      d -= n * (uint64_t)osal_hz;
   }
   ts->tv_sec = osal_base_sec;
   osal_irq_restore(pm);
   /* d < hz <= 1e9, so d * (1e9 * 2^32 / hz) < 1e9 * 2^32 < 2^64 */
   ts->tv_nsec = (int32_t)((d * osal_ns_q32) >> 32);
}

uint64_t osal_f2838x_cm_time_ns(void)
{
   ec_timet ts;
   osal_now(&ts);
   return ((uint64_t)(uint32_t)ts.tv_sec * 1000000000ULL) + (uint64_t)(uint32_t)ts.tv_nsec;
}

void osal_get_monotonic_time(ec_timet *ts)
{
   osal_now(ts);
}

ec_timet osal_current_time(void)
{
   ec_timet ts;

   /* No wall clock on this target: "2000-01-01 + time since the counter
    * started" (see OSAL_F2838X_CM_EPOCH_OFFSET_S in osal_defs.h). */
   osal_now(&ts);
   ts.tv_sec += (int32_t)OSAL_F2838X_CM_EPOCH_OFFSET_S;
   return ts;
}

void osal_time_diff(ec_timet *start, ec_timet *end, ec_timet *diff)
{
   osal_timespecsub(end, start, diff);
}

void osal_timer_start(osal_timert *self, uint32 timeout_usec)
{
   ec_timet start_time;
   ec_timet timeout;

   osal_get_monotonic_time(&start_time);
   osal_timespec_from_usec(timeout_usec, &timeout);
   osal_timespecadd(&start_time, &timeout, &self->stop_time);
}

boolean osal_timer_is_expired(osal_timert *self)
{
   ec_timet current_time;
   int is_not_yet_expired;

   osal_get_monotonic_time(&current_time);
   is_not_yet_expired = osal_timespeccmp(&current_time, &self->stop_time, <);

   return is_not_yet_expired == FALSE;
}

int osal_usleep(uint32 usec)
{
   uint64_t end;

   end = osal_f2838x_cm_ticks() + (((uint64_t)usec * (uint64_t)osal_hz) / 1000000ULL);
   while (osal_f2838x_cm_ticks() < end)
   {
      if (osal_idle_hook != NULL)
      {
         osal_idle_hook();
      }
   }
   return 0;
}

int osal_monotonic_sleep(ec_timet *ts)
{
   ec_timet now;

   for (;;)
   {
      osal_get_monotonic_time(&now);
      if (!osal_timespeccmp(&now, ts, <))
      {
         break;
      }
      if (osal_idle_hook != NULL)
      {
         osal_idle_hook();
      }
   }
   return 0;
}

void *osal_malloc(size_t size)
{
   return malloc(size);
}

void osal_free(void *ptr)
{
   free(ptr);
}

int osal_thread_create(void *thandle, int stacksize, void *func, void *param)
{
   (void)thandle;
   (void)stacksize;
   (void)func;
   (void)param;
   return 0; /* no threads on this port */
}

int osal_thread_create_rt(void *thandle, int stacksize, void *func, void *param)
{
   (void)thandle;
   (void)stacksize;
   (void)func;
   (void)param;
   return 0; /* no threads on this port */
}

void *osal_mutex_create(void)
{
   int i;

   for (i = 0; i < OSAL_F2838X_CM_MUTEX_POOL; i++)
   {
      if (osal_mutex_used[i] == 0U)
      {
         osal_mutex_used[i] = 1U;
         osal_mutex_pool[i].depth = 0U;
         return &osal_mutex_pool[i];
      }
   }
   return NULL; /* pool exhausted; lock/unlock/destroy accept NULL */
}

void osal_mutex_destroy(void *mutex)
{
   int i;

   for (i = 0; i < OSAL_F2838X_CM_MUTEX_POOL; i++)
   {
      if (mutex == (void *)&osal_mutex_pool[i])
      {
         osal_mutex_used[i] = 0U;
      }
   }
}

#if OSAL_F2838X_CM_LOCK_BASEPRI
/* Cyclic-interrupt build (osal_defs.h): BASEPRI masks the one interrupt
 * that calls SOEM (the process-data exchange); everything else runs in
 * thread mode. _set_interrupt_priority() is the TI Arm intrinsic that
 * writes BASEPRI and returns its previous value (declared in driverlib_cm
 * cpu.h, which uses it for CPU_setBASEPRI()). Nothing else on this core
 * uses BASEPRI. */
static uint32_t osal_lock_nest;    /* thread-mode SOEM locks held (all mutexes) */
static uint32_t osal_lock_saved;   /* BASEPRI before the outermost one          */

uint32_t osal_f2838x_cm_irq_lock(void)
{
   uint32_t old = _set_interrupt_priority(OSAL_F2838X_CM_LOCK_BASEPRI);

   if ((old != 0U) && (old < (uint32_t)OSAL_F2838X_CM_LOCK_BASEPRI))
   {
      (void)_set_interrupt_priority(old);   /* already stricter: keep that */
   }
   return old;
}

void osal_f2838x_cm_irq_unlock(uint32_t key)
{
   (void)_set_interrupt_priority(key);
}

void osal_mutex_lock(void *mutex)
{
   osal_mutext *m = (osal_mutext *)mutex;
   uint32_t key;

   if (m == NULL)
   {
      return;
   }
   if (OSAL_F2838X_CM_ACTIVE_EXCEPTION() != 0U)
   {
      /* in the cyclic interrupt: thread mode cannot run until it returns.
       * A held mutex here means a thread-mode holder was preempted, i.e.
       * the lock did not mask this interrupt (priority mismatch). */
      if (m->depth != 0U)
      {
         osal_mutex_misuse_count++;
      }
      m->depth++;
      return;
   }
   key = osal_f2838x_cm_irq_lock();
   if (osal_lock_nest == 0U)
   {
      osal_lock_saved = key;
   }
   osal_lock_nest++;
   if (m->depth != 0U)
   {
      osal_mutex_misuse_count++;     /* SOEM never nests one mutex */
   }
   m->depth++;
}

uint32_t osal_f2838x_cm_mutex_misuse(void)
{
   return osal_mutex_misuse_count;
}

void osal_mutex_unlock(void *mutex)
{
   osal_mutext *m = (osal_mutext *)mutex;

   if (m == NULL)
   {
      return;
   }
   m->depth--;
   if (OSAL_F2838X_CM_ACTIVE_EXCEPTION() != 0U)
   {
      return;
   }
   if (osal_lock_nest != 0U)
   {
      osal_lock_nest--;
      if (osal_lock_nest == 0U)
      {
         osal_f2838x_cm_irq_unlock(osal_lock_saved);
      }
   }
}
#else
void osal_mutex_lock(void *mutex)
{
   if (mutex != NULL)
   {
      if ((OSAL_F2838X_CM_ACTIVE_EXCEPTION() != 0U) ||
          (((osal_mutext *)mutex)->depth != 0U))
      {
         osal_mutex_misuse_count++;
      }
      ((osal_mutext *)mutex)->depth++;
   }
}

uint32_t osal_f2838x_cm_mutex_misuse(void)
{
   return osal_mutex_misuse_count;
}

void osal_mutex_unlock(void *mutex)
{
   if (mutex != NULL)
   {
      ((osal_mutext *)mutex)->depth--;
   }
}
#endif
