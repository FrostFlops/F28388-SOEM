/*
 * ecat_isr_cm.c -- CM platform part of the cycle interrupt (APP_ISR=1).
 * See ecat_isr_cm.h. Only compiled into the targets ecat_cm_isr* (build/
 * targets.py); needs the port's BASEPRI mutexes and the interrupt-safe IPC
 * counter read of cm_time.c (CM_TIME_IRQ_SAFE=1), both set by the target.
 *
 * Status: run on hardware.
 */
#include <stdint.h>
#include "driverlib_cm.h"
#include "cm.h"
#include "osal.h"            /* time base, osal_f2838x_cm_irq_lock()      */
#include "ecat_ipc.h"        /* ECAT_SCOPE_PIN_*, ECAT_C1F_SCOPE_TO_CM     */
#include "cm_log.h"
#include "ecat_app.h"
#include "ecat_isr_cm.h"

#if !APP_ISR
#error "ecat_isr_cm.c belongs to the APP_ISR=1 targets only"
#endif
#if OSAL_F2838X_CM_LOCK_BASEPRI == 0
#error "APP_ISR needs the BASEPRI mutexes of the port (OSAL_F2838X_CM_LOCK_BASEPRI)"
#endif
#if !CM_TIME_IRQ_SAFE
#error "APP_ISR needs CM_TIME_IRQ_SAFE=1 (cm_common/cm_time.c)"
#endif

#define CYC_TIMER        CPUTIMER0_BASE
#define CYC_INT          INT_TIMER0
#define CYC_PRIO_LEVEL   ((uint32_t)OSAL_F2838X_CM_LOCK_BASEPRI >> 5)
/* longest single programming: keeps the ns -> tick product in 32 x 32 bits;
 * a longer delay fires early and is re-armed (ecat_app.c, isr_early) */
#define CYC_MAX_NS       30000000UL

volatile isr_cm_t g_isr_cm;

static uint32_t s_mul_q24;           /* timer ticks per ns, Q24           */
static uint32_t s_tpus;              /* IPC counter ticks per us          */

__interrupt void cm_cycle_isr(void);

/* the timer interrupt: one cycle.  The CPU timer reloads its period and
 * keeps counting after it fires; stop it first, so that an interrupt body
 * longer than the programmed delay (short cycles: at 125 us the body is
 * ~80 us and the delay ~45 us) does not leave a second, early interrupt
 * pending (seen on hardware as isr_early = one per cycle).
 * app_isr_arm() programs and restarts it. */
__interrupt void cm_cycle_isr(void)
{
   CPUTimer_stopTimer(CYC_TIMER);
   CPUTimer_clearOverflowFlag(CYC_TIMER);
   ecat_app_isr();
}

