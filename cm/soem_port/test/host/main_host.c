/*
 * main_host.c -- TEST ONLY: runs cm/cm_slaveinfo/ecat_app.c unmodified on a
 * Linux host (port nicdrv.c + oshw.c, MAC = oshw_mac_linux_rawsock.c, OSAL =
 * upstream osal/linux) against a simulated slave on a veth pair.
 *
 *   CMPORT_IFNAME is set from argv[1] for the MAC backend.
 *   Exit code 0: application returned 0 and (cyclic build) every cycle had
 *   the expected WKC. The test script reads the "=== ..." lines for the rest.
 *
 *   APP_ISR=1 (phase B): a SCHED_FIFO thread plays the CM's cycle interrupt
 *   (see the APP_ISR block below).
 *
 *   HOST_CLOCK_WRAP (build option, link with
 *   -Wl,--wrap=osal_get_monotonic_time): the application's monotonic clock
 *   runs $HOST_CLOCK_PPM parts per million fast against CLOCK_MONOTONIC,
 *   i.e. against esc_sim's DC clocks (esc_sim derives every ESC's local time
 *   from CLOCK_MONOTONIC, so without this the master and the reference clock
 *   never drift apart). Only calls from other objects (ecat_app.c) are
 *   wrapped; SOEM's own timeouts inside the upstream osal.c keep the real
 *   clock.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   /* pthread_setaffinity_np, CPU_SET (APP_ISR host test) */
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "soem/soem.h"
#include "ecat_app.h"

#if APP_PD
/* APP_PD=1 (process-data interface): a second thread plays CPU1 and runs
 * the unmodified CPU1 demo control loop (cpu1/ecat_pd_demo.c on
 * cpu1/ecat_pd_cpu1.c) on the same blocks as the master's
 * cm_slaveinfo/ecat_pd_cm.c ("fake MSGRAM": ordinary memory, both threads
 * on CLOCK_MONOTONIC as the shared time base, 1 tick = 1 ns).
 *   HOST_PD_TRIGGER=1     one CPU1 tick per published input image (the IPC
 *                         flag, here a semaphore); default: free-running
 *                         1 ms timer (clock_nanosleep), asynchronous
 *   HOST_PD_STOP_AT_MS / HOST_PD_STOP_MS
 *                         CPU1 "halted" (no ticks) for STOP_MS, STOP_AT_MS
 *                         after its start: the master must notice the loss
 *                         (APP_PD_TIMEOUT_US) and take it back afterwards */
#include <pthread.h>
#include <semaphore.h>
#include <errno.h>
#include "ecat_pd_cm.h"
#include "ecat_pd_cpu1.h"
#include "ecat_pd_demo.h"

static uint64_t host_ns(void)
{
   struct timespec t;
   clock_gettime(CLOCK_MONOTONIC, &t);
   return ((uint64_t)t.tv_sec * 1000000000ULL) + (uint64_t)t.tv_nsec;
}
static int s_pd_flag, s_pd_trigger;
static sem_t s_pd_sem;
static volatile int s_c1_run = 1;
static unsigned s_c1_paused, s_c1_steps, s_c1_lines;

uint64_t app_pd_ticks(void) { return host_ns(); }
uint32_t app_pd_ticks_per_us(void) { return 1000U; }
int app_pd_notify(void)
{
   int busy = __atomic_exchange_n(&s_pd_flag, 1, __ATOMIC_SEQ_CST);

   if (s_pd_trigger)
   {
      sem_post(&s_pd_sem);
   }
   return busy;
}
uint64_t ecat_pd_cpu1_ticks(void) { return host_ns(); }
void ecat_pd_cpu1_ack_notify(void) { __atomic_store_n(&s_pd_flag, 0, __ATOMIC_SEQ_CST); }

