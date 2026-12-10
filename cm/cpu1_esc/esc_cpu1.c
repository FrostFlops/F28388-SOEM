/*
 * esc_cpu1.c -- F2838x on-chip ESC bring-up on CPU1, for testing a CM
 * EtherCAT master against this chip's own slave controller.  See esc_cpu1.h.
 *
 * The GPIO assignment below is the one in C2000Ware 26.02
 * libraries/communications/Ethercat/f2838x/source/ethercat_slave_cpu1_hal.c,
 * ESC_initHW() (Texas Instruments, BSD-3-Clause), for the TMDSCNCD28388D
 * controlCARD.  The clock and init order differ, as explained in esc_cpu1.h.
 */
#include "driverlib.h"
#include "device.h"
#include "esc_cpu1.h"

volatile esc_cpu1_state_t g_esc;

/* ECAT clock output to the PHYs on GPIO154: same value TI passes
 * (ESC_USE_INT_PHY_CLK = 1); on this card the PHYs run from the board's
 * 25 MHz oscillator, so GPIO154 is not routed to them. */
#define ESC_CPU1_PHY_CLK_OUT   1U

#define ESC_EEPROM_LOAD_SPINS  20000UL   /* ~ a few ms; failure is tolerated */
#define ESC_MEMINIT_SPINS      0x300UL   /* same budget as ESC_initHW()      */

uint16_t esc_cpu1_read16(uint16_t esc_addr)
{
    return HWREGH(ESC_CPU1_BASE + ((uint32_t)esc_addr >> 1));
}

void esc_cpu1_write16(uint16_t esc_addr, uint16_t value)
{
    HWREGH(ESC_CPU1_BASE + ((uint32_t)esc_addr >> 1)) = value;
}

static void esc_pin(uint32_t cfg, uint32_t pin, uint16_t async)
{
    GPIO_setPinConfig(cfg);
    if(async)
    {
        GPIO_setQualificationMode(pin, GPIO_QUAL_ASYNC);
    }
}

