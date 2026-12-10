/*
 * cpu1_main.c -- standalone CPU1 companion for the CM EtherCAT probe /
 *                master on the TMDSCNCD28388D controlCARD.
 *
 *  1. Device_init(): C2000Ware 26.02 defaults for the 25 MHz clock input
 *     (SYSCLK 200 MHz, AUXPLL 125 MHz -> CMCLK, device.c:61-172).
 *     USE_20MHZ_XTAL must NOT be defined (it is not, see build/targets.py).
 *  2. LED1 (GPIO31) stays with CPU1, LED2 (GPIO34) is handed to the CM
 *     (as C2000Ware led_ex1_c28x_cm_blinky_cpu1.c).
 *  3. SCIA on GPIO28/29 = XDS100v2 virtual COM port: CPU1 prints its own
 *     lines and forwards the CM log ring (CM has no UART on those pins).
 *  4. ENETCLK + J4 PHY pinmux + PHY power-down/reset, handshake block in
 *     CPU1->CM MSGRAM, THEN boot the CM (flash sector 0 for CPU1_FLASH,
 *     S0 RAM for CPU1_RAM; see ecat_cpu1.h ECAT_CM_BOOT_FROM_FLASH).
 *  5. Loop: forward CM log, toggle LED1 every 500 ms, heartbeat.
 *
 * If the CM is already out of reset when this starts (CPU1 restarted on its
 * own, e.g. a debugger restart without a system reset; or a debugger
 * released the CM, which then waits in its boot ROM for IPC flag 0,
 * cmbrom_system_boot.c:50-54), step 4 does not pulse the PHY reset (that
 * would drop the link under a running EMAC) and keeps the handshake's
 * nonce/heartbeat/log_tail (so a running CM's log ring stays readable).
 * Device_bootCM() is still called: it boots a CM that waits in its boot
 * ROM, and does nothing visible to a CM application that already runs
 * (device.c:239-257 only writes the boot mode, sets IPC flag 0 and waits
 * for "out of reset"). A running CM is NOT restarted, so a new CM image
 * needs a reset of the whole device. A warning line says so.
 *
 * The EtherCAT slave controller (ESC, J5/J6) is NOT initialised by default.
 * With -DECAT_CPU1_WITH_ESC=1 (target ecat_cpu1_esc in build/targets.py)
 * this file also calls esc_cpu1_init() / esc_cpu1_poll() from
 * cm/cpu1_esc/ (written separately, linked unmodified) before booting the
 * CM, so a CM master on J4 cabled to J5 gets an answering ESC.
 *
 * With -DECAT_CPU1_WITH_PD=1 (target ecat_cpu1_esc_pd) CPU1 is in addition
 * the master's application side: cpu1/ecat_pd_demo.c runs a 1 kHz control
 * loop (CPU timer 0 ISR) on the CM master's process data through the
 * message RAMs (cpu1/ecat_pd_cpu1.c, common/ecat_pd_ipc.h), and its log
 * lines share the SCI with the CM log (ecat_pd_demo_log_pump()). The ESC
 * code (slave PDI side) is not touched by it.
 *
 * With -DECAT_CPU1_SCOPE_PINS=1 (target ecat_cpu1_esc_scope) CPU1 also
 * hands two pins of the controlCARD's FSI header J2 to the CM as GPIO
 * outputs (common/ecat_ipc.h ECAT_SCOPE_PIN_*: GPIO27 = J2-7, GPIO9 =
 * J2-3), for the oscilloscope test points of the cyclic-interrupt master
 * (CM images ecat_cm_isr*), and sets ECAT_C1F_SCOPE_TO_CM.
 *
 * Status: run on hardware.
 */
#include "driverlib.h"
#include "device.h"
#include "ecat_ipc.h"
#include "ecat_cpu1.h"

#ifndef ECAT_CPU1_WITH_ESC
#define ECAT_CPU1_WITH_ESC       0
#endif
#ifndef ECAT_ESC_PDI_EMULATION
#define ECAT_ESC_PDI_EMULATION   1   /* AL status follows AL control */
#endif
#if ECAT_CPU1_WITH_ESC
#include "esc_cpu1.h"
#endif
#ifndef ECAT_CPU1_WITH_PD
#define ECAT_CPU1_WITH_PD        0
#endif
#if ECAT_CPU1_WITH_PD
#include "ecat_pd_demo.h"
#endif

