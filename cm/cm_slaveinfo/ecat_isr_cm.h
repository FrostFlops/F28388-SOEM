/*
 * ecat_isr_cm.h -- CM platform part of the cycle interrupt (APP_ISR=1,
 * targets ecat_cm_isr / ecat_cm_isr_dc): CM CPU timer 0 + NVIC and the
 * hooks app_isr_* / app_scope() of ecat_app.h. The cycle itself is
 * ecat_app_isr() in ecat_app.c (platform independent).
 *
 * Timing model (all on the IPC counter time base of the SOEM port, ns):
 *   ecat_app.c gives every interrupt an absolute time (deadline minus
 *   APP_ISR_SPIN_US); app_isr_arm() converts "that time - now" into CPU
 *   timer ticks (CMCLK, 125 MHz with the C2000Ware 26.02 defaults) and
 *   restarts the timer with that period. Every programming is relative to
 *   a fresh "now", so errors do not accumulate: the grid stays the one of
 *   the polled loop (and of the DC PI, which moves the deadline).
 *   app_isr_spin() then waits on the raw IPC counter until the deadline.
 *
 * Priority: NVIC level = OSAL_F2838X_CM_LOCK_BASEPRI >> 5 (level 1 with the
 * default 0x20), so the SOEM mutexes of the port (BASEPRI) and
 * app_isr_lock() mask exactly this interrupt and nothing else is masked.
 * Vector table: Interrupt_registerHandler() copies the active table
 * (vectorTableFlash, which cm_soem_flash.cmd puts in C0RAM) to
 * vectorTableRAM (.vtable, also C0RAM) and points VTOR there
 * (driverlib_cm interrupt.c:488-527); build.py checks both are in C0RAM.
 *
 * Scope test points (common/ecat_ipc.h): GPIO27 = J2-7 high from the send
 * to the end of the receive, GPIO9 = J2-3 high while the interrupt runs.
 * They only reach the pins if CPU1 handed them to the CM
 * (ECAT_C1F_SCOPE_TO_CM, CPU1 target ecat_cpu1_esc_scope); otherwise the
 * writes go to the CM's own GPIO data registers and have no effect.
 *
 * Status: run on hardware (hw/run4 RESULTS.md, s4-s7).
 */
#ifndef ECAT_ISR_CM_H
#define ECAT_ISR_CM_H

#include <stdint.h>

typedef struct
{
   uint32_t timer_hz;            /* used for the conversion                 */
   uint32_t timer_hz_measured;   /* against the IPC counter at start-up     */
   uint32_t mul_q24;             /* timer ticks per ns, Q24                 */
   uint32_t prio_level;          /* NVIC priority level programmed          */
   uint32_t prio_readback;       /* Interrupt_getPriority()                 */
   uint32_t basepri_lock;        /* OSAL_F2838X_CM_LOCK_BASEPRI             */
   uint32_t vtor;                /* VTOR after the handler was registered   */
   uint32_t primask_was_set;     /* 1: interrupts were globally off before  */
   uint32_t scope_owned;         /* 1: CPU1 set ECAT_C1F_SCOPE_TO_CM        */
   uint32_t arms;                /* timer programmings                      */
   uint32_t arm_min;             /* ... clamped to APP_ISR_MIN_ARM_NS       */
   uint32_t arm_max;             /* ... clamped to the longest delay        */
   uint32_t last_ticks;
   uint32_t starts, stops;
} isr_cm_t;

extern volatile isr_cm_t g_isr_cm;

/* one summary line (main_cm.c, at the end) */
void isr_cm_summary(void);

#endif /* ECAT_ISR_CM_H */