static void esc_cpu1_pinmux(void)
{
    /* PHY clock out (unused on this card), PHY reset, SII EEPROM I2C */
    GPIO_setPinConfig(GPIO_154_ESC_PHY_CLK);
    GPIO_setPinConfig(GPIO_155_ESC_PHY_RESETN);
    esc_pin(GPIO_150_ESC_I2C_SDA, 150U, 1U);
    GPIO_setPadConfig(150U, GPIO_PIN_TYPE_PULLUP);
    esc_pin(GPIO_151_ESC_I2C_SCL, 151U, 1U);
    GPIO_setPadConfig(151U, GPIO_PIN_TYPE_PULLUP);

    /* Port 0 MII */
    esc_pin(GPIO_158_ESC_TX0_DATA0, 158U, 1U);
    esc_pin(GPIO_159_ESC_TX0_DATA1, 159U, 1U);
    esc_pin(GPIO_160_ESC_TX0_DATA2, 160U, 1U);
    esc_pin(GPIO_161_ESC_TX0_DATA3, 161U, 1U);
    esc_pin(GPIO_165_ESC_RX0_DATA0, 165U, 1U);
    esc_pin(GPIO_166_ESC_RX0_DATA1, 166U, 1U);
    esc_pin(GPIO_167_ESC_RX0_DATA2, 167U, 1U);
    esc_pin(GPIO_168_ESC_RX0_DATA3, 168U, 1U);
    esc_pin(GPIO_156_ESC_TX0_ENA, 156U, 1U);
    esc_pin(GPIO_162_ESC_RX0_DV, 162U, 1U);
    GPIO_setPinConfig(GPIO_164_ESC_RX0_ERR);
    GPIO_setPadConfig(164U, GPIO_PIN_TYPE_STD);
    esc_pin(GPIO_157_ESC_TX0_CLK, 157U, 1U);
    esc_pin(GPIO_163_ESC_RX0_CLK, 163U, 1U);

    /* Port 0 link status (PHY LED_0, active low) and LINK/ACT LED */
    GPIO_setPinConfig(GPIO_148_ESC_PHY0_LINKSTATUS);
    GPIO_setPadConfig(148U, GPIO_PIN_TYPE_STD);
    esc_pin(GPIO_143_ESC_LED_LINK0_ACTIVE, 143U, 1U);
    GPIO_setPadConfig(143U, GPIO_PIN_TYPE_INVERT);

    /* MDIO shared by both ESC PHYs */
    GPIO_setPinConfig(GPIO_152_ESC_MDIO_CLK);
    GPIO_setPinConfig(GPIO_153_ESC_MDIO_DATA);

    /* Port 1 MII (left unconnected in the J4<->J5 test, but the ESC expects it) */
    esc_pin(GPIO_131_ESC_TX1_DATA0, 131U, 1U);
    esc_pin(GPIO_132_ESC_TX1_DATA1, 132U, 1U);
    esc_pin(GPIO_134_ESC_TX1_DATA2, 134U, 1U);
    esc_pin(GPIO_135_ESC_TX1_DATA3, 135U, 1U);
    esc_pin(GPIO_139_ESC_RX1_DATA0, 139U, 1U);
    esc_pin(GPIO_140_ESC_RX1_DATA1, 140U, 1U);
    esc_pin(GPIO_141_ESC_RX1_DATA2, 141U, 1U);
    esc_pin(GPIO_142_ESC_RX1_DATA3, 142U, 1U);
    esc_pin(GPIO_129_ESC_TX1_ENA, 129U, 1U);
    esc_pin(GPIO_136_ESC_RX1_DV, 136U, 1U);
    GPIO_setPinConfig(GPIO_138_ESC_RX1_ERR);
    GPIO_setPadConfig(138U, GPIO_PIN_TYPE_STD);
    esc_pin(GPIO_130_ESC_TX1_CLK, 130U, 1U);
    esc_pin(GPIO_137_ESC_RX1_CLK, 137U, 1U);
    GPIO_setPinConfig(GPIO_149_ESC_PHY1_LINKSTATUS);
    GPIO_setPadConfig(149U, GPIO_PIN_TYPE_PULLUP);
    esc_pin(GPIO_144_ESC_LED_LINK1_ACTIVE, 144U, 1U);
    GPIO_setPadConfig(144U, GPIO_PIN_TYPE_INVERT);

    /* SYNC0/1 and LATCH0/1: not needed for EtherCAT, handy on a scope */
    GPIO_setPinConfig(GPIO_125_ESC_LATCH0);
    GPIO_setPinConfig(GPIO_126_ESC_LATCH1);
    GPIO_setPinConfig(GPIO_127_ESC_SYNC0);
    GPIO_setPinConfig(GPIO_128_ESC_SYNC1);
    GPIO_setDirectionMode(127U, GPIO_DIR_MODE_OUT);
    GPIO_setDirectionMode(128U, GPIO_DIR_MODE_OUT);
}

