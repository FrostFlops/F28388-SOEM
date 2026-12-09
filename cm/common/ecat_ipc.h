/*
 * ecat_ipc.h -- data shared between the CPU1 companion and the CM image
 *               through the F2838x message RAMs (MSGRAM).
 *
 * Included by BOTH cores:
 *   - CPU1 (C28x, cl2000): CHAR_BIT == 16, sizeof() counts 16-bit words,
 *     there is no 8-bit type.
 *   - CM   (Cortex-M4, armcl): ordinary byte-addressed target.
 * Every field is a 32-bit word so that the layout (byte offsets) is the same
 * on both cores. The log ring is accessed as bytes on the CM and as 16-bit
 * words (low byte first, little endian on both cores) on CPU1.
 *
 * Placement: each object has its own section, bound to the START of the
 * message RAM by our extra linker command files in cm/link/:
 *   ecat_c1_to_cm  : section "ecat_ipc_c1"   CPU1 0x039000 (word address)
 *                                            CM   0x20080000 (byte address)
 *                    -> written by CPU1 only, read by CM.
 *   ecat_cm_log    : section "ecat_ipc_log"  CM   0x20082000
 *                                            CPU1 0x038000
 *                    -> written by CM only, read by CPU1 / a debugger.
 * Addresses: driverlib{,_cm}/inc/hw_memmap.h (CPUXTOCMMSGRAM0_BASE 0x39000,
 * CMTOCPUXMSGRAM0_BASE 0x38000, CPU1TOCMMSGRAM0_BASE 0x20080000,
 * CMTOCPU1MSGRAM0_BASE 0x20082000). The C2000Ware section names
 * MSGRAM_CPU_TO_CM / MSGRAM_CPU1_TO_CM etc. are NOT used: driverlib's ipc.obj
 * (pulled in by IPC_getCounter()) puts its own message queues there, which
 * moved our block to a different offset on each core (found by the build's
 * symbol check). build.py verifies both addresses in each .map file.
 *
 * CPU1TOCMMSGRAM1 (0x20080800) is used by the CM boot ROM for IPC-copy boot
 * (boot_rom/.../cmbootrom.h:118), so only MSGRAM0 is used here.
 */
#ifndef ECAT_IPC_H
#define ECAT_IPC_H

#include <stdint.h>

#define ECAT_IPC_VERSION        1UL

#define ECAT_C1_MAGIC           0x43314F4BUL   /* "C1OK" */
#define ECAT_LOG_MAGIC          0x434D4C47UL   /* "CMLG" */

/* Log ring payload size in BYTES. Must be a power of two. */
#define ECAT_LOG_RING_BYTES     1024UL

/* ecat_c1_to_cm_t.flags: what CPU1 has done before booting the CM */
#define ECAT_C1F_ENETCLK        0x0001UL  /* SysCtl_setEnetClk(DIV_2, SYSPLL) */
#define ECAT_C1F_MII_PINMUX     0x0002UL  /* 17 MII/MDIO pins muxed to ENET    */
#define ECAT_C1F_PHY_RELEASED   0x0004UL  /* GPIO108 PWDN=1, GPIO119 RESET_N=1 */
#define ECAT_C1F_PHY_RST_PULSE  0x0008UL  /* RESET_N was pulsed low first      */
#define ECAT_C1F_LED2_TO_CM     0x0010UL  /* GPIO34 (LED2) owned by the CM     */
#define ECAT_C1F_LOG_PUMP       0x0020UL  /* CPU1 forwards ecat_cm_log to SCIA */
#define ECAT_C1F_MII_QUAL_ASYNC 0x0040UL  /* MII inputs set to GPIO_QUAL_ASYNC */
#define ECAT_C1F_SCOPE_TO_CM    0x0080UL  /* scope pins (below) owned by the CM */

/* Oscilloscope test points of the cyclic-interrupt master (CM image
 * ecat_cm_isr*, cm_slaveinfo/ecat_isr_cm.c), handed to the CM by CPU1
 * images built with ECAT_CPU1_SCOPE_PINS=1 (target ecat_cpu1_esc_scope).
 * Both are on the controlCARD's own 2 x 5 pin, 2 mm "FSI Header" J2
 * (Samtec TMM-105-01-T-D, populated): GPIO27 = J2 pin 7 (FSI-TXCLK),
 * GPIO9 = J2 pin 3 (FSI-RXCLK); GND on J2 pins 4 and 8, i.e. directly
 * across from pins 3 and 7 (schematic MCU063B(003), sheet "Support",
 * C2000Ware boards/controlCARDs/TMDSCNCD28388D/Rev.B). Each also goes to
 * the HSEC edge connector through a 0 ohm resistor (R27, R23). */
