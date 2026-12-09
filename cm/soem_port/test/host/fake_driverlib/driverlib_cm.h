/*
 * TEST ONLY: stand-in for C2000Ware's driverlib_cm.h, so that
 * soem_port/osal/f2838x_cm/osal.c can be unit-tested on a host. Provides
 * exactly what osal.c uses: IPC_getCounter() and CPU_set/clearPRIMASK(),
 * backed by variables the test controls, the active-exception query of the
 * mutex misuse check and, for OSAL_F2838X_CM_LOCK_BASEPRI builds, BASEPRI.
 */
#ifndef FAKE_DRIVERLIB_CM_H
#define FAKE_DRIVERLIB_CM_H

#include <stdint.h>

typedef enum
{
   IPC_CM_L_CPU1_R,
   IPC_CM_L_CPU2_R
} IPC_Type_t;

extern uint64_t fake_counter;        /* value returned by the next read      */
extern uint64_t fake_counter_step;   /* added after every read               */
extern uint32_t fake_primask;        /* 1 = interrupts masked                */
extern uint32_t fake_reads_unmasked; /* counter reads with interrupts enabled */
extern uint64_t fake_reads;

static inline uint64_t IPC_getCounter(IPC_Type_t t)
{
   uint64_t v = fake_counter;
   (void)t;
   if (fake_primask == 0U)
   {
      fake_reads_unmasked++;
   }
   fake_counter += fake_counter_step;
   fake_reads++;
   return v;
}

static inline uint32_t CPU_setPRIMASK(void)
{
   uint32_t p = fake_primask;
   fake_primask = 1U;
   return p;
}

static inline uint32_t CPU_clearPRIMASK(void)
{
   uint32_t p = fake_primask;
   fake_primask = 0U;
   return p;
}

/* osal.c: the active exception number (0 = thread mode); the test sets it
 * to simulate the cycle interrupt (OSAL_F2838X_CM_LOCK_BASEPRI builds) */
extern uint32_t fake_vectactive;
#define OSAL_F2838X_CM_ACTIVE_EXCEPTION() (fake_vectactive)

/* TI Arm intrinsic (driverlib_cm cpu.h): write BASEPRI, return the old value */
extern uint32_t fake_basepri;
extern uint32_t fake_basepri_writes;
static inline uint32_t _set_interrupt_priority(uint32_t p)
{
   uint32_t o = fake_basepri;
   fake_basepri = p & 0xFFU;
   fake_basepri_writes++;
   return o;
}

#endif