uint16_t esc_cpu1_init(uint16_t pdi_emulation)
{
    uint16_t flags = 0U;
    uint32_t spins;

    esc_cpu1_pinmux();

    /* ESC owned by CPU1 (the reset default; stated for clarity) */
    SysCtl_allocateSharedPeripheral(SYSCTL_PALLOCATE_ETHERCAT, 0U);

    /* 100 MHz ECAT clock from SYSPLL (200 MHz) / 2.  AUXPLL is left alone. */
    SysCtl_enablePeripheral(SYSCTL_PERIPH_CLK_ECAT);
    SysCtl_setECatClk(SYSCTL_ECATCLKOUT_DIV_2, SYSCTL_SOURCE_SYSPLL,
                      ESC_CPU1_PHY_CLK_OUT);

    ESCSS_configureEEPROMSize(ESC_SS_CONFIG_BASE, ESCSS_LESS_THAN_16K);

    if(pdi_emulation != 0U)
    {
        if(ESCSS_enablePDIEmulation(ESC_SS_CONFIG_BASE) == ESCSS_API_SUCCESS)
        {
            flags |= ESC_CPU1_F_PDI_EMU;
        }
        else
        {
            flags |= ESC_CPU1_F_EMU_FAILED;
        }
    }

    /* Pulse the ESC reset; on release it loads the SII EEPROM over I2C and
     * releases the PHYs from reset (ESC_PHY_RESETN). */
    SysCtl_resetPeripheral(SYSCTL_PERIPH_RES_ECAT);
    flags |= ESC_CPU1_F_CLOCKED;

    /* Let a debugger see the ESC memory, as TI's PDI HAL test does */
    for(spins = 0UL; spins < 1000UL; spins++)
    {
        if((HWREGH(ESC_SS_BASE + ESCSS_O_ACCESS_CTRL) &
            ESCSS_ACCESS_CTRL_ENABLE_DEBUG_ACCESS) != 0U)
        {
            break;
        }
        ESCSS_enableDebugAccess(ESC_SS_BASE);
    }

    ESCSS_initMemory(ESC_SS_BASE);
    if(ESCSS_getMemoryInitDoneStatusBlocking(ESC_SS_BASE, ESC_MEMINIT_SPINS) ==
       ESCSS_API_SUCCESS)
    {
        flags |= ESC_CPU1_F_MEM_INIT;
    }

    /* EEPROM load: DL status bit0 = 1 when the device info was loaded.
     * A blank EEPROM never gets there; that is fine for a master test. */
    for(spins = 0UL; spins < ESC_EEPROM_LOAD_SPINS; spins++)
    {
        if((esc_cpu1_read16(0x0110U) & 0x0001U) != 0U)
        {
            flags |= ESC_CPU1_F_EEPROM_OK;
            break;
        }
        DEVICE_DELAY_US(1U);
    }

    /* No PDI interrupt until esc_cpu1_start_irq() */
    esc_cpu1_write16(0x0204U, 0x0000U);
    esc_cpu1_write16(0x0206U, 0x0000U);

    g_esc.flags = flags;
    g_esc.trig  = ESC_CPU1_TRIG_POLL;
    esc_cpu1_poll();
    return flags;
}

#if ESC_CPU1_ECHO
/* SyncManager n registers: 0x0800 + 8n: +0 start, +2 length,
 * +4 control/status, +6 activate (bit0) / PDI control. */
#define ESC_SM_START(n)    ((uint16_t)(0x0800U + 8U * (n)))
#define ESC_SM_LEN(n)      ((uint16_t)(0x0802U + 8U * (n)))
#define ESC_SM_CTRL(n)     ((uint16_t)(0x0804U + 8U * (n)))   /* hi = status */
#define ESC_SM_ACT(n)      ((uint16_t)(0x0806U + 8U * (n)))
#define ESC_ECHO_MAX_BYTES 64U

/* Outputs: take the newest SM0 buffer.  Reading its first byte clears the
 * SM0 event 0x0220[8] (ESC datasheet sec. II Table 92), which drops the PDI
 * IRQ; reading its last byte hands the buffer back.  So the buffer is always
 * consumed when SM0 is active, also when it cannot be echoed (odd start or
 * length, longer than ESC_ECHO_MAX_BYTES): otherwise the event, and the
 * IRQ, would stay set.  Returns the number of words copied to out[]. */
static uint16_t esc_sm0_take(uint16_t *out)
{
    uint16_t s0, l0, i, nw0;

    if((esc_cpu1_read16(ESC_SM_ACT(0)) & 0x0001U) == 0U)
    {
        return(0U);
    }
    s0 = esc_cpu1_read16(ESC_SM_START(0));
    l0 = esc_cpu1_read16(ESC_SM_LEN(0));
    if(l0 == 0U)
    {
        return(0U);
    }
    if((l0 <= ESC_ECHO_MAX_BYTES) && ((s0 & 1U) == 0U) && ((l0 & 1U) == 0U))
    {
        nw0 = l0 / 2U;
        for(i = 0U; i < nw0; i++)
        {
            out[i] = esc_cpu1_read16((uint16_t)(s0 + 2U * i));
        }
        g_esc.sm0_len = l0;
        return(nw0);
    }
    /* not echoable: 16-bit reads of the words holding the first and the
     * last byte, in that order */
    (void)esc_cpu1_read16((uint16_t)(s0 & 0xFFFEU));
    (void)esc_cpu1_read16((uint16_t)((s0 + l0 - 1U) & 0xFFFEU));
    g_esc.sm0_skipped++;
    return(0U);
}

