/*
 * cm_log.h -- CM text log.
 *
 * Why not a CM UART: on the TMDSCNCD28388D the XDS100v2 virtual COM port
 * (FTDI, behind the isolator) is wired to MCU GPIO28 (FTDI TX -> MCU RX)
 * and GPIO29 (MCU TX -> FTDI RX) (schematic sheet "Emulation", S1:A pos. 2;
 * SPRUIL8B 5.1 / switch table; C2000Ware device.h:97-100). GPIO28/29 only
 * offer SCIA (C28x) in their pin mux (driverlib/pin_map.h:338-359); the CM
 * UART0 (UARTA) exists only on GPIO42/43 (= USB D-/D+ on this card) and
 * GPIO84/85 (HSEC pins, no on-card USB-serial) (pin_map.h:483-489, 864-872).
 *
 * So the CM writes its log into a ring in the CM->CPU1 message RAM
 * (ecat_cm_log, see common/ecat_ipc.h); CPU1 forwards it to SCIA (COM port
 * of the XDS100v2). A debugger can read the same ring directly
 * (CM 0x20082000 / CPU1 0x038000) even when CPU1 is not forwarding.
 *
 * cm_logf() supports %% %c %s %d %i %u %x %X %p, flags '-' '0', a field
 * width, and the length modifiers l (32-bit) and ll (64-bit). No floats.
 * It appends "\n" and prefixes "CM <sec>.<ms> ".
 */
#ifndef CM_LOG_H
#define CM_LOG_H

#include <stdint.h>
#include <stdarg.h>

void     cm_log_init(void);
void     cm_log_write(const char *s, uint32_t n);
void     cm_logf(const char *fmt, ...);
void     cm_vlogf(const char *fmt, va_list ap);
uint32_t cm_log_pending(void);               /* bytes CPU1 has not read yet */
uint32_t cm_vsnprintf(char *buf, uint32_t size, const char *fmt, va_list ap);
uint32_t cm_snprintf(char *buf, uint32_t size, const char *fmt, ...);
void     cm_log_set_state(uint32_t state);   /* mirrored for CPU1 / debugger */
void     cm_log_heartbeat(void);
int      cm_log_cpu1_present(void);          /* magic + version only: the   */
                                             /* block may be stale (NOINIT) */
uint32_t cm_log_cpu1_flags(void);
uint32_t cm_log_cpu1_sysclk(void);
/* 1 if CPU1's heartbeat (~2 Hz) advances within timeout_ms (bounded by CPU
 * cycles), i.e. the companion that wrote the block is running now. Also
 * turns the log pump on (LOG_PUMP, log_tail, nonce) on success. */
int      cm_log_cpu1_alive(uint32_t timeout_ms);
/* Everything the EMAC needs from CPU1, in order: block present, heartbeat
 * advancing (cm_log_cpu1_alive), required flags set, CMCLK / ENETCLK equal
 * to the values this image was built for, SYSCLK plausible. Returns NULL if
 * the EMAC may be touched, otherwise the reason. */
const char *cm_log_cpu1_check(uint32_t required_flags, uint32_t cmclk_hz,
                              uint32_t enetclk_hz, uint32_t timeout_ms);

#endif /* CM_LOG_H */