static void *cpu1_thread(void *arg)
{
   const char *e;
   int64_t stop_at = -1, stop_ms = 0;
   uint64_t t0, next, el;
   struct timespec ts;
   char line[256];
   (void)arg;

   if ((e = getenv("HOST_PD_STOP_AT_MS")) != NULL) stop_at = strtoll(e, NULL, 0);
   if ((e = getenv("HOST_PD_STOP_MS")) != NULL) stop_ms = strtoll(e, NULL, 0);
   ecat_pd_demo_init();
   t0 = host_ns();
   next = t0 + 1000000ULL;
   while (s_c1_run)
   {
      if (s_pd_trigger)
      {
         clock_gettime(CLOCK_REALTIME, &ts);
         ts.tv_nsec += 20000000L;
         if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
         if (sem_timedwait(&s_pd_sem, &ts) != 0)
         {
            continue;
         }
      }
      else
      {
         ts.tv_sec = (time_t)(next / 1000000000ULL);
         ts.tv_nsec = (long)(next % 1000000000ULL);
         while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
         {
         }
         next += 1000000ULL;
      }
      el = (host_ns() - t0) / 1000000ULL;
      if ((stop_at >= 0) && ((int64_t)el >= stop_at) && ((int64_t)el < stop_at + stop_ms))
      {
         s_c1_paused++;       /* "halted at a breakpoint": no tick */
         continue;
      }
      ecat_pd_demo_step();
      s_c1_steps++;
      while (ecat_pd_demo_line(line, (uint16_t)sizeof(line)) != 0U)
      {
         printf("[c1] %s", line);
         s_c1_lines++;
      }
   }
   return NULL;
}

static void pd_report(void)
{
   const volatile ecat_pd_demo_stats_t *d = &g_pd_demo;
   unsigned k;

   printf("=== pd: state %u owner %u changes %u takeovers %u losses %u out_new %u reused %u skipped %u retries %u "
          "torn %u lay_mism %u short %u in_pub %u notify_busy %u c1_lag_max %u age_us %u/%u/%u exec_ns %u/%u "
          "c1_stale %u\n",
          (unsigned)g_pd.state, (unsigned)g_pd.owner, (unsigned)g_pd.owner_changes, (unsigned)g_pd.takeovers,
          (unsigned)g_pd.losses, (unsigned)g_pd.out_new, (unsigned)g_pd.out_reused, (unsigned)g_pd.out_skipped,
          (unsigned)g_pd.out_retries, (unsigned)g_pd.out_torn, (unsigned)g_pd.out_layout_mismatch,
          (unsigned)g_pd.out_short, (unsigned)g_pd.in_pub, (unsigned)g_pd.notify_busy, (unsigned)g_pd.c1_lag_max,
          (unsigned)(g_pd.out_age_min / 1000U),
          (unsigned)(g_pd.out_age_n ? (g_pd.out_age_sum / g_pd.out_age_n) / 1000U : 0U),
          (unsigned)(g_pd.out_age_max / 1000U), (unsigned)g_pd.out_exec_max, (unsigned)g_pd.in_exec_max,
          (unsigned)g_pd.c1_stale);
   printf("=== c1: steps %u paused %u lines %u slave %u no_layout %u in_new %u same %u busy %u missed %u invalid %u "
          "owner_cpu1 %u foreign %u published %u age_us %u..%u wire_us %u..%u exec_us %u retries %u not_op %u\n",
          s_c1_steps, s_c1_paused, s_c1_lines, (unsigned)d->slave, (unsigned)d->no_layout, (unsigned)d->in_new,
          (unsigned)d->in_same, (unsigned)d->in_busy, (unsigned)d->in_missed, (unsigned)d->in_invalid,
          (unsigned)d->owner_cpu1, (unsigned)d->foreign, (unsigned)d->published, (unsigned)(d->age_min / 1000U),
          (unsigned)(d->age_max / 1000U), (unsigned)(d->wire_min / 1000U), (unsigned)(d->wire_max / 1000U),
          (unsigned)(d->exec_max / 1000U), (unsigned)g_pd_cpu1.retries, (unsigned)d->not_op);
   printf("=== c1echo: ok %u stale %u mismatch %u warmup %u cnt_adv %u cnt_same %u cnt_jumps %u run_max %u lag",
          (unsigned)d->echo_ok, (unsigned)d->echo_stale, (unsigned)d->echo_mismatch, (unsigned)d->echo_warmup,
          (unsigned)d->cnt_adv, (unsigned)d->cnt_same, (unsigned)d->cnt_jumps, (unsigned)d->cnt_same_run_max);
   for (k = 0; k < ECAT_PD_DEMO_BINS; k++)
   {
      printf(" %u", (unsigned)d->lag_hist[k]);
   }
   printf(" frame");
   for (k = 0; k < ECAT_PD_DEMO_BINS; k++)
   {
      printf(" %u", (unsigned)d->frame_hist[k]);
   }
   printf("\n");
}
#endif