static void esc_cpu1_echo(void)
{
    uint16_t out[ESC_ECHO_MAX_BYTES / 2U];
    uint16_t s1, l1, i, nw0, nw1;
    static uint16_t counter;

    nw0 = esc_sm0_take(out);

    if((esc_cpu1_read16(ESC_SM_ACT(1)) & 0x0001U) == 0U)
    {
        return;                       /* inputs SM not enabled by the master */
    }
    s1 = esc_cpu1_read16(ESC_SM_START(1));
    l1 = esc_cpu1_read16(ESC_SM_LEN(1));
    if((l1 == 0U) || (l1 > ESC_ECHO_MAX_BYTES) || ((s1 & 1U) != 0U) || ((l1 & 1U) != 0U))
    {
        return;                       /* only even, word-aligned buffers */
    }
    nw1 = l1 / 2U;

    /* Inputs: write the whole SM1 buffer; the write of its last byte
     * commits the buffer to the master side. */
    counter++;
    for(i = 0U; i < nw1; i++)
    {
        uint16_t v = (i == 0U) ? counter : ((i - 1U) < nw0 ? out[i - 1U] : 0U);
        esc_cpu1_write16((uint16_t)(s1 + 2U * i), v);
        if(i < 4U)
        {
            g_esc.echo_in[i] = v;
        }
    }
    for(i = 0U; (i < nw0) && (i < 4U); i++)
    {
        g_esc.echo_out[i] = out[i];
    }
    g_esc.sm1_len = l1;
    g_esc.echo_writes++;
}

/* AL Event Request / Mask bits used here (ESC datasheet sec. II 2.30/2.32) */
#define ESC_AL_EVENT_SM0   0x0100U        /* 0x0220[8]: SM0 interrupt     */
#define ESC_REG_AL_EVENT   0x0220U
#define ESC_REG_AL_MASK    0x0204U
#define ESC_REG_SYNC0_STAT 0x098EU        /* read = acknowledge SYNC0/1   */

static uint16_t s_irq_idle_ms;            /* main loop: ms without an    */
static uint32_t s_irq_seen;               /* interrupt echo              */
#if ESC_CPU1_ECHO_TRIG == ESC_CPU1_TRIG_SYNC0
static uint32_t s_sync0_seen;
static uint16_t s_sync0_idle_ms = 0xFFFFU; /* not live at start */
#endif

static inline uint32_t esc_ticks(void)
{
    /* Only called from interrupts here; other CPU1 readers of the IPC
     * counter disable interrupts around their read (ecat_pd_cpu1_ticks),
     * so the COUNTERL->COUNTERH latch is never split. */
    return((uint32_t)IPC_getCounter(IPC_CPU1_L_CM_R));
}

static void esc_echo_irq(void)
{
    uint32_t t0 = esc_ticks();
    uint32_t dt;

    esc_cpu1_echo();
    g_esc.echo_irq++;
    dt = esc_ticks() - t0;
    if(dt > g_esc.echo_isr_max)
    {
        g_esc.echo_isr_max = dt;
    }
}

/* INT_ECAT: the ESC PDI IRQ (AL Event Request & Mask), here only the SM0
 * write event.  Reading the first byte of the SM0 buffer (esc_cpu1_echo)
 * clears 0x0220[8], which drops the IRQ, before the ESCSS flag is cleared. */
static __interrupt void esc_cpu1_pdi_isr(void)
{
    g_esc.irq_pdi++;
    if((HWREGH(ESC_SS_BASE + ESCSS_O_INTR_MIS) & ESCSS_INTR_MIS_IRQ_MIS) == 0U)
    {
        g_esc.irq_pdi_noirq++;
    }
    /* While SYNC0 is live the SYNC0 interrupt echoes (and the SM0 event is
     * masked); this also keeps an INT_ECAT caused by SYNC0 itself from
     * echoing a second time in the same cycle. */
    if((g_esc.sync0_live == 0U) &&
       ((esc_cpu1_read16(ESC_REG_AL_EVENT) & ESC_AL_EVENT_SM0) != 0U))
    {
        esc_echo_irq();
    }
    ESCSS_clearRawInterruptStatus(ESC_SS_BASE, ESCSS_INTR_CLR_IRQ_CLR);
    Interrupt_clearACKGroup(INTERRUPT_ACK_GROUP1);
}

#if ESC_CPU1_ECHO_TRIG == ESC_CPU1_TRIG_SYNC0
/* INT_ECATSYNC0.  SYNC pulse length 0 in the SII = acknowledge mode: SYNC0
 * stays active until the PDI reads 0x098E, so read it first. */
