/*
 * cm_time.c -- CM time base from the IPC free-running counter (SYSCLK).
 */
#include <stdint.h>
#include "driverlib_cm.h"
#include "cm_time.h"

static uint32_t s_tpus = 200U;        /* ticks per microsecond            */
static uint64_t s_t0;

void cm_time_init(uint32_t sysclk_hz)
{
    uint32_t tpus = sysclk_hz / 1000000UL;

    s_tpus = ((tpus >= 10U) && (tpus <= 400U)) ? tpus : 200U;
    s_t0   = cm_ticks();
}

uint64_t cm_ticks(void)
{
    /* Reading COUNTERL latches COUNTERH (driverlib_cm/ipc.h:712-716). */
#if CM_TIME_IRQ_SAFE
    /* Images with an interrupt that also reads the counter (APP_ISR=1): an
     * interrupt between the two reads would re-latch COUNTERH and could
     * pair an old low word with a newer high word (+2^32 ticks = 21 s).
     * Mask interrupts around the read, as the SOEM port's osal does. */
    uint64_t t;
    uint32_t pm = CPU_setPRIMASK();

    t = IPC_getCounter(IPC_CM_L_CPU1_R);
    if(0U == pm)
    {
        (void)CPU_clearPRIMASK();
    }
    return(t);
#else
    return(IPC_getCounter(IPC_CM_L_CPU1_R));
#endif
}

uint32_t cm_ticks_per_us(void)
{
    return(s_tpus);
}

uint64_t cm_ticks_to_ns(uint64_t ticks)
{
    if(200U == s_tpus)
    {
        return(ticks * 5ULL);
    }
    return((ticks * 1000ULL) / (uint64_t)s_tpus);
}

uint64_t cm_time_us(void)
{
    return((cm_ticks() - s_t0) / (uint64_t)s_tpus);
}

uint32_t cm_time_ms(void)
{
    return((uint32_t)(cm_time_us() / 1000ULL));
}

void cm_delay_us(uint32_t us)
{
    uint64_t end = cm_ticks() + ((uint64_t)us * (uint64_t)s_tpus);

    while(cm_ticks() < end)
    {
    }
}