#if APP_ISR
/* APP_ISR=1: the platform hooks of the cycle interrupt (ecat_app.h).
 * A thread plays the CM timer interrupt: it sleeps until shortly before the
 * programmed time, spins until that time (the application's clock, i.e.
 * HOST_CLOCK_WRAP applies) and runs ecat_app_isr() holding s_cpu. s_cpu
 * stands for the BASEPRI mask: app_isr_lock() takes it, so a masked
 * section of the main loop and the "interrupt" exclude each other, as on
 * the CM. By default the thread runs SCHED_FIFO and it and the main thread
 * are pinned to ONE CPU (HOST_ISR_CPU, default: the last one; -1 = no
 * pinning), so the main loop does not run while the "interrupt" does
 * (single core, like the CM). SOEM's own mutexes are upstream's pthread
 * mutexes (osal/linux), NOT the port's BASEPRI ones: this tests the
 * application's split between interrupt and main loop, not the port's
 * mutexes (those: test_osal.c with OSAL_F2838X_CM_LOCK_BASEPRI). */
#include <pthread.h>
#include <sched.h>
#include <errno.h>
#include <unistd.h>

static pthread_mutex_t s_cpu = PTHREAD_MUTEX_INITIALIZER;
static volatile uint64_t s_arm_at;     /* application time of the next "interrupt", 0 = none */
static volatile int s_isr_quit;
static pthread_t s_isr_th;
static int s_isr_started, s_isr_cpu = -1, s_isr_fifo;
static unsigned long s_scope_rise[2], s_scope_fall[2], s_isr_runs, s_isr_arms;

static uint64_t app_now_ns(void)
{
   ec_timet t;
   osal_get_monotonic_time(&t);       /* wrapped with HOST_CLOCK_WRAP, like the application's */
   return ((uint64_t)t.tv_sec * 1000000000ULL) + (uint64_t)t.tv_nsec;
}

static void *isr_thread(void *arg)
{
   struct timespec ts;
   uint64_t at, now, d;
   (void)arg;

   while (!s_isr_quit)
   {
      at = s_arm_at;
      now = app_now_ns();
      if (at == 0U)
      {
         ts.tv_sec = 0;
         ts.tv_nsec = 50000;
         nanosleep(&ts, NULL);
         continue;
      }
      if (now + 80000U < at)
      {
         d = at - now - 60000U;      /* wake up ~60 us early, then spin */
         ts.tv_sec = (time_t)(d / 1000000000ULL);
         ts.tv_nsec = (long)(d % 1000000000ULL);
         nanosleep(&ts, NULL);
         continue;
      }
      while (app_now_ns() < at)
      {
      }
      pthread_mutex_lock(&s_cpu);
      if (s_arm_at == at)
      {
         s_arm_at = 0U;               /* one-shot, re-armed by the cycle */
      }
      ecat_app_isr();
      s_isr_runs++;
      pthread_mutex_unlock(&s_cpu);
   }
   return NULL;
}

static int pin_to(pthread_t th, int cpu)
{
   cpu_set_t set;
   CPU_ZERO(&set);
   CPU_SET(cpu, &set);
   return pthread_setaffinity_np(th, sizeof(set), &set);
}