#ifdef USE_20MHZ_XTAL
#error "USE_20MHZ_XTAL must not be defined: this controlCARD has a 25 MHz clock input"
#endif
#ifndef ECAT_CPU1_SCOPE_PINS
#define ECAT_CPU1_SCOPE_PINS     0
#endif
/* Test only: every N s (first after N s) emulate a power cycle of the
 * 28388's own ESC (slave 2 on the test chain) with esc_cpu1_test_reset(),
 * to exercise the master's slave-loss recovery.  0 = off. */
#ifndef ECAT_CPU1_ESC_RESET_TEST_S
#define ECAT_CPU1_ESC_RESET_TEST_S 0U
#endif
#if ECAT_CPU1_SCOPE_PINS && ((ECAT_SCOPE_PIN_CYCLE != 27U) || (ECAT_SCOPE_PIN_ISR != 9U))
#error "ECAT_SCOPE_PIN_*: update the GPIO_xx_GPIOxx pin configurations below"
#endif

volatile uint32_t g_cpu1_loops;
volatile uint32_t g_cpu1_flags;
volatile uint16_t g_cpu1_esc_flags;

#if ECAT_CPU1_WITH_ESC && ESC_CPU1_ECHO && !ECAT_CPU1_WITH_PD
/* One line with the interrupt-driven echo counters (esc_cpu1.h).  Blocks on
 * the SCI for ~10 ms; the echo itself runs in interrupts meanwhile. */
static void esc_cpu1_log_stats(void)
{
    /* one consistent snapshot: the echo ISRs keep counting while the line
     * is printed (~8 ms) */
    uint32_t v[9];
    uint16_t st = __disable_interrupts();

    v[0] = g_esc.echo_writes;
    v[1] = g_esc.echo_irq;
    v[2] = g_esc.echo_rescue;
    v[3] = g_esc.echo_freerun;
    v[4] = g_esc.irq_pdi;
    v[5] = g_esc.irq_pdi_noirq;
    v[6] = g_esc.irq_sync0;
    v[7] = ((uint32_t)g_esc.sync0_live << 16) | (g_esc.mask_changes & 0xFFFFUL);
    v[8] = g_esc.echo_isr_max;
    __restore_interrupts(st);

    /* short strings: CPU1_RAM puts .const in one 2K-word RAMLS block */
    ecat_cpu1_puts("C1: echo w ");
    ecat_cpu1_putu(v[0]);
    ecat_cpu1_puts(" irq ");
    ecat_cpu1_putu(v[1]);
    ecat_cpu1_puts(" resc ");
    ecat_cpu1_putu(v[2]);
    ecat_cpu1_puts(" free ");
    ecat_cpu1_putu(v[3]);
    ecat_cpu1_puts(" | pdi ");
    ecat_cpu1_putu(v[4]);
    ecat_cpu1_puts("/");
    ecat_cpu1_putu(v[5]);
    ecat_cpu1_puts(" s0 ");
    ecat_cpu1_putu(v[6]);
    ecat_cpu1_puts(" live ");
    ecat_cpu1_putu(v[7] >> 16);
    ecat_cpu1_puts(" mchg ");
    ecat_cpu1_putu(v[7] & 0xFFFFUL);
    ecat_cpu1_puts(" | max ");
    ecat_cpu1_putu(v[8]);
    ecat_cpu1_puts(" t\n");
}
#endif

