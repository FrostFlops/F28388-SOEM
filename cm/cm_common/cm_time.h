/*
 * cm_time.h -- CM time base from the F2838x IPC free-running counter.
 *
 * The 64-bit IPC counter (IPC_getCounter(), driverlib_cm/ipc.h:708-722) is
 * shared by CPU1 and the CM and runs at SYSCLK (200 MHz with the C2000Ware
 * 26.02 25 MHz defaults; E:/C2000/README.md: "c2k clock" measured SYSCLK
 * with this counter). It needs no initialisation, never wraps in practice
 * and gives CPU1 and CM log timestamps on one time axis.
 */
#ifndef CM_TIME_H
#define CM_TIME_H

#include <stdint.h>

void     cm_time_init(uint32_t sysclk_hz);   /* 0 -> 200 MHz default     */
uint64_t cm_ticks(void);                     /* raw IPC counter          */
uint32_t cm_ticks_per_us(void);
uint64_t cm_ticks_to_ns(uint64_t ticks);
uint64_t cm_time_us(void);                   /* since cm_time_init()     */
uint32_t cm_time_ms(void);                   /* since cm_time_init()     */
void     cm_delay_us(uint32_t us);           /* busy wait on the counter */

#endif /* CM_TIME_H */