int app_isr_start(void)
{
   const char *e = getenv("HOST_ISR_CPU");
   struct sched_param sp;
   long ncpu = sysconf(_SC_NPROCESSORS_ONLN);

   s_isr_cpu = (e != NULL) ? atoi(e) : (int)(ncpu - 1);
   s_isr_quit = 0;
   s_arm_at = 0U;
   if (pthread_create(&s_isr_th, NULL, isr_thread, NULL) != 0)
   {
      return -1;
   }
   s_isr_started = 1;
   memset(&sp, 0, sizeof(sp));
   sp.sched_priority = 80;
   s_isr_fifo = (pthread_setschedparam(s_isr_th, SCHED_FIFO, &sp) == 0);
   if (s_isr_cpu >= 0)
   {
      if ((pin_to(s_isr_th, s_isr_cpu) != 0) || (pin_to(pthread_self(), s_isr_cpu) != 0))
      {
         s_isr_cpu = -2;              /* pinning failed */
      }
   }
   printf("host isr: interrupt thread %s, %s (cpu %d)\n",
          s_isr_fifo ? "SCHED_FIFO 80" : "SCHED_OTHER (FIFO refused)",
          (s_isr_cpu >= 0) ? "interrupt + main thread pinned to one CPU" : "not pinned", s_isr_cpu);
   return 0;
}

void app_isr_arm(uint64_t at_ns)
{
   s_isr_arms++;
   s_arm_at = (at_ns == 0U) ? 1U : at_ns;
}

void app_isr_stop(void)
{
   if (s_isr_started)
   {
      s_isr_quit = 1;
      pthread_join(s_isr_th, NULL);
      s_isr_started = 0;
   }
}

uint32_t app_isr_lock(void)
{
   pthread_mutex_lock(&s_cpu);
   return 0U;
}

void app_isr_unlock(uint32_t key)
{
   (void)key;
   pthread_mutex_unlock(&s_cpu);
}

void app_isr_spin(uint64_t until_ns)
{
   while (app_now_ns() < until_ns)
   {
   }
}

uint32_t app_log_room(void)
{
   return 0xFFFFFFFFUL;               /* printf: no ring to overflow */
}

void app_scope(uint32_t point, uint32_t level)
{
   if (point < 2U)
   {
      if (level != 0U)
      {
         s_scope_rise[point]++;
      }
      else
      {
         s_scope_fall[point]++;
      }
   }
}

static void isr_report(void)
{
   unsigned k;
   unsigned long long hs = 0, ht = 0, he = 0;

   for (k = 0; k < APP_ISR_HBINS; k++)
   {
      hs += g_ecat.isr_hist_start[k];
      he += g_ecat.isr_hist_entry[k];
   }
   for (k = 0; k < APP_ISR_TBINS; k++)
   {
      ht += g_ecat.isr_hist_time[k];
   }
   printf("=== isr: calls %u runs %lu arms %lu early %u late %u checks %u bg_loops %u bg_runs %u win_timeouts %u "
          "entry %u..%u time %u..%u avg %llu work %u..%u spin_ns %u cycle_rise %lu cycle_fall %lu isr_rise %lu "
          "isr_fall %lu hist_start_sum %llu hist_entry_sum %llu hist_time_sum %llu cpu %d fifo %d frames %u "
          "rx_max_us %u rx_clamped %u\n",
          (unsigned)g_ecat.isr_calls, s_isr_runs, s_isr_arms, (unsigned)g_ecat.isr_early,
          (unsigned)g_ecat.isr_late, (unsigned)g_ecat.isr_checks_req, (unsigned)g_ecat.bg_loops,
          (unsigned)g_ecat.bg_runs, (unsigned)g_ecat.win_timeouts, (unsigned)g_ecat.isr_entry_min,
          (unsigned)g_ecat.isr_entry_max, (unsigned)g_ecat.isr_time_min, (unsigned)g_ecat.isr_time_max,
          (unsigned long long)(g_ecat.cycles ? g_ecat.isr_time_sum / g_ecat.cycles : 0U),
          (unsigned)g_ecat.isr_work_min, (unsigned)g_ecat.isr_work_max, (unsigned)g_ecat.isr_spin_ns,
          s_scope_rise[0], s_scope_fall[0], s_scope_rise[1], s_scope_fall[1], hs, he, ht, s_isr_cpu,
          s_isr_fifo, (unsigned)g_ecat.isr_frames, (unsigned)g_ecat.isr_rx_max_us,
          (unsigned)g_ecat.isr_rx_clamped);
   printf("=== isrhist start:");
   for (k = 0; k < APP_ISR_HBINS; k++)
   {
      printf(" %u", (unsigned)g_ecat.isr_hist_start[k]);
   }
   printf("\n=== isrhist entry:");
   for (k = 0; k < APP_ISR_HBINS; k++)
   {
      printf(" %u", (unsigned)g_ecat.isr_hist_entry[k]);
   }
   printf("\n=== isrhist time:");
   for (k = 0; k < APP_ISR_TBINS; k++)
   {
      printf(" %u", (unsigned)g_ecat.isr_hist_time[k]);
   }
   printf("\n=== sdo: reads %u ok %u fail %u errors %u max_us %u last 0x%08x\n", (unsigned)g_ecat.sdo_reads,
          (unsigned)g_ecat.sdo_ok, (unsigned)g_ecat.sdo_fail, (unsigned)g_ecat.sdo_errors,
          (unsigned)g_ecat.sdo_max_us, (unsigned)g_ecat.sdo_last_value);
}
#endif

