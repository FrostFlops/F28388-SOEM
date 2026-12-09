/*
 * 02_soem_probe / port_bm : the small board interface the bare-metal SOEM
 * port expects. A real implementation would sit on the C2000Ware CM driverlib
 * (CPUTIMER for time, EMAC driver for frames). RESEARCH PROBE ONLY.
 */
#ifndef ECBM_HAL_H
#define ECBM_HAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Monotonic microseconds since boot, 64-bit, must never go backwards.
 * Suggested: CM CPUTIMER1 prescaled to 1 MHz (125 MHz / 125), 32-bit down
 * counter extended to 64 bit in software (wraps every ~71.6 min). */
uint64_t ecbm_hal_time_us(void);

/* Called repeatedly while SOEM busy-waits (osal_usleep / monotonic_sleep).
 * May service the EMAC RX ring, a watchdog, or a "cyclic task" hook. */
void ecbm_hal_idle(void);

/* Bring up EMAC + PHY for raw L2 frames. Must receive frames with any
 * destination MAC (EtherCAT returns broadcast DA ff:ff:ff:ff:ff:ff and a
 * modified SA), i.e. broadcast accept (or promiscuous). 0 = OK. */
int ecbm_hal_mac_init(const uint8_t mac[6]);
void ecbm_hal_mac_close(void);

/* Queue one complete Ethernet frame (DA..payload, no FCS; the MAC pads to
 * 60 bytes and appends the CRC). Must COPY the data (SOEM reuses txbuf[idx]
 * immediately for retries). Non-blocking. Returns len, or -1 on failure. */
int ecbm_hal_mac_send(const void *frame, int len);

/* Non-blocking: copy at most maxlen bytes of ONE received frame into buf.
 * Returns its length (>0), or 0 if nothing is pending. FCS not included. */
int ecbm_hal_mac_recv(void *buf, int maxlen);

#ifdef __cplusplus
}
#endif

#endif
