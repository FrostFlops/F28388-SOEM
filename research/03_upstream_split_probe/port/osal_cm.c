/*
 * SOEM OSAL for the bare-metal F28388D CM. PORT-OWNED file.
 * Time base comes from the board layer (cm_port_time_us(), e.g. a CPUTimer or
 * a 64-bit extension of a free-running counter); nothing here touches driverlib.
 * Research probe only: compiled, never run.
 */
#include "osal.h"
#include <stdlib.h>

extern uint64_t cm_port_time_us(void);   /* provided by the board layer */
static void us_to_ts(uint64_t us, ec_timet *ts)
{
   ts->tv_sec = (int32_t)(us / 1000000u);
   ts->tv_nsec = (int32_t)((us % 1000000u) * 1000u);
}
void osal_get_monotonic_time(ec_timet *ts) { us_to_ts(cm_port_time_us(), ts); }
ec_timet osal_current_time(void) { ec_timet t; us_to_ts(cm_port_time_us(), &t); return t; }
void osal_time_diff(ec_timet *start, ec_timet *end, ec_timet *diff) { osal_timespecsub(end, start, diff); }
void osal_timer_start(osal_timert *self, uint32 timeout_usec)
{
   us_to_ts(cm_port_time_us() + timeout_usec, &self->stop_time);
}
boolean osal_timer_is_expired(osal_timert *self)
{
   ec_timet now;
   osal_get_monotonic_time(&now);
   return osal_timespeccmp(&now, &self->stop_time, <) ? FALSE : TRUE;
}
int osal_usleep(uint32 usec)
{
   uint64_t end = cm_port_time_us() + usec;
   while (cm_port_time_us() < end) { }
   return 0;
}
int osal_monotonic_sleep(ec_timet *ts)
{
   uint64_t end = (uint64_t)ts->tv_sec * 1000000u + (uint64_t)ts->tv_nsec / 1000u;
   while (cm_port_time_us() < end) { }
   return 0;
}
void *osal_malloc(size_t size) { return malloc(size); }
void osal_free(void *ptr) { free(ptr); }
/* bare metal: no threads; SOEM core only calls osal_thread_create from
 * ec_config.c (parallel mapping, EC_MAX_MAPT>1) */
int osal_thread_create(void *thandle, int stacksize, void *func, void *param) { return 0; }
int osal_thread_create_rt(void *thandle, int stacksize, void *func, void *param) { return 0; }
static int cm_dummy_mutex;
void *osal_mutex_create(void) { return &cm_dummy_mutex; }
void osal_mutex_destroy(void *mutex) { (void)mutex; }
void osal_mutex_lock(void *mutex) { (void)mutex; }
void osal_mutex_unlock(void *mutex) { (void)mutex; }
