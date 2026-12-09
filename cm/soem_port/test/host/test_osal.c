/*
 * test_osal.c -- TEST ONLY: host unit test of soem_port/osal/f2838x_cm/osal.c
 * (the real file, unmodified) with fake_driverlib/driverlib_cm.h.
 * Build: gcc -std=c11 -Wall -Wextra -I fake_driverlib -I <SOEM>/osal
 *        -I <port>/osal/f2838x_cm test_osal.c <port>/osal/f2838x_cm/osal.c
 * Built twice by run_host_tests.sh (T1): as is (single-context port, no-op
 * mutexes) and with -DOSAL_F2838X_CM_LOCK_BASEPRI=0x20 (cycle-interrupt
 * port: BASEPRI mutexes, section 11).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include "osal.h"
#include "driverlib_cm.h"

uint64_t fake_counter, fake_counter_step;
uint32_t fake_primask, fake_reads_unmasked;
uint64_t fake_reads;
uint32_t fake_vectactive, fake_basepri, fake_basepri_writes;

static int failures;
#define CHECK(c, ...)                                   \
   do                                                   \
   {                                                    \
      if (!(c))                                         \
      {                                                 \
         failures++;                                    \
         printf("FAIL %s:%d: ", __FILE__, __LINE__);    \
         printf(__VA_ARGS__);                           \
         printf("\n");                                  \
      }                                                 \
   } while (0)

static uint64_t ts_ns(const ec_timet *t)
{
   return (uint64_t)(uint32_t)t->tv_sec * 1000000000ULL + (uint64_t)(uint32_t)t->tv_nsec;
}

/* exact reference: floor(c * 1e9 / hz) using 128-bit arithmetic */
static uint64_t ref_ns(uint64_t c, uint32_t hz)
{
   unsigned __int128 x = (unsigned __int128)c * 1000000000ULL;
   return (uint64_t)(x / hz);
}

/* absolute != 0: the conversion base is still 0, compare with c * 1e9 / hz
 * exactly; otherwise compare elapsed times from the first point (+-2 ns,
 * both readings are rounded down). */
static void test_conversion(uint32_t hz, int absolute)
{
   static const uint64_t pts[] = {0, 1, 2, 199999999, 200000000, 200000001, 399999999,
                                  1000000007ULL, 123456789012ULL, 720000000000ULL /* 1 h */,
                                  864000000000000ULL /* ~50 days */, 7200000000000000ULL};
   ec_timet t, prev = {0, 0};
   uint64_t base_counter = fake_counter, got0 = 0;
   size_t i;

   fake_counter_step = 0;
   for (i = 0; i < sizeof(pts) / sizeof(pts[0]); i++)
   {
      uint64_t c = base_counter + pts[i], want, got;
      fake_counter = c;
      osal_get_monotonic_time(&t);
      CHECK(t.tv_nsec >= 0 && t.tv_nsec < 1000000000, "nsec out of range %d", (int)t.tv_nsec);
      got = ts_ns(&t);
      if (i == 0)
         got0 = got;
      if (absolute)
      {
         want = ref_ns(c, hz);
         CHECK(got == want, "hz %u counter %" PRIu64 ": got %" PRIu64 " want %" PRIu64, hz, c, got, want);
      }
      else
      {
         uint64_t el = got - got0;
         want = ref_ns(pts[i], hz);
         CHECK(el + 2 >= want && el <= want + 2, "hz %u +%" PRIu64 " ticks: elapsed %" PRIu64 " want %" PRIu64 " (+-2)",
               hz, pts[i], el, want);
      }
      CHECK(i == 0 || ts_ns(&t) > ts_ns(&prev), "not increasing at %zu", i);
      prev = t;
   }
}

