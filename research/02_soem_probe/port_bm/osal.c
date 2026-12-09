/*
 * 02_soem_probe / port_bm : bare-metal, single-threaded OSAL for SOEM v2.0.1.
 * RESEARCH PROBE ONLY (compiled/linked with armcl 20.2.7, never run).
 *
 * Semantics required by osal/osal.h (SOEM v2.0.1):
 *  - osal_get_monotonic_time: strictly increasing, used for all timeouts.
 *  - osal_current_time: "wall" time, only used for the initial DC system
 *    time (src/ec_dc.c:269-271 subtracts 946684800 s) and error time stamps.
 *  - osal_usleep / osal_monotonic_sleep: here busy-wait + idle hook.
 *  - threads: not available (core only needs them when EC_MAX_MAPT > 1,
 *    src/ec_config.c:735-746) -> keep EC_MAX_MAPT = 1.
 *  - mutexes: no-ops; valid only while every SOEM call happens from ONE
 *    execution context (main loop, or one ISR, never both).
 *
 * Derived from SOEM osal/linux/osal.c (GPLv3 / commercial dual licence).
 */
#include <osal.h>
#include <stdlib.h>
#include "ecbm_hal.h"

#define ECBM_USEC_PER_SEC  1000000u
/* 1970-01-01 -> 2000-01-01: EtherCAT DC epoch is 2000-01-01. Returning
 * 946684800 + uptime makes ec_dc.c start the DC system time near 0. */
#define ECBM_UNIX_TO_2000  946684800

static uint8_t ecbm_dummy_mutex;

static void ecbm_us_to_ts(uint64_t us, ec_timet *ts)
{
   ts->tv_sec = (int32_t)(us / ECBM_USEC_PER_SEC);
   ts->tv_nsec = (int32_t)((us % ECBM_USEC_PER_SEC) * 1000u);
}

static uint64_t ecbm_ts_to_us(const ec_timet *ts)
{
   if (ts->tv_sec < 0)
   {
      return 0;
   }
   return ((uint64_t)ts->tv_sec * ECBM_USEC_PER_SEC) + ((uint32_t)ts->tv_nsec / 1000u);
}

void osal_get_monotonic_time(ec_timet *ts)
{
   ecbm_us_to_ts(ecbm_hal_time_us(), ts);
}

ec_timet osal_current_time(void)
{
   ec_timet ts;
   ecbm_us_to_ts(ecbm_hal_time_us(), &ts);
   ts.tv_sec += ECBM_UNIX_TO_2000;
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
   uint64_t start = ecbm_hal_time_us();
   while ((ecbm_hal_time_us() - start) < (uint64_t)usec)
   {
      ecbm_hal_idle();
   }
   return 0;
}

int osal_monotonic_sleep(ec_timet *ts)
{
   uint64_t target = ecbm_ts_to_us(ts);
   while (ecbm_hal_time_us() < target)
   {
      ecbm_hal_idle();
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
   return 0; /* no threads on bare metal */
}

int osal_thread_create_rt(void *thandle, int stacksize, void *func, void *param)
{
   return osal_thread_create(thandle, stacksize, func, param);
}

void *osal_mutex_create(void)
{
   return &ecbm_dummy_mutex; /* non-NULL; ecx_close() destroys it */
}

void osal_mutex_destroy(void *mutex)
{
   (void)mutex;
}

void osal_mutex_lock(void *mutex)
{
   (void)mutex;
}

void osal_mutex_unlock(void *mutex)
{
   (void)mutex;
}