#define ECAT_SCOPE_PIN_CYCLE    27U       /* J2-7: high from the send to the end of the receive */
#define ECAT_SCOPE_PIN_ISR      9U        /* J2-3: high while the cycle interrupt runs */

/* ecat_c1_to_cm_t.cm_bootmode (what CPU1 passed to Device_bootCM) */
#define ECAT_CM_BOOT_S0RAM      1UL
#define ECAT_CM_BOOT_FLASH0     2UL

typedef struct
{
    uint32_t magic;          /* ECAT_C1_MAGIC, written LAST by CPU1          */
    uint32_t version;        /* ECAT_IPC_VERSION                              */
    uint32_t flags;          /* ECAT_C1F_*                                    */
    uint32_t sysclk_hz;      /* DEVICE_SYSCLK_FREQ (also IPC counter rate)    */
    uint32_t cmclk_hz;       /* DEVICE_AUXCLK_FREQ / CMCLK divider 1          */
    uint32_t enetclk_hz;     /* PTP reference clock (SYSPLL / 2)              */
    uint32_t log_baud;       /* SCIA baud rate used by the log pump           */
    uint32_t cm_bootmode;    /* ECAT_CM_BOOT_*                                */
    uint32_t nonce;          /* low 32 bits of the IPC counter at CPU1 start  */
    uint32_t heartbeat;      /* incremented by the CPU1 main loop (~2 Hz)     */
    uint32_t log_tail;       /* bytes of ecat_cm_log consumed by CPU1         */
    uint32_t reserved[5];
} ecat_c1_to_cm_t;           /* 64 bytes */

typedef struct
{
    uint32_t magic;          /* ECAT_LOG_MAGIC, written by the CM at start    */
    uint32_t version;        /* ECAT_IPC_VERSION                              */
    uint32_t size;           /* ECAT_LOG_RING_BYTES                           */
    uint32_t nonce_seen;     /* copy of ecat_c1_to_cm.nonce (0: no CPU1)      */
    uint32_t head;           /* total bytes ever written (wraps at 2^32)      */
    uint32_t dropped;        /* bytes dropped because the ring was full       */
    uint32_t cm_state;       /* coarse CM application state (app-defined)     */
    uint32_t cm_heartbeat;   /* incremented by the CM main loop               */
#if defined(__TMS320C28XX__)
    uint16_t data[ECAT_LOG_RING_BYTES / 2UL];   /* byte k = (data[k/2] >> 8*(k&1)) & 0xFF */
#else
    uint8_t  data[ECAT_LOG_RING_BYTES];
#endif
} ecat_cm_log_t;             /* 32 + 1024 bytes */

/* Layout checks (sizeof counts 16-bit words on C28x). */
#if defined(__TMS320C28XX__)
#define ECAT_SIZEOF_BYTES(t)    (sizeof(t) * 2UL)
#else
#define ECAT_SIZEOF_BYTES(t)    (sizeof(t))
#endif
typedef char ecat_ipc_check_c1[(ECAT_SIZEOF_BYTES(ecat_c1_to_cm_t) == 64UL) ? 1 : -1];
typedef char ecat_ipc_check_log[(ECAT_SIZEOF_BYTES(ecat_cm_log_t) ==
                                 (32UL + ECAT_LOG_RING_BYTES)) ? 1 : -1];
typedef char ecat_ipc_check_pow2[((ECAT_LOG_RING_BYTES & (ECAT_LOG_RING_BYTES - 1UL)) == 0UL) ? 1 : -1];

/* Defined once per core: cm/cpu1/ecat_cpu1.c (CPU1), cm/cm_common/cm_log.c (CM). */
extern volatile ecat_c1_to_cm_t ecat_c1_to_cm;
extern volatile ecat_cm_log_t   ecat_cm_log;

/* Expected link addresses (checked by build.py against the .map files). */
#define ECAT_CM_ADDR_C1_TO_CM   0x20080000UL
#define ECAT_CM_ADDR_LOG        0x20082000UL
#define ECAT_C1_ADDR_C1_TO_CM   0x00039000UL
#define ECAT_C1_ADDR_LOG        0x00038000UL

/* The process-data targets (ecat_cm_pd / ecat_cpu1_esc_pd) add two more
 * blocks, common/ecat_pd_ipc.h: CPU1 -> CM at CM 0x20080400 / CPU1 0x039200
 * (second KB of MSGRAM0, still not MSGRAM1) and CM -> CPU1 in
 * CMTOCPU1MSGRAM1 (CM 0x20082800 / CPU1 0x038400). */

#endif /* ECAT_IPC_H */