int app_isr_start(void)
{
   uint64_t t0, t1;
   uint32_t c0, c1, hz, meas, d;

   g_isr_cm.starts++;
   g_isr_cm.basepri_lock = (uint32_t)OSAL_F2838X_CM_LOCK_BASEPRI;
   g_isr_cm.prio_level = CYC_PRIO_LEVEL;
   s_tpus = osal_f2838x_cm_counter_hz() / 1000000U;
   if (s_tpus == 0U)
   {
      s_tpus = 200U;
   }

   /* free-running timer, prescaler 1: measure its rate against the IPC
    * counter for 2 ms (both from the 25 MHz input, via AUXPLL / SYSPLL) */
   Interrupt_disable(CYC_INT);
   CPUTimer_disableInterrupt(CYC_TIMER);
   CPUTimer_stopTimer(CYC_TIMER);
   CPUTimer_setPreScaler(CYC_TIMER, 0U);
   CPUTimer_setPeriod(CYC_TIMER, 0xFFFFFFFFUL);
   CPUTimer_setEmulationMode(CYC_TIMER, CPUTIMER_EMULATIONMODE_STOPAFTERNEXTDECREMENT);
   CPUTimer_startTimer(CYC_TIMER);
   t0 = osal_f2838x_cm_time_ns();
   c0 = CPUTimer_getTimerCount(CYC_TIMER);
   do
   {
      t1 = osal_f2838x_cm_time_ns();
   } while ((t1 - t0) < 2000000ULL);
   c1 = CPUTimer_getTimerCount(CYC_TIMER);
   CPUTimer_stopTimer(CYC_TIMER);
   meas = (uint32_t)((((uint64_t)(c0 - c1)) * 1000000000ULL) / (t1 - t0)); /* counts down */
   g_isr_cm.timer_hz_measured = meas;
   hz = CM_CLK_FREQ;
   d = (meas > hz) ? (meas - hz) : (hz - meas);
   if (d > (hz / 200U))
   {
      hz = meas;          /* more than 0.5 % off the nominal CMCLK: trust the measurement */
   }
   if ((hz < 10000000UL) || (hz > 400000000UL))
   {
      app_log("cycle interrupt: CPU timer 0 runs at %u Hz (implausible): not used", (unsigned)meas);
      return -1;
   }
   g_isr_cm.timer_hz = hz;
   s_mul_q24 = (uint32_t)((((uint64_t)hz) << 24) / 1000000000ULL);
   g_isr_cm.mul_q24 = s_mul_q24;

   /* interrupt: handler into the RAM vector table, priority = the level
    * the BASEPRI lock masks */
   CPUTimer_clearOverflowFlag(CYC_TIMER);
   Interrupt_unpend(CYC_INT);
   Interrupt_registerHandler(CYC_INT, &cm_cycle_isr);
   Interrupt_setPriority(CYC_INT, CYC_PRIO_LEVEL);
   g_isr_cm.prio_readback = Interrupt_getPriority(CYC_INT);
   g_isr_cm.vtor = HWREG(NVIC_BASE + NVIC_O_VTOR);
   CPUTimer_enableInterrupt(CYC_TIMER);
   Interrupt_enable(CYC_INT);
   /* global enable, as several TI CM examples do (e.g. ethernet_ex2): PRIMASK
    * is 0 after reset and the CM boot ROM sources do not mask interrupts,
    * so this is expected to change nothing; the previous state is recorded */
   g_isr_cm.primask_was_set = Interrupt_enableInProcessor() ? 1U : 0U;

   g_isr_cm.scope_owned = ((cm_log_cpu1_flags() & ECAT_C1F_SCOPE_TO_CM) != 0U) ? 1U : 0U;
   app_scope(APP_SCOPE_CYCLE, 0U);
   app_scope(APP_SCOPE_ISR, 0U);
   app_log("cycle interrupt: CPU timer 0 at %u Hz (measured %u), NVIC level %u (read back %u), "
           "BASEPRI lock 0x%02x, VTOR 0x%08x, PRIMASK was %u", (unsigned)hz, (unsigned)meas,
           (unsigned)CYC_PRIO_LEVEL, (unsigned)g_isr_cm.prio_readback, (unsigned)OSAL_F2838X_CM_LOCK_BASEPRI,
           (unsigned)g_isr_cm.vtor, (unsigned)g_isr_cm.primask_was_set);
   app_log("scope: GPIO%u = J2-7 high send..receive, GPIO%u = J2-3 high in the interrupt (GND J2-8 / J2-4): %s",
           (unsigned)ECAT_SCOPE_PIN_CYCLE, (unsigned)ECAT_SCOPE_PIN_ISR,
           g_isr_cm.scope_owned ? "pins handed over by CPU1"
                                : "NOT handed over by CPU1 (ecat_cpu1_esc_scope does it): no signal");
   return 0;
}