int main(void)
{
   ec_timet a, b, cur;
   osal_timert tm;
   uint64_t r0, t_before, t_after;
   void *m[20];
   int i, n;

   /* --- 1. default rate (200 MHz): exact ---------------------------------- */
   fake_primask = 0;
   fake_counter = 0;
   CHECK(osal_f2838x_cm_counter_hz() == 200000000U, "default hz %u", osal_f2838x_cm_counter_hz());
   test_conversion(200000000U, 1);
   CHECK(fake_reads_unmasked == 0, "%u counter reads with interrupts enabled", fake_reads_unmasked);
   CHECK(fake_primask == 0, "PRIMASK left set");

   /* --- 2. monotonic with a running counter ---------------------------------- */
   fake_counter_step = 7; /* 35 ns per read */
   osal_get_monotonic_time(&a);
   for (i = 0; i < 2000000; i++)
   {
      osal_get_monotonic_time(&b);
      if (!(ts_ns(&b) > ts_ns(&a)))
      {
         CHECK(0, "not strictly increasing at %d", i);
         break;
      }
      a = b;
   }

   /* --- 3. rate change keeps time continuous -------------------------------- */
   fake_counter_step = 0;
   fake_counter += 123456789; /* somewhere inside a second */
   osal_get_monotonic_time(&a);
   t_before = ts_ns(&a);
   osal_f2838x_cm_set_counter_hz(190000000U);
   osal_get_monotonic_time(&b);
   t_after = ts_ns(&b);
   CHECK(t_after >= t_before && t_after - t_before <= 12, "rate change jump: %" PRIu64 " -> %" PRIu64,
         t_before, t_after);
   fake_counter += 190000000ULL; /* exactly one second at the new rate */
   osal_get_monotonic_time(&b);
   CHECK(ts_ns(&b) - t_after <= 1000000001ULL && ts_ns(&b) - t_after >= 999999999ULL,
         "1 s at 190 MHz measured %" PRIu64 " ns", ts_ns(&b) - t_after);
   osal_f2838x_cm_set_counter_hz(5U); /* implausible: ignored */
   CHECK(osal_f2838x_cm_counter_hz() == 190000000U, "implausible rate accepted");
   osal_f2838x_cm_set_counter_hz(200000000U);

   /* --- 4. current time = monotonic + 2000-01-01 ---------------------------- */
   osal_get_monotonic_time(&a);
   cur = osal_current_time();
   CHECK(cur.tv_sec - a.tv_sec == 946684800, "epoch offset %d", (int)(cur.tv_sec - a.tv_sec));

   /* --- 5. timers ------------------------------------------------------------ */
   fake_counter_step = 0;
   osal_timer_start(&tm, 2000); /* 2 ms = 400000 ticks */
   fake_counter += 399990;
   CHECK(!osal_timer_is_expired(&tm), "expired too early");
   fake_counter += 20;
   CHECK(osal_timer_is_expired(&tm), "not expired after 2 ms");
   osal_timer_start(&tm, 0);
   CHECK(osal_timer_is_expired(&tm), "0 us timer not expired");
   /* timer across a second boundary */
   osal_get_monotonic_time(&a);
   fake_counter += (uint64_t)(1000000000 - a.tv_nsec) / 5 - 100; /* 500 ns before the next second */
   osal_timer_start(&tm, 1); /* expires 1 us later, in the next second */
   fake_counter += 150;      /* +750 ns: crossed the second, not yet expired */
   CHECK(!osal_timer_is_expired(&tm), "expired early across a second");
   fake_counter += 100;      /* +1250 ns total */
   CHECK(osal_timer_is_expired(&tm), "not expired across a second");

   /* --- 6. usleep: returns once the counter has passed the end --------------- */
   fake_counter_step = 1000; /* 5 us per read */
   r0 = fake_counter;
   osal_usleep(200);
   CHECK(fake_counter - r0 >= 200 * 200 && fake_counter - r0 <= 200 * 200 + 3000,
         "usleep(200) consumed %" PRIu64 " ticks", fake_counter - r0);
   osal_get_monotonic_time(&a);
   b = a;
   b.tv_nsec += 300000;
   if (b.tv_nsec >= 1000000000)
   {
      b.tv_sec++;
      b.tv_nsec -= 1000000000;
   }
   osal_monotonic_sleep(&b);
   osal_get_monotonic_time(&cur);
   CHECK(!osal_timespeccmp(&cur, &b, <), "monotonic_sleep returned early");

   /* --- 7. mutex pool -------------------------------------------------------- */
   n = 0;
   for (i = 0; i < 20; i++)
   {
      m[i] = osal_mutex_create();
      if (m[i] != NULL)
         n++;
   }
   CHECK(n == 16, "mutex pool gave %d", n);
   osal_mutex_destroy(m[3]);
   CHECK(osal_mutex_create() == m[3], "destroyed mutex not reused");
   osal_mutex_lock(m[0]);
   osal_mutex_lock(m[0]);
   CHECK(((osal_mutext *)m[0])->depth == 2, "lock depth");
   osal_mutex_unlock(m[0]);
   osal_mutex_unlock(m[0]);
   CHECK(((osal_mutext *)m[0])->depth == 0, "unlock depth");
   osal_mutex_lock(NULL);
   osal_mutex_unlock(NULL);
   osal_mutex_destroy(NULL);

   /* --- 8. threads unsupported ------------------------------------------------ */
   CHECK(osal_thread_create(NULL, 0, NULL, NULL) == 0, "thread create must fail");
   CHECK(osal_thread_create_rt(NULL, 0, NULL, NULL) == 0, "rt thread create must fail");

   /* --- 9. interrupt state restored; already-masked state preserved ------------ */
   CHECK(fake_primask == 0, "PRIMASK not restored");
   CHECK(fake_reads_unmasked == 0, "%u counter reads with interrupts enabled", fake_reads_unmasked);
   fake_primask = 1;
   osal_get_monotonic_time(&a);
   (void)osal_f2838x_cm_ticks();
   CHECK(fake_primask == 1, "osal re-enabled interrupts that were disabled by the caller");
   fake_primask = 0;

#if OSAL_F2838X_CM_LOCK_BASEPRI
   /* --- 11. BASEPRI mutexes (cycle-interrupt build) ---------------------------- */
   {
      const uint32_t lk = OSAL_F2838X_CM_LOCK_BASEPRI;
      void *a = m[0], *b = m[1];
      uint32_t mis0 = osal_f2838x_cm_mutex_misuse(), k1, k2, w0;

      fake_vectactive = 0;
      fake_basepri = 0;
      /* thread mode: lock masks the interrupt, nesting over different
       * mutexes keeps it masked, the outermost unlock restores */
      osal_mutex_lock(a);
      CHECK(fake_basepri == lk, "thread lock: BASEPRI 0x%x, want 0x%x", fake_basepri, lk);
      osal_mutex_lock(b);
      CHECK(fake_basepri == lk, "nested lock: BASEPRI 0x%x", fake_basepri);
      osal_mutex_unlock(b);
      CHECK(fake_basepri == lk, "inner unlock unmasked the interrupt (BASEPRI 0x%x)", fake_basepri);
      osal_mutex_unlock(a);
      CHECK(fake_basepri == 0, "outermost unlock: BASEPRI 0x%x, want 0", fake_basepri);
      CHECK(osal_f2838x_cm_mutex_misuse() == mis0, "misuse counted for correct nesting");
      CHECK(((osal_mutext *)a)->depth == 0 && ((osal_mutext *)b)->depth == 0, "depth after unlock");

      /* the IPC counter read inside a locked section: PRIMASK used and
       * restored, BASEPRI untouched */
      osal_mutex_lock(a);
      w0 = fake_basepri_writes;
      osal_get_monotonic_time(&cur);
      CHECK(fake_basepri_writes == w0 && fake_basepri == lk && fake_primask == 0,
            "time read inside a lock changed BASEPRI / PRIMASK");
      osal_mutex_unlock(a);

      /* handler mode (the cycle interrupt): locks change nothing */
      fake_vectactive = 64;            /* INT_TIMER0 */
      w0 = fake_basepri_writes;
      osal_mutex_lock(a);
      osal_mutex_lock(b);
      osal_mutex_unlock(b);
      osal_mutex_unlock(a);
      CHECK(fake_basepri_writes == w0 && fake_basepri == 0, "handler-mode lock touched BASEPRI");
      CHECK(osal_f2838x_cm_mutex_misuse() == mis0, "handler-mode lock counted as misuse");
      fake_vectactive = 0;

      /* the interrupt finds a mutex held by thread mode = the lock did not
       * mask it (priority mismatch): counted */
      osal_mutex_lock(a);
      fake_vectactive = 64;
      osal_mutex_lock(a);
      osal_mutex_unlock(a);
      fake_vectactive = 0;
      osal_mutex_unlock(a);
      CHECK(osal_f2838x_cm_mutex_misuse() == mis0 + 1, "held mutex in handler mode not counted");
      CHECK(fake_basepri == 0, "BASEPRI after the handler-mode case: 0x%x", fake_basepri);

      /* the same mutex locked twice in thread mode: counted, still balanced */
      osal_mutex_lock(a);
      osal_mutex_lock(a);
      CHECK(osal_f2838x_cm_mutex_misuse() == mis0 + 2, "thread-mode re-lock not counted");
      osal_mutex_unlock(a);
      CHECK(fake_basepri == lk, "unmasked before the last unlock");
      osal_mutex_unlock(a);
      CHECK(fake_basepri == 0, "re-lock case left BASEPRI 0x%x", fake_basepri);

      /* a BASEPRI set by someone else is restored, a stricter one kept */
      fake_basepri = 0xE0;             /* masks only the lowest level */
      osal_mutex_lock(a);
      CHECK(fake_basepri == lk, "lock over BASEPRI 0xE0: 0x%x", fake_basepri);
      osal_mutex_unlock(a);
      CHECK(fake_basepri == 0xE0, "previous BASEPRI 0xE0 not restored: 0x%x", fake_basepri);
      if (lk > 0x20U)
      {
         fake_basepri = 0x20;          /* stricter than the lock */
         osal_mutex_lock(a);
         CHECK(fake_basepri == 0x20, "stricter BASEPRI loosened by the lock: 0x%x", fake_basepri);
         osal_mutex_unlock(a);
         CHECK(fake_basepri == 0x20, "stricter BASEPRI lost: 0x%x", fake_basepri);
      }
      fake_basepri = 0;

      /* the critical-section API of the MAC glue / app_isr_lock() nests */
      k1 = osal_f2838x_cm_irq_lock();
      CHECK(fake_basepri == lk && k1 == 0, "irq_lock: BASEPRI 0x%x key 0x%x", fake_basepri, k1);
      k2 = osal_f2838x_cm_irq_lock();
      osal_f2838x_cm_irq_unlock(k2);
      CHECK(fake_basepri == lk, "inner irq_unlock unmasked");
      osal_f2838x_cm_irq_unlock(k1);
      CHECK(fake_basepri == 0, "irq_unlock: BASEPRI 0x%x", fake_basepri);
      /* SOEM lock inside an irq_lock section and vice versa */
      k1 = osal_f2838x_cm_irq_lock();
      osal_mutex_lock(a);
      osal_mutex_unlock(a);
      CHECK(fake_basepri == lk, "mutex unlock inside irq_lock unmasked");
      osal_f2838x_cm_irq_unlock(k1);
      osal_mutex_lock(a);
      k1 = osal_f2838x_cm_irq_lock();
      osal_f2838x_cm_irq_unlock(k1);
      CHECK(fake_basepri == lk, "irq_unlock inside a mutex unmasked");
      osal_mutex_unlock(a);
      CHECK(fake_basepri == 0, "final BASEPRI 0x%x", fake_basepri);
      printf("basepri section: lock 0x%x, %u BASEPRI writes, misuse %u (2 deliberate)\n", lk,
             fake_basepri_writes, osal_f2838x_cm_mutex_misuse() - mis0);
   }
#endif

   /* --- 10. other rates: within 1 ns of the exact value ------------------------ */
   osal_f2838x_cm_set_counter_hz(125000000U);
   test_conversion(125000000U, 0);
   osal_f2838x_cm_set_counter_hz(190000000U);
   test_conversion(190000000U, 0);

   printf("test_osal: %" PRIu64 " counter reads, %d failure(s)\n", fake_reads, failures);
   return failures ? 1 : 0;
}