static __interrupt void esc_cpu1_sync0_isr(void)
{
    (void)esc_cpu1_read16(ESC_REG_SYNC0_STAT);
    g_esc.irq_sync0++;
    if(g_esc.sync0_live == 0U)
    {
        /* SYNC0 takes over at once: mask the SM0 event here, not one main
         * loop pass later, so no cycle gets a second (SM0) echo.  The main
         * loop only switches back (live 1 -> 0). */
        g_esc.sync0_live = 1U;
        esc_cpu1_write16(ESC_REG_AL_MASK, 0x0000U);
        g_esc.mask_changes++;
    }
    esc_echo_irq();
    ESCSS_clearRawInterruptStatus(ESC_SS_BASE, ESCSS_INTR_CLR_SYNC0_CLR);
    Interrupt_clearACKGroup(INTERRUPT_ACK_GROUP1);
}
#endif

uint16_t esc_cpu1_start_irq(void)
{
#if ESC_CPU1_ECHO_TRIG != ESC_CPU1_TRIG_POLL
    uint16_t mask = ESCSS_INTR_MASK_IRQ_MASK;

    Interrupt_register(INT_ECAT, &esc_cpu1_pdi_isr);
#if ESC_CPU1_ECHO_TRIG == ESC_CPU1_TRIG_SYNC0
    Interrupt_register(INT_ECATSYNC0, &esc_cpu1_sync0_isr);
    (void)ESCSS_configureSync0Connections(ESC_SS_BASE,
                                          ESCSS_SYNC0_CONFIG_C28X_PIE_EN,
                                          ESCSS_VALID_KEY_VALUE);
    mask |= ESCSS_INTR_MASK_SYNC0_MASK;
#endif
    ESCSS_clearRawInterruptStatus(ESC_SS_BASE, ESCSS_CLEAR_INTERRUPT_MASK);
    ESCSS_setMaskedInterruptStatus(ESC_SS_BASE, mask);
    esc_cpu1_write16(ESC_REG_AL_MASK, ESC_AL_EVENT_SM0);   /* SM-synchronous */
    Interrupt_enable(INT_ECAT);
#if ESC_CPU1_ECHO_TRIG == ESC_CPU1_TRIG_SYNC0
    Interrupt_enable(INT_ECATSYNC0);
#endif
    g_esc.trig = ESC_CPU1_ECHO_TRIG;
#endif
    return(g_esc.trig);
}

/* An echo interrupt is pending: its ESCSS flag is set and not yet cleared
 * by the ISR (only the sources unmasked in INTR_MASK count). */
static uint16_t esc_irq_pending(void)
{
    return((HWREGH(ESC_SS_BASE + ESCSS_O_INTR_MIS) &
            (ESCSS_INTR_MIS_IRQ_MIS | ESCSS_INTR_MIS_SYNC0_MIS)) != 0U);
}

/* Main-loop part of the interrupt-driven echo, every ~1 ms.  Every decision
 * that leads to an echo is taken with interrupts off, right before the echo,
 * so an ISR cannot echo between the test and the main-loop echo. */