void app_isr_arm(uint64_t at_ns)
{
   uint64_t now = osal_f2838x_cm_time_ns();
   uint32_t d, ticks;

   if (at_ns <= (now + APP_ISR_MIN_ARM_NS))
   {
      d = APP_ISR_MIN_ARM_NS;
      g_isr_cm.arm_min++;
   }
   else if ((at_ns - now) > CYC_MAX_NS)
   {
      d = CYC_MAX_NS;
      g_isr_cm.arm_max++;
   }
   else
   {
      d = (uint32_t)(at_ns - now);
   }
   ticks = (uint32_t)((((uint64_t)d) * s_mul_q24) >> 24);
   if (ticks < 2U)
   {
      ticks = 2U;
   }
   /* the timer counts PRD .. 0 and interrupts on the next tick: PRD + 1
    * ticks; startTimer() reloads TIM from PRD and runs it */
   CPUTimer_setPeriod(CYC_TIMER, ticks - 1U);
   CPUTimer_startTimer(CYC_TIMER);
   g_isr_cm.arms++;
   g_isr_cm.last_ticks = ticks;
}

void app_isr_stop(void)
{
   Interrupt_disable(CYC_INT);
   CPUTimer_disableInterrupt(CYC_TIMER);
   CPUTimer_stopTimer(CYC_TIMER);
   CPUTimer_clearOverflowFlag(CYC_TIMER);
   Interrupt_unpend(CYC_INT);
   app_scope(APP_SCOPE_CYCLE, 0U);
   app_scope(APP_SCOPE_ISR, 0U);
   g_isr_cm.stops++;
}

uint32_t app_isr_lock(void)
{
   return osal_f2838x_cm_irq_lock();
}

void app_isr_unlock(uint32_t key)
{
   osal_f2838x_cm_irq_unlock(key);
}

void app_isr_spin(uint64_t until_ns)
{
   uint64_t now = osal_f2838x_cm_time_ns(), end;
   uint32_t d;

   if (now >= until_ns)
   {
      return;
   }
   d = ((until_ns - now) > 1000000ULL) ? 1000000UL : (uint32_t)(until_ns - now);
   /* on the raw counter: one read is a few cycles, the ns conversion is not */
   end = osal_f2838x_cm_ticks() + (uint64_t)((d * s_tpus) / 1000U);
   while (osal_f2838x_cm_ticks() < end)
   {
   }
}

void app_scope(uint32_t point, uint32_t level)
{
   if (point == APP_SCOPE_CYCLE)
   {
      GPIO_writePin(ECAT_SCOPE_PIN_CYCLE, level);
   }
   else
   {
      GPIO_writePin(ECAT_SCOPE_PIN_ISR, level);
   }
}

void isr_cm_summary(void)
{
   cm_logf("isr summary: cycles %u interrupts %u (early %u late %u) overruns %u | entry %u..%u start %u..%u "
           "isr %u..%u (avg %u) ns | timer %u Hz arms %u (min %u max %u) | checks %u win-timeouts %u | "
           "scope %s | rx limit %u us/frame x %u frame(s), clamped %u | log dropped %u",
           (unsigned)g_ecat.cycles, (unsigned)g_ecat.isr_calls, (unsigned)g_ecat.isr_early,
           (unsigned)g_ecat.isr_late, (unsigned)g_ecat.overruns, (unsigned)g_ecat.isr_entry_min,
           (unsigned)g_ecat.isr_entry_max, (unsigned)g_ecat.lat_min, (unsigned)g_ecat.lat_max,
           (unsigned)g_ecat.isr_time_min, (unsigned)g_ecat.isr_time_max,
           (unsigned)((g_ecat.cycles != 0U) ? (g_ecat.isr_time_sum / g_ecat.cycles) : 0U),
           (unsigned)g_isr_cm.timer_hz, (unsigned)g_isr_cm.arms, (unsigned)g_isr_cm.arm_min,
           (unsigned)g_isr_cm.arm_max, (unsigned)g_ecat.isr_checks_req, (unsigned)g_ecat.win_timeouts,
           g_isr_cm.scope_owned ? "on" : "off", (unsigned)g_ecat.isr_rx_max_us, (unsigned)g_ecat.isr_frames,
           (unsigned)g_ecat.isr_rx_clamped, (unsigned)ecat_cm_log.dropped);
}
