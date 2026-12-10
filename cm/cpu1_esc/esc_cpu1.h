/*
 * esc_cpu1.h -- bring up the F2838x on-chip EtherCAT slave controller (ESC)
 * on CPU1 while the CM runs an EtherCAT master on its EMAC (J4).
 *
 * Test topology on the TMDSCNCD28388D: J4 (CM EMAC, master) is cabled
 * directly to J5 (ESC port 0, slave); J6 (port 1) is left open, so the ESC
 * loops every frame back out of port 0.
 *
 * What this adds on top of C2000Ware's ethercat_slave_cpu1_hal.c
 * ESC_initHW() (whose pin list it follows):
 *   - ECAT clock from SYSPLL/2 = 100 MHz (as f2838x_cpu1_allocate_ecat_to_cm
 *     does).  ESC_initHW() instead reprograms AUXPLL to 500 MHz, and AUXPLL
 *     is the CM's clock source (Device_init: AUXPLL 125 MHz, CMCLK = AUX/1),
 *     so calling it would push the CM far out of spec.
 *   - no Device_init / PLL / PIE / interrupt setup: the caller owns those.
 *   - a blank or invalid SII EEPROM is not an error here.  The ESC still
 *     answers register reads/writes, and the master can write the EEPROM
 *     through registers 0x0502-0x050F (Beckhoff ESC datasheet sec. I).
 *   - optional PDI emulation (ESCSS MISC_CONFIG.PDI_EMULATION): AL Status
 *     then follows AL Control, so a master can walk INIT->PREOP->SAFEOP->OP
 *     without any slave stack running on this chip.
 *
 * Register access: ESC byte address A is CPU1 word address 0x50000 + A/2.
 */
#ifndef ESC_CPU1_H
#define ESC_CPU1_H

#include <stdint.h>

#define ESC_CPU1_BASE            0x50000UL

/* esc_cpu1_init() result flags */
#define ESC_CPU1_F_CLOCKED       0x0001U   /* ECAT clock on, ESC out of reset   */
#define ESC_CPU1_F_MEM_INIT      0x0002U   /* ESCSS memory init done            */
#define ESC_CPU1_F_EEPROM_OK     0x0004U   /* DL status bit0: EEPROM loaded     */
#define ESC_CPU1_F_PDI_EMU       0x0008U   /* PDI emulation enabled             */
#define ESC_CPU1_F_EMU_FAILED    0x0010U   /* PDI emulation requested, refused  */

/* Snapshot of the ESC registers most useful while bringing up a master;
 * refreshed by esc_cpu1_poll(), meant to be read with the debugger. */
typedef struct
{
    uint16_t flags;          /* esc_cpu1_init() result                       */
    uint16_t type_rev;       /* 0x0000/0x0001                                */
    uint16_t station_addr;   /* 0x0010 configured station address            */
    uint16_t dl_control_lo;  /* 0x0100                                       */
    uint16_t dl_status;      /* 0x0110: bit4 link P0, bit9 comm P0, bit0 EEPROM */
    uint16_t al_control;     /* 0x0120                                       */
    uint16_t al_status;      /* 0x0130                                       */
    uint16_t al_status_code; /* 0x0134                                       */
    uint16_t pdi_control;    /* 0x0140 (lo = PDI type, hi = ESC config)      */
    uint16_t eeprom_cs;      /* 0x0502 EEPROM control/status                 */
    uint16_t rx_err_p0;      /* 0x0300 invalid frame / RX error, port 0      */
    uint16_t lost_link_p0;   /* 0x0310 (lo) lost link counter port 0         */
    uint32_t polls;          /* number of esc_cpu1_poll() calls              */
    uint32_t al_changes;     /* AL status changes seen                       */
    /* process-data echo (ESC_CPU1_ECHO): see esc_cpu1_poll() */
    uint32_t echo_writes;    /* input buffers written                        */
    uint16_t echo_out[4];    /* first words of the last SM0 (outputs) buffer */
    uint16_t echo_in[4];     /* first words of the last SM1 (inputs) buffer  */
    uint16_t sm0_len;        /* SM0 / SM1 lengths seen when echoing (bytes)  */
    uint16_t sm1_len;
    /* echo trigger (ESC_CPU1_ECHO_TRIG), see below */
    uint16_t trig;           /* ESC_CPU1_TRIG_* compiled in                  */
    uint16_t sync0_live;     /* 1: SYNC0 interrupts arriving (TRIG_SYNC0)    */
    uint32_t irq_pdi;        /* INT_ECAT entries                             */
    uint32_t irq_pdi_noirq;  /* ... of them without IRQ in ESCSS INTR_MIS    */
    uint32_t irq_sync0;      /* INT_ECATSYNC0 entries                        */
    uint32_t echo_irq;       /* echoes done in an interrupt                  */
    uint32_t echo_rescue;    /* main loop: SM0 event pending, no interrupt   */
    uint32_t echo_freerun;   /* main loop: no interrupt echo for a while     */
    uint32_t echo_isr_max;   /* longest interrupt echo, IPC counter ticks    */
    uint32_t mask_changes;   /* AL event mask switches (TRIG_SYNC0)          */
    uint32_t sm0_skipped;    /* SM0 buffers consumed but not echoable        */
    uint32_t test_resets;    /* esc_cpu1_test_reset() calls                  */
} esc_cpu1_state_t;