static void esc_cpu1_echo_watch(void)
{
    uint16_t st, sm0_st;
    uint32_t n, w;

#if ESC_CPU1_ECHO_TRIG == ESC_CPU1_TRIG_SYNC0
    /* SYNC0 live: set by the SYNC0 ISR on its first interrupt; cleared here
     * when no SYNC0 interrupt came for ESC_CPU1_SYNC0_LIVE_MS passes.  While
     * live, the SM0 event is masked so that only SYNC0 echoes. */
    n = g_esc.irq_sync0;
    if(n != s_sync0_seen)
    {
        s_sync0_seen = n;
        s_sync0_idle_ms = 0U;
    }
    else if(s_sync0_idle_ms < 0xFFFFU)
    {
        s_sync0_idle_ms++;
    }
    if((g_esc.sync0_live != 0U) && (s_sync0_idle_ms >= ESC_CPU1_SYNC0_LIVE_MS))
    {
        st = __disable_interrupts();
        if(g_esc.irq_sync0 == s_sync0_seen)      /* none came meanwhile */
        {
            g_esc.sync0_live = 0U;
            esc_cpu1_write16(ESC_REG_AL_MASK, ESC_AL_EVENT_SM0);
            g_esc.mask_changes++;
        }
        __restore_interrupts(st);
        return;                 /* let a just-unmasked SM0 interrupt come */
    }
#endif

    n = g_esc.echo_irq;
    if(n != s_irq_seen)
    {
        s_irq_seen = n;
        s_irq_idle_ms = 0U;
        return;
    }
    if(s_irq_idle_ms < 0xFFFFU)
    {
        s_irq_idle_ms++;
    }
    if((g_esc.sync0_live != 0U) || (s_irq_idle_ms < 2U))
    {
        return;                          /* SYNC0 drives the echo, or recent */
    }

    st = __disable_interrupts();
    if((g_esc.echo_irq == s_irq_seen) && (esc_irq_pending() == 0U))
    {
        w = g_esc.echo_writes;
        if((esc_cpu1_read16(ESC_REG_AL_EVENT) & ESC_AL_EVENT_SM0) != 0U)
        {
            esc_cpu1_echo();             /* lost interrupt: SM0 event pending */
            if(g_esc.echo_writes != w)
            {
                g_esc.echo_rescue++;
            }
        }
        else if(s_irq_idle_ms >= ESC_CPU1_FREERUN_MS)
        {
            /* Free-run only while the master has not written SM0 since it
             * was activated (SM0 status 0x0805[5:4] = 11: no buffer written)
             * or SM0 is off: a master that writes SM0, however slowly, is
             * served by the SM0 interrupt alone. */
            sm0_st = esc_cpu1_read16(ESC_SM_CTRL(0)) >> 8;   /* 0x0805 */
            if(((esc_cpu1_read16(ESC_SM_ACT(0)) & 0x0001U) == 0U) ||
               ((sm0_st & 0x0030U) == 0x0030U))
            {
                esc_cpu1_echo();         /* keep the inputs fresh, as POLL  */
                if(g_esc.echo_writes != w)
                {
                    g_esc.echo_freerun++;
                }
            }
        }
    }
    __restore_interrupts(st);
}
#else
uint16_t esc_cpu1_start_irq(void)
{
    return(ESC_CPU1_TRIG_POLL);
}
#endif

uint16_t esc_cpu1_test_reset(uint16_t pdi_emulation)
{
    uint16_t flags;

#if ESC_CPU1_ECHO && (ESC_CPU1_ECHO_TRIG != ESC_CPU1_TRIG_POLL)
    Interrupt_disable(INT_ECAT);
#if ESC_CPU1_ECHO_TRIG == ESC_CPU1_TRIG_SYNC0
    Interrupt_disable(INT_ECATSYNC0);
#endif
    g_esc.sync0_live = 0U;
#endif
    flags = esc_cpu1_init(pdi_emulation);
    (void)esc_cpu1_start_irq();
    g_esc.test_resets++;
    return(flags);
}

void esc_cpu1_poll(void)
{
    uint16_t al = esc_cpu1_read16(0x0130U);

#if ESC_CPU1_ECHO
    if(g_esc.trig == ESC_CPU1_TRIG_POLL)
    {
        esc_cpu1_echo();
    }
    else
    {
        esc_cpu1_echo_watch();
    }
#endif

    if(al != g_esc.al_status)
    {
        g_esc.al_changes++;
    }
    g_esc.type_rev       = esc_cpu1_read16(0x0000U);
    g_esc.station_addr   = esc_cpu1_read16(0x0010U);
    g_esc.dl_control_lo  = esc_cpu1_read16(0x0100U);
    g_esc.dl_status      = esc_cpu1_read16(0x0110U);
    g_esc.al_control     = esc_cpu1_read16(0x0120U);
    g_esc.al_status      = al;
    g_esc.al_status_code = esc_cpu1_read16(0x0134U);
    g_esc.pdi_control    = esc_cpu1_read16(0x0140U);
    g_esc.eeprom_cs      = esc_cpu1_read16(0x0502U);
    g_esc.rx_err_p0      = esc_cpu1_read16(0x0300U);
    g_esc.lost_link_p0   = esc_cpu1_read16(0x0310U);
    g_esc.polls++;
}