#ifdef HOST_CLOCK_WRAP
void __real_osal_get_monotonic_time(ec_timet *ts);
void __wrap_osal_get_monotonic_time(ec_timet *ts);
void __wrap_osal_get_monotonic_time(ec_timet *ts)
{
   static int64_t t0 = -1, ppm, step_ns, step_at;
   ec_timet r;
   int64_t t;

   __real_osal_get_monotonic_time(&r);
   t = ((int64_t)r.tv_sec * 1000000000LL) + (int64_t)r.tv_nsec;
   if (t0 < 0)
   {
      const char *e = getenv("HOST_CLOCK_PPM");
      const char *s = getenv("HOST_CLOCK_STEP_NS");
      const char *a = getenv("HOST_CLOCK_STEP_AT_MS");

      t0 = t;
      ppm = (e != NULL) ? strtoll(e, NULL, 0) : 0;
      step_ns = (s != NULL) ? strtoll(s, NULL, 0) : 0;
      step_at = ((a != NULL) ? strtoll(a, NULL, 0) : 0) * 1000000LL;
      printf("host clock: application monotonic clock %+lld ppm, step %+lld ns after %lld ms\n",
             (long long)ppm, (long long)step_ns, (long long)(step_at / 1000000LL));
   }
   /* optional one-time step of the application clock (a phase jump between
    * the master and the reference clock, as after a reference clock reset) */
   if ((step_ns != 0) && ((t - t0) >= step_at))
   {
      t += step_ns;
   }
   t += ((t - t0) * ppm) / 1000000LL;
   ts->tv_sec = (time_t)(t / 1000000000LL);
   ts->tv_nsec = (long)(t % 1000000000LL);
}
#endif

void app_log(const char *fmt, ...)
{
   struct timespec t;
   va_list ap;

   clock_gettime(CLOCK_MONOTONIC, &t);
   printf("[%5ld.%06ld] ", (long)t.tv_sec % 100000L, (long)(t.tv_nsec / 1000L));
   va_start(ap, fmt);
   vprintf(fmt, ap);
   va_end(ap);
   putchar('\n');
}

void app_log_flush(uint32_t max_wait_ms)
{
   (void)max_wait_ms;
   fflush(stdout);
}

static unsigned s_bg;
void app_background(void)
{
   s_bg++;
}