/* What starts an echo.
 *   ESC_CPU1_TRIG_POLL  0: esc_cpu1_poll() (~1 ms main loop, not tied to the
 *                          master: the counter steps 0 or 2 times in some
 *                          cycles and the echo lags 1 or 2 cycles).
 *   ESC_CPU1_TRIG_SM    1: "SM-synchronous": PDI interrupt (INT_ECAT) on the
 *                          SM0 write event, i.e. once per master frame that
 *                          writes the outputs.  Needs SM0 control bit 5
 *                          ("interrupt in AL Event Request"); the test SII
 *                          has 0x24.  AL Event Mask 0x0204 = 0x0100.
 *   ESC_CPU1_TRIG_SYNC0 2: "DC-synchronous": INT_ECATSYNC0 while the master
 *                          runs SYNC0 on this slave, SM-synchronous otherwise
 *                          (the main loop switches 0x0204 between 0 and
 *                          0x0100).  The test SII has SYNC pulse length 0
 *                          (acknowledge mode), so the interrupt reads 0x098E.
 * With 1 and 2 the main loop still covers two cases: an SM0 event left
 * pending with no interrupt for 2 ms (echo_rescue), and no interrupt echo
 * for ESC_CPU1_FREERUN_MS while SM1 is active, e.g. a master that does not
 * write the outputs (echo_freerun, then every ~1 ms like TRIG_POLL). */
#define ESC_CPU1_TRIG_POLL       0U
#define ESC_CPU1_TRIG_SM         1U
#define ESC_CPU1_TRIG_SYNC0      2U
#ifndef ESC_CPU1_ECHO_TRIG
#define ESC_CPU1_ECHO_TRIG       ESC_CPU1_TRIG_SYNC0
#endif
#ifndef ESC_CPU1_FREERUN_MS
#define ESC_CPU1_FREERUN_MS      10U
#endif
/* TRIG_SYNC0: SYNC0 counts as running while its interrupt came within this
 * many main-loop ms (~1 ms each).  Must exceed the SYNC0 cycle: the default
 * suits cycles up to ~2 ms; raise it for slower SYNC0. */
#ifndef ESC_CPU1_SYNC0_LIVE_MS
#define ESC_CPU1_SYNC0_LIVE_MS   3U
#endif

/* Process-data echo, default on.  A 3-buffer SyncManager read by the master
 * only counts in the working counter once the PDI side has written it
 * (Beckhoff ESC datasheet sec. I 8.7: "has to be written first"), so without
 * this the inputs never count and an LRW gets WKC 2 instead of 3.  When SM1
 * is active, esc_cpu1_poll() reads the whole SM0 (outputs) buffer and writes
 * the whole SM1 (inputs) buffer: word 0 = running counter, words 1.. = the
 * output words.  This makes the chip an "echo" slave without any slave stack. */
#ifndef ESC_CPU1_ECHO
#define ESC_CPU1_ECHO 1
#endif

extern volatile esc_cpu1_state_t g_esc;

/* Pinmux, ECAT clock (SYSPLL/2), EEPROM size, reset release, memory init.
 * Call after Device_init() and Device_initGPIO().  pdi_emulation != 0
 * enables PDI emulation before the ESC leaves reset. */
uint16_t esc_cpu1_init(uint16_t pdi_emulation);

/* Refresh g_esc (cheap: a dozen 16-bit reads); with ESC_CPU1_TRIG_POLL it
 * also does the echo, otherwise only the rescue / free-run cases above.
 * Call every ~1 ms. */
void esc_cpu1_poll(void);

/* Register and enable the echo interrupts (ESC_CPU1_TRIG_SM / _SYNC0).
 * Call after Interrupt_initModule() / Interrupt_initVectorTable() and
 * esc_cpu1_init(); returns the trigger in use. */
uint16_t esc_cpu1_start_irq(void);

/* Test only: emulate a power cycle of this slave while the master runs.
 * Masks the echo interrupts, repeats esc_cpu1_init() (ESC and PHY reset,
 * SII reload: AL state INIT, station address, SyncManagers, FMMUs and DC
 * settings are gone) and esc_cpu1_start_irq().  Returns the init flags. */
uint16_t esc_cpu1_test_reset(uint16_t pdi_emulation);

uint16_t esc_cpu1_read16(uint16_t esc_addr);
void     esc_cpu1_write16(uint16_t esc_addr, uint16_t value);

#endif /* ESC_CPU1_H */