void main(void)
{
    uint32_t flags;
    uint16_t ms = 0U;
    uint16_t warned = 0U;
    uint16_t cm_running;
#if ECAT_CPU1_WITH_ESC && ESC_CPU1_ECHO && !ECAT_CPU1_WITH_PD
    uint16_t esc_log_ticks = 0U;
#endif
#if ECAT_CPU1_WITH_ESC && (ECAT_CPU1_ESC_RESET_TEST_S > 0U)
    uint32_t esc_rst_half = 0UL;
#endif

    Device_init();             /* includes Device_initGPIO() (device.c:171) */
    Device_initGPIO();         /* as in C1CFG:73; idempotent                */

    /* LEDs (led_ex1_c28x_cm_blinky_cpu1.c) */
    GPIO_setPadConfig(DEVICE_GPIO_PIN_LED1, GPIO_PIN_TYPE_STD);
    GPIO_setDirectionMode(DEVICE_GPIO_PIN_LED1, GPIO_DIR_MODE_OUT);
    GPIO_setPadConfig(DEVICE_GPIO_PIN_LED2, GPIO_PIN_TYPE_STD);
    GPIO_setDirectionMode(DEVICE_GPIO_PIN_LED2, GPIO_DIR_MODE_OUT);
    GPIO_setControllerCore(DEVICE_GPIO_PIN_LED2, GPIO_CORE_CM);
#if ECAT_CPU1_SCOPE_PINS
    /* scope test points for the CM (J2-7, J2-3): GPIO mux, push-pull,
     * output latch low before the pin becomes an output, then the CM owns
     * the output (as LED2 above) */
    GPIO_setPinConfig(GPIO_27_GPIO27);
    GPIO_setPinConfig(GPIO_9_GPIO9);
    GPIO_setPadConfig(ECAT_SCOPE_PIN_CYCLE, GPIO_PIN_TYPE_STD);
    GPIO_setPadConfig(ECAT_SCOPE_PIN_ISR, GPIO_PIN_TYPE_STD);
    GPIO_writePin(ECAT_SCOPE_PIN_CYCLE, 0U);
    GPIO_writePin(ECAT_SCOPE_PIN_ISR, 0U);
    GPIO_setDirectionMode(ECAT_SCOPE_PIN_CYCLE, GPIO_DIR_MODE_OUT);
    GPIO_setDirectionMode(ECAT_SCOPE_PIN_ISR, GPIO_DIR_MODE_OUT);
    GPIO_setControllerCore(ECAT_SCOPE_PIN_CYCLE, GPIO_CORE_CM);
    GPIO_setControllerCore(ECAT_SCOPE_PIN_ISR, GPIO_CORE_CM);
#endif

    Interrupt_initModule();
    Interrupt_initVectorTable();
    EINT;
    ERTM;

    ecat_cpu1_log_init();
    ecat_cpu1_puts("\nC1: ecat_cpu1 companion, SYSCLK=");
    ecat_cpu1_putu(DEVICE_SYSCLK_FREQ);
    ecat_cpu1_puts(" CMCLK=");
    ecat_cpu1_putu(DEVICE_AUXCLK_FREQ);
#ifdef _FLASH
    ecat_cpu1_puts(" config=FLASH");
#else
    ecat_cpu1_puts(" config=RAM");
#endif
    ecat_cpu1_puts("\n");

    cm_running = ecat_cpu1_cm_running();
    if(0U != cm_running)
    {
        ecat_cpu1_puts("C1: WARNING: CM already out of reset (CPU1 restarted "
                       "alone, or released by a debugger): J4 PHY not reset, "
                       "handshake kept; a running CM is not restarted (reset "
                       "the device to start a new CM image)\n");
    }
    flags  = ecat_cpu1_enet_setup_ex((0U != cm_running) ? 0U : 1U);
    flags |= ECAT_C1F_LED2_TO_CM | ECAT_C1F_LOG_PUMP;
#if ECAT_CPU1_SCOPE_PINS
    flags |= ECAT_C1F_SCOPE_TO_CM;
#endif
    g_cpu1_flags = flags;
#if ECAT_CPU1_WITH_ESC
    g_cpu1_esc_flags = esc_cpu1_init(ECAT_ESC_PDI_EMULATION);
    ecat_cpu1_puts("C1: ESC init flags=0x");
    ecat_cpu1_puthex(g_cpu1_esc_flags, 4U);
    switch(esc_cpu1_start_irq())
    {
    case ESC_CPU1_TRIG_SM:
        ecat_cpu1_puts(", echo: SM0 irq\n");
        break;
    case ESC_CPU1_TRIG_SYNC0:
        ecat_cpu1_puts(", echo: SYNC0 irq, else SM0 irq\n");
        break;
    default:
        ecat_cpu1_puts(", echo: polled\n");
        break;
    }
#endif
    if((0U == cm_running) || (0U == ecat_cpu1_handshake_resume(flags)))
    {
        ecat_cpu1_handshake(flags);
    }

    ecat_cpu1_puts("C1: ENETCLK=100MHz, J4 MII pinmux, PHY reset ");
    ecat_cpu1_puts((0UL != (flags & ECAT_C1F_PHY_RST_PULSE)) ? "pulsed" : "high");
    ecat_cpu1_puts(", flags=0x");
    ecat_cpu1_puthex(flags, 4U);
#if ECAT_CM_BOOT_FROM_FLASH
    ecat_cpu1_puts("; booting CM from flash sector 0\n");
#else
    ecat_cpu1_puts("; booting CM from S0 RAM (image must be loaded)\n");
#endif
    ecat_cpu1_boot_cm();
    ecat_cpu1_puts((0U != cm_running) ?
                   "C1: boot command sent (CM was already out of reset)\n" :
                   "C1: CM released from reset\n");
#if ECAT_CPU1_WITH_PD
    ecat_pd_demo_start();
#if ECAT_PD_DEMO_TRIGGER
    ecat_cpu1_puts("C1: process-data demo: one tick per CM input image (IPC flag), "
                   "slave \"" ECAT_PD_DEMO_NAME "\"\n");
#else
    ecat_cpu1_puts("C1: process-data demo: 1 kHz CPU timer 0, slave \"" ECAT_PD_DEMO_NAME "\"\n");
#endif
#endif

    for(;;)
    {
#if ECAT_CPU1_WITH_PD
        (void)ecat_pd_demo_log_pump();   /* CM log + the demo's own lines */
#else
        (void)ecat_cpu1_log_pump();
#endif
        DEVICE_DELAY_US(1000);
        g_cpu1_loops++;
#if ECAT_CPU1_WITH_ESC
        /* Every ~1 ms: the process-data echo (esc_cpu1.c) must keep up with
         * a 1 kHz master cycle. It used to sit in the 500 ms branch below,
         * which made the input counter advance at 2 Hz (seen on hardware by
         * the Zynq master, 2026-12-09: +20 in 10 s, echo lag up to 211 cycles). */
        esc_cpu1_poll();
#endif
        if(++ms >= 500U)
        {
            ms = 0U;
            GPIO_togglePin(DEVICE_GPIO_PIN_LED1);
            ecat_cpu1_heartbeat();
#if ECAT_CPU1_WITH_ESC && (ECAT_CPU1_ESC_RESET_TEST_S > 0U)
            if((++esc_rst_half >= (2UL * ECAT_CPU1_ESC_RESET_TEST_S)) &&
               (0U != ecat_cpu1_log_at_line_start()))
            {
                esc_rst_half = 0UL;
                g_cpu1_esc_flags = esc_cpu1_test_reset(ECAT_ESC_PDI_EMULATION);
                ecat_cpu1_puts("C1: TEST ESC reset, flags=0x");
                ecat_cpu1_puthex(g_cpu1_esc_flags, 4U);
                ecat_cpu1_puts("\n");
            }
#endif
#if ECAT_CPU1_WITH_ESC && ESC_CPU1_ECHO && !ECAT_CPU1_WITH_PD
            /* echo statistics every 10 s, only between two CM log lines */
            if((++esc_log_ticks >= 20U) && (g_esc.trig != ESC_CPU1_TRIG_POLL) &&
               (0U != ecat_cpu1_log_at_line_start()))
            {
                esc_log_ticks = 0U;
                esc_cpu1_log_stats();
            }
#endif
            if((0U == warned) && (g_cpu1_loops > 3000UL) &&
               (0U == ecat_cpu1_cm_log_valid()) &&
               (0U != ecat_cpu1_log_at_line_start()))
            {
                warned = 1U;
                ecat_cpu1_puts("C1: no CM log after 3 s (CM image not running?)\n");
            }
        }
    }
}