int main(int argc, char *argv[])
{
   int rc, i;
   unsigned k;
   static const char *hist[12] = {"<1", "<2", "<4", "<8", "<16", "<32", "<64", "<128",
                                  "<256", "<512", "<1000", ">=1000"};

   if (argc < 2)
   {
      fprintf(stderr, "usage: %s <veth in a netns>\n", argv[0]);
      return 2;
   }
   setenv("CMPORT_IFNAME", argv[1], 1);
#if APP_PD
   pthread_t c1;
   s_pd_trigger = (getenv("HOST_PD_TRIGGER") != NULL) && (atoi(getenv("HOST_PD_TRIGGER")) != 0);
   sem_init(&s_pd_sem, 0, 0);
   setvbuf(stdout, NULL, _IOLBF, 0);
   printf("host pd: CPU1 thread %s\n", s_pd_trigger ? "triggered by the per-image flag" : "on a free 1 ms timer");
   pthread_create(&c1, NULL, cpu1_thread, NULL);
#endif
   rc = ecat_app_run(argv[1]);
#if APP_PD
   s_c1_run = 0;
   sem_post(&s_pd_sem);
   pthread_join(c1, NULL);
#endif

   printf("\n=== g_ecat: state %u last_error %d slaves %d expected_wkc %d iomap %u (O %u I %u seg %u) dc %u safeop %u op %u\n",
          (unsigned)g_ecat.state, (int)g_ecat.last_error, (int)g_ecat.slavecount,
          (int)g_ecat.expected_wkc, (unsigned)g_ecat.iomap_size, (unsigned)g_ecat.obytes,
          (unsigned)g_ecat.ibytes, (unsigned)g_ecat.nsegments, (unsigned)g_ecat.hasdc,
          (unsigned)g_ecat.all_safeop, (unsigned)g_ecat.all_op);
   for (i = 1; i <= g_ecat.slavecount && i <= (int)APP_MAX_SLAVES; i++)
   {
      const volatile app_slave_t *s = &g_ecat.slave[i];
      printf("    slave %d '%s' man %08x id %08x rev %08x state %02x al %04x O %u I %u dc %u delay %d\n",
             i, (const char *)s->name, (unsigned)s->man, (unsigned)s->id, (unsigned)s->rev,
             (unsigned)s->state, (unsigned)s->alstatuscode, (unsigned)s->obits,
             (unsigned)s->ibits, (unsigned)s->hasdc, (int)s->pdelay_ns);
   }
   if (!g_ecat.slaveinfo_only)
   {
      printf("    cycles %llu wkc_last %d wkc_errors %u noframe %u streak_max %u overruns %u\n",
             (unsigned long long)g_ecat.cycles, (int)g_ecat.wkc_last, (unsigned)g_ecat.wkc_errors,
             (unsigned)g_ecat.wkc_noframe, (unsigned)g_ecat.wkc_err_streak_max,
             (unsigned)g_ecat.overruns);
      if (g_ecat.cycles)
      {
         printf("    lateness ns min %u avg %llu max %u | exec ns min %u avg %llu max %u | period err ns %d..%d\n",
                (unsigned)g_ecat.lat_min, (unsigned long long)(g_ecat.lat_sum / g_ecat.cycles),
                (unsigned)g_ecat.lat_max, (unsigned)g_ecat.exec_min,
                (unsigned long long)(g_ecat.exec_sum / g_ecat.cycles), (unsigned)g_ecat.exec_max,
                (int)g_ecat.per_err_min, (int)g_ecat.per_err_max);
         printf("    lateness histogram (us):");
         for (k = 0; k < 12; k++)
         {
            printf(" %s:%u", hist[k], (unsigned)g_ecat.lat_hist[k]);
         }
         printf("\n");
      }
      printf("    state_checks %u recoveries %u op_requests %u dctime %lld bg %u deferred %u rx_stale %u\n",
             (unsigned)g_ecat.state_checks, (unsigned)g_ecat.recoveries,
             (unsigned)g_ecat.op_requests, (long long)g_ecat.dctime, s_bg,
             (unsigned)g_ecat.recover_deferred, (unsigned)ecx_f2838x_cm_rx_stale());
   }

   /* (a) identity */
   printf("=== id: policy %u expected %d table %u count_ok %u mismatches %u mask 0x%x missing %u refused %u idres",
          (unsigned)g_ecat.id_policy, (int)g_ecat.id_expected, (unsigned)g_ecat.id_table_size,
          (unsigned)g_ecat.id_count_ok, (unsigned)g_ecat.id_mismatches,
          (unsigned)g_ecat.id_mismatch_mask, (unsigned)g_ecat.id_missing, (unsigned)g_ecat.id_refused);
   for (i = 1; i <= g_ecat.slavecount && i <= (int)APP_MAX_SLAVES; i++)
   {
      printf(" %d:0x%02x", i, (unsigned)g_ecat.slave[i].idres);
   }
   printf("\n");

   /* (b) echo */
   printf("=== echo: check %u slaves %u ok %u stale %u mismatch %u counter_stalls %u notop %u\n",
          (unsigned)g_ecat.ctrl.echo_check, (unsigned)g_ecat.echo_slaves, (unsigned)g_ecat.echo_ok,
          (unsigned)g_ecat.echo_stale, (unsigned)g_ecat.echo_mismatch,
          (unsigned)g_ecat.counter_stalls, (unsigned)g_ecat.echo_notop);
   for (k = 0; k < g_ecat.echo_slaves && k < APP_ECHO_MAX_SLAVES; k++)
   {
      const volatile app_echo_t *e = &g_ecat.echo[k];
      unsigned b;

      printf("    echo_slave %u ok %u stale %u mism %u skip %u warm %u adv %u same %u stalls %u jumps %u runmax %u last_lag %u lag",
             (unsigned)e->slave, (unsigned)e->ok, (unsigned)e->stale, (unsigned)e->mismatch,
             (unsigned)e->skipped, (unsigned)e->warmup, (unsigned)e->cnt_adv, (unsigned)e->cnt_same,
             (unsigned)e->counter_stalls, (unsigned)e->counter_jumps, (unsigned)e->same_run_max,
             (unsigned)e->last_lag);
      for (b = 0; b < (unsigned)APP_ECHO_LAG_BINS; b++)
      {
         printf(" %u", (unsigned)e->lag_hist[b]);
      }
      printf("\n");
   }

   /* (c) DC */
   printf("=== dc: enabled %u ref %u mask 0x%x sync0 0x%x cycle %u shift %d static %u fail %u ms %u "
          "samples %u skipped %u slow %u jumps %u coarse %u rejected %u locked %u losses %u err_last %d toff_last %d iterm %d "
          "toff %d..%d sec_err %d/%d/%d diff_reads %u diff_fail %u recovered %u\n",
          (unsigned)g_ecat.dc_enabled, (unsigned)g_ecat.dc_ref_slave, (unsigned)g_ecat.dc_slave_mask,
          (unsigned)g_ecat.dc_sync0_mask, (unsigned)g_ecat.dc_sync0_cycle_ns,
          (int)g_ecat.dc_sync0_shift_ns, (unsigned)g_ecat.dc_static_frames,
          (unsigned)g_ecat.dc_static_fail, (unsigned)g_ecat.dc_static_ms, (unsigned)g_ecat.dc_samples,
          (unsigned)g_ecat.dc_skipped, (unsigned)g_ecat.dc_slow, (unsigned)g_ecat.dc_jumps,
          (unsigned)g_ecat.dc_coarse_steps,
          (unsigned)g_ecat.dc_coarse_rejected, (unsigned)g_ecat.dc_locked,
          (unsigned)g_ecat.dc_lock_losses, (int)g_ecat.dc_err_last, (int)g_ecat.dc_toff_last,
          (int)g_ecat.dc_iterm, (int)g_ecat.dc_toff_min, (int)g_ecat.dc_toff_max,
          (int)g_ecat.dc_sec_err_min, (int)g_ecat.dc_sec_err_avg, (int)g_ecat.dc_sec_err_max,
          (unsigned)g_ecat.dc_diff_reads, (unsigned)g_ecat.dc_diff_fail, (unsigned)g_ecat.dc_recovered);
   for (i = 1; i <= g_ecat.slavecount && i <= (int)APP_MAX_SLAVES; i++)
   {
      const volatile app_slave_t *s = &g_ecat.slave[i];

      if (s->hasdc)
      {
         printf("    dc_slave %d ref %u sync0 %u diff_last %d min %d max %d sec %d/%d/%d n %u fail %u\n", i,
                (unsigned)s->dcref, (unsigned)s->dcsync0, (int)s->dcdiff_last, (int)s->dcdiff_min,
                (int)s->dcdiff_max, (int)s->dcdiff_sec_min, (int)s->dcdiff_sec_avg,
                (int)s->dcdiff_sec_max, (unsigned)s->dcdiff_n, (unsigned)s->dcdiff_fail);
      }
   }
#if APP_PD
   pd_report();
#endif
#if APP_ISR
   isr_report();
#endif
   printf("=== rc %d\n", rc);

   if (rc != 0)
   {
      return 1;
   }
   if (!g_ecat.slaveinfo_only && (g_ecat.wkc_errors != 0U || g_ecat.cycles == 0U))
   {
      return 1;
   }
   return 0;
}
