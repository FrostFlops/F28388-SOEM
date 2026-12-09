/*
 * ecat_cpu1.c -- CPU1 (C28x) part of the CM EtherCAT master setup on the
 *                TMDSCNCD28388D controlCARD. See ecat_cpu1.h.
 *
 * Reference ("C1CFG:N"): C2000Ware 26.02
 *   driverlib/f2838x/examples/c28x/cm_common_config_c28x/cm_common_config_c28x.c
 * which is the CPU1 side of every CM Ethernet example
 * (examples/cm/ethernet/CCS/ethernet_c28x_config.projectspec, --define=ETHERNET)
 * and of enet_lwip ("Program the c28 core with correct pinmux configuration",
 * libraries/communications/Ethernet/third_party/lwip/examples/enet_lwip/cm/Readme.txt).
 *
 * Differences to C1CFG, all deliberate:
 *  - everything is configured BEFORE Device_bootCM() (TI boots the CM first,
 *    C1CFG:65-69, and muxes pins afterwards). The CM's
 *    Ethernet_initInterface() spins on the DMA soft reset, which needs the
 *    PHY's MII clocks (ethernet.c:3147-3160; TI ex1:19-25 "needs MII clocks"),
 *    and the PTP setters spin without ENETCLK.
 *  - PHY control pins: the output latch is written before the pin is made
 *    an output (TI sets the direction first, C1CFG:120-128, which can give a
 *    short low glitch), and RESET_N is optionally pulsed low (>= 10 us,
 *    DP83822 SNLS505H) so the PHY restarts from its straps on every CPU1
 *    restart, not only at power-up.
 *  - optional GPIO_QUAL_ASYNC on the MII inputs (TI's ESC pin setup uses
 *    ASYNC, its Ethernet setup does not); default off = TI's behaviour.
 * There is no SysCtl_allocateSharedPeripheral() for Ethernet: the EMAC is a
 * CM-only peripheral (sysctl.h:1184-1188 lists USB/ETHERCAT/CAN/MCAN only).
 */
#include "driverlib.h"
#include "device.h"
#include "ecat_ipc.h"
#include "ecat_cpu1.h"

/* Bound to 0x039000 / 0x038000 by cm/link/cpu1_ecat_sections.cmd (NOINIT).
 * CPU1 can write CPUTOCM MSGRAM and only read CMTOCPU MSGRAM. */
#pragma DATA_SECTION(ecat_c1_to_cm, "ecat_ipc_c1")
volatile ecat_c1_to_cm_t ecat_c1_to_cm;

#pragma DATA_SECTION(ecat_cm_log, "ecat_ipc_log")
volatile ecat_cm_log_t ecat_cm_log;

#define LOG_MASK    (ECAT_LOG_RING_BYTES - 1UL)

static uint32_t s_tail;
static uint16_t s_line_start = 1U;

/* ---------------------------------------------------------------------- */
/* Ethernet (J4, DP83822 U17, MII)                                         */
/* ---------------------------------------------------------------------- */
uint16_t ecat_cpu1_cm_running(void)
{
    /* SysCtl_isCMReset() is 1 while the CM is held in reset (sysctl.h) */
    return((0U == SysCtl_isCMReset()) ? 1U : 0U);
}

uint32_t ecat_cpu1_enet_setup(void)
{
    return(ecat_cpu1_enet_setup_ex(1U));
}

uint32_t ecat_cpu1_enet_setup_ex(uint16_t allow_phy_reset)
{
    uint32_t flags = 0UL;

    /* PTP reference clock: SYSPLL (200 MHz) / 2 = 100 MHz (C1CFG:76-82).
     * Not visible to the CM at run time: passed in the handshake block. */
    SysCtl_setEnetClk(SYSCTL_ENETCLKOUT_DIV_2, SYSCTL_SOURCE_SYSPLL);
    flags |= ECAT_C1F_ENETCLK;

    /* MDIO (C1CFG:89-90) */
    GPIO_setPinConfig(GPIO_105_ENET_MDIO_CLK);
    GPIO_setPinConfig(GPIO_106_ENET_MDIO_DATA);
    /* MII (C1CFG:98-116); RMII_CLK (GPIO73) and TX_ERR (GPIO46) unused */
    GPIO_setPinConfig(GPIO_109_ENET_MII_CRS);
    GPIO_setPinConfig(GPIO_110_ENET_MII_COL);
    GPIO_setPinConfig(GPIO_75_ENET_MII_TX_DATA0);
    GPIO_setPinConfig(GPIO_122_ENET_MII_TX_DATA1);
    GPIO_setPinConfig(GPIO_123_ENET_MII_TX_DATA2);
    GPIO_setPinConfig(GPIO_124_ENET_MII_TX_DATA3);
    GPIO_setPinConfig(GPIO_118_ENET_MII_TX_EN);
    GPIO_setPinConfig(GPIO_114_ENET_MII_RX_DATA0);
    GPIO_setPinConfig(GPIO_115_ENET_MII_RX_DATA1);
    GPIO_setPinConfig(GPIO_116_ENET_MII_RX_DATA2);
    GPIO_setPinConfig(GPIO_117_ENET_MII_RX_DATA3);
    GPIO_setPinConfig(GPIO_113_ENET_MII_RX_ERR);
    GPIO_setPinConfig(GPIO_112_ENET_MII_RX_DV);
    GPIO_setPinConfig(GPIO_44_ENET_MII_TX_CLK);
    GPIO_setPinConfig(GPIO_111_ENET_MII_RX_CLK);
    flags |= ECAT_C1F_MII_PINMUX;

#if ECAT_MII_QUAL_ASYNC
    GPIO_setQualificationMode(109U, GPIO_QUAL_ASYNC);   /* CRS    */
    GPIO_setQualificationMode(110U, GPIO_QUAL_ASYNC);   /* COL    */
    GPIO_setQualificationMode(114U, GPIO_QUAL_ASYNC);   /* RXD0   */
    GPIO_setQualificationMode(115U, GPIO_QUAL_ASYNC);   /* RXD1   */
    GPIO_setQualificationMode(116U, GPIO_QUAL_ASYNC);   /* RXD2   */
    GPIO_setQualificationMode(117U, GPIO_QUAL_ASYNC);   /* RXD3   */
    GPIO_setQualificationMode(113U, GPIO_QUAL_ASYNC);   /* RX_ER  */
    GPIO_setQualificationMode(112U, GPIO_QUAL_ASYNC);   /* RX_DV  */
    GPIO_setQualificationMode(44U,  GPIO_QUAL_ASYNC);   /* TX_CLK */
    GPIO_setQualificationMode(111U, GPIO_QUAL_ASYNC);   /* RX_CLK */
    flags |= ECAT_C1F_MII_QUAL_ASYNC;
#endif

    /* PHY power-down pin high (C1CFG:117-122), latch first. */
    GPIO_writePin(ECAT_GPIO_PHY_PWDN, 1U);
    GPIO_setPadConfig(ECAT_GPIO_PHY_PWDN, GPIO_PIN_TYPE_PULLUP);
    GPIO_setDirectionMode(ECAT_GPIO_PHY_PWDN, GPIO_DIR_MODE_OUT);

    /* PHY reset (C1CFG:123-128). Never pulsed while the CM may be using the
     * EMAC (allow_phy_reset = 0): that would drop the link under it. */
#if ECAT_PHY_RESET_PULSE
    if(0U != allow_phy_reset)
    {
        GPIO_writePin(ECAT_GPIO_PHY_RESETN, 0U);
        GPIO_setPadConfig(ECAT_GPIO_PHY_RESETN, GPIO_PIN_TYPE_PULLUP);
        GPIO_setDirectionMode(ECAT_GPIO_PHY_RESETN, GPIO_DIR_MODE_OUT);
        DEVICE_DELAY_US(100);              /* >= 10 us                     */
        GPIO_writePin(ECAT_GPIO_PHY_RESETN, 1U);
        flags |= ECAT_C1F_PHY_RST_PULSE;
    }
    else
#endif
    {
        (void)allow_phy_reset;
        GPIO_writePin(ECAT_GPIO_PHY_RESETN, 1U);
        GPIO_setPadConfig(ECAT_GPIO_PHY_RESETN, GPIO_PIN_TYPE_PULLUP);
        GPIO_setDirectionMode(ECAT_GPIO_PHY_RESETN, GPIO_DIR_MODE_OUT);
    }
    flags |= ECAT_C1F_PHY_RELEASED;

    /* >= 2 ms reset-to-MDIO for the DP83822; also lets the MII TX/RX clocks
     * run before the CM starts its DMA soft reset. */
    DEVICE_DELAY_US(10000);
    return(flags);
}

/* ---------------------------------------------------------------------- */
/* Handshake block + CM boot                                               */
/* ---------------------------------------------------------------------- */
uint16_t ecat_cpu1_handshake_resume(uint32_t flags)
{
    /* The CM is out of reset and may be using the block: keep nonce,
     * heartbeat and log_tail (the CM's log ring only stays readable for
     * CPU1 while nonce_seen == nonce), only refresh the flags and resume
     * reading the CM log where the previous CPU1 run stopped. A CM that
     * only now leaves its boot ROM starts its ring at log_tail
     * (cm_log_init), so this works for it too. Needs a valid block. */
    if((ECAT_C1_MAGIC != ecat_c1_to_cm.magic) ||
       (ECAT_IPC_VERSION != ecat_c1_to_cm.version))
    {
        return(0U);
    }
    ecat_c1_to_cm.flags = flags;
    s_tail = ecat_c1_to_cm.log_tail;
    s_line_start = 0U;              /* may resume in the middle of a line */
    return(1U);
}

void ecat_cpu1_handshake(uint32_t flags)
{
    uint16_t i;

    ecat_c1_to_cm.magic       = 0UL;
    ecat_c1_to_cm.version     = ECAT_IPC_VERSION;
    ecat_c1_to_cm.flags       = flags;
    ecat_c1_to_cm.sysclk_hz   = DEVICE_SYSCLK_FREQ;
    ecat_c1_to_cm.cmclk_hz    = DEVICE_AUXCLK_FREQ;   /* CMCLK = AUXCLK / 1 */
    ecat_c1_to_cm.enetclk_hz  = DEVICE_SYSCLK_FREQ / 2UL;
    ecat_c1_to_cm.log_baud    = ECAT_LOG_BAUD;
#if ECAT_CM_BOOT_FROM_FLASH
    ecat_c1_to_cm.cm_bootmode = ECAT_CM_BOOT_FLASH0;
#else
    ecat_c1_to_cm.cm_bootmode = ECAT_CM_BOOT_S0RAM;
#endif
    /* changes from run to run: lets CPU1 ignore a stale CM log ring */
    ecat_c1_to_cm.nonce       = (uint32_t)IPC_getCounter(IPC_CPU1_L_CM_R) | 1UL;
    ecat_c1_to_cm.heartbeat   = 0UL;
    ecat_c1_to_cm.log_tail    = 0UL;
    for(i = 0U; i < 5U; i++)
    {
        ecat_c1_to_cm.reserved[i] = 0UL;
    }
    s_tail = 0UL;
    s_line_start = 1U;
    ecat_c1_to_cm.magic       = ECAT_C1_MAGIC;
}

void ecat_cpu1_boot_cm(void)
{
    /* device.c:239-257: IPC boot mode (BOOT_KEY | CM_BOOT_FREQ_125MHZ |
     * mode), IPC FLAG0, release CM reset, wait until it is out of reset.
     * S0RAM: CM boot ROM jumps to 0x20000800 (.resetisr of the CM_RAM image,
     * loaded by a debugger); FLASH_SECTOR0: to 0x00200000 (CM_FLASH image). */
#if ECAT_CM_BOOT_FROM_FLASH
    Device_bootCM(BOOTMODE_BOOT_TO_FLASH_SECTOR0);
#else
    Device_bootCM(BOOTMODE_BOOT_TO_S0RAM);
#endif
}

void ecat_cpu1_heartbeat(void)
{
    ecat_c1_to_cm.heartbeat++;
}

/* ---------------------------------------------------------------------- */
/* SCIA = XDS100v2 virtual COM port (GPIO28 RX / GPIO29 TX, device.h:97-100)*/
/* Init sequence as C2000Ware examples/c28x/sci/sci_ex3_echoback.c:103-142  */
/* ---------------------------------------------------------------------- */
void ecat_cpu1_log_init(void)
{
    GPIO_setControllerCore(DEVICE_GPIO_PIN_SCIRXDA, GPIO_CORE_CPU1);
    GPIO_setPinConfig(DEVICE_GPIO_CFG_SCIRXDA);
    GPIO_setDirectionMode(DEVICE_GPIO_PIN_SCIRXDA, GPIO_DIR_MODE_IN);
    GPIO_setPadConfig(DEVICE_GPIO_PIN_SCIRXDA, GPIO_PIN_TYPE_STD);
    GPIO_setQualificationMode(DEVICE_GPIO_PIN_SCIRXDA, GPIO_QUAL_ASYNC);

    GPIO_setControllerCore(DEVICE_GPIO_PIN_SCITXDA, GPIO_CORE_CPU1);
    GPIO_setPinConfig(DEVICE_GPIO_CFG_SCITXDA);
    GPIO_setDirectionMode(DEVICE_GPIO_PIN_SCITXDA, GPIO_DIR_MODE_OUT);
    GPIO_setPadConfig(DEVICE_GPIO_PIN_SCITXDA, GPIO_PIN_TYPE_STD);
    GPIO_setQualificationMode(DEVICE_GPIO_PIN_SCITXDA, GPIO_QUAL_ASYNC);

    SCI_performSoftwareReset(SCIA_BASE);
    SCI_setConfig(SCIA_BASE, DEVICE_LSPCLK_FREQ, ECAT_LOG_BAUD,
                  (SCI_CONFIG_WLEN_8 | SCI_CONFIG_STOP_ONE |
                   SCI_CONFIG_PAR_NONE));
    SCI_resetChannels(SCIA_BASE);
    SCI_resetRxFIFO(SCIA_BASE);
    SCI_resetTxFIFO(SCIA_BASE);
    SCI_clearInterruptStatus(SCIA_BASE, SCI_INT_TXFF | SCI_INT_RXFF);
    SCI_enableFIFO(SCIA_BASE);
    SCI_enableModule(SCIA_BASE);
    SCI_performSoftwareReset(SCIA_BASE);
}

static void put_blocking(uint16_t c)
{
    SCI_writeCharBlockingFIFO(SCIA_BASE, c & 0xFFU);
}

void ecat_cpu1_puts(const char *s)
{
    while('\0' != *s)
    {
        if('\n' == *s)
        {
            put_blocking('\r');
        }
        put_blocking((uint16_t)*s);
        s++;
    }
}

void ecat_cpu1_putu(uint32_t v)
{
    char buf[11];
    int16_t n = 0;

    do
    {
        buf[n++] = (char)('0' + (v % 10UL));
        v /= 10UL;
    }
    while((0UL != v) && (n < 10));
    while(n > 0)
    {
        put_blocking((uint16_t)buf[--n]);
    }
}

void ecat_cpu1_puthex(uint32_t v, uint16_t digits)
{
    static const char hex[] = "0123456789ABCDEF";
    int16_t i;

    for(i = (int16_t)digits - 1; i >= 0; i--)
    {
        put_blocking((uint16_t)hex[(v >> (4 * i)) & 0xFUL]);
    }
}

/* ---------------------------------------------------------------------- */
/* CM log forwarding (non-blocking; fills the 16-deep SCI TX FIFO)         */
/* ---------------------------------------------------------------------- */
uint16_t ecat_cpu1_cm_log_valid(void)
{
    return(((ECAT_LOG_MAGIC == ecat_cm_log.magic) &&
            (ecat_c1_to_cm.nonce == ecat_cm_log.nonce_seen)) ? 1U : 0U);
}

uint16_t ecat_cpu1_log_at_line_start(void)
{
    return(s_line_start);
}

uint16_t ecat_cpu1_log_pump(void)
{
    uint32_t head, head2, avail, idx;
    uint16_t room, b, n = 0U;

    if(0U == ecat_cpu1_cm_log_valid())
    {
        return(0U);
    }
    do                                     /* CM writes head as one word   */
    {
        head  = ecat_cm_log.head;
        head2 = ecat_cm_log.head;
    }
    while(head != head2);

    avail = head - s_tail;
    if(0UL == avail)
    {
        return(0U);
    }
    if(avail > ECAT_LOG_RING_BYTES)
    {
        /* inconsistent (e.g. CM restarted without CPU1): resynchronise */
        s_tail = head;
        ecat_c1_to_cm.log_tail = s_tail;
        if(0U == s_line_start)
        {
            ecat_cpu1_puts("\n");
        }
        ecat_cpu1_puts("C1: [CM log resync]\n");
        s_line_start = 1U;
        return(0U);
    }

    room = 16U - (uint16_t)SCI_getTxFIFOStatus(SCIA_BASE);
    while((0UL != avail) && (room > 0U))
    {
        idx = s_tail & LOG_MASK;
        b   = ecat_cm_log.data[idx >> 1];
        b   = (0UL != (idx & 1UL)) ? ((b >> 8) & 0xFFU) : (b & 0xFFU);
        if('\n' == b)
        {
            if(room < 2U)
            {
                break;
            }
            SCI_writeCharNonBlocking(SCIA_BASE, '\r');
            room--;
        }
        SCI_writeCharNonBlocking(SCIA_BASE, b);
        room--;
        s_line_start = ('\n' == b) ? 1U : 0U;
        s_tail++;
        avail--;
        n++;
    }
    ecat_c1_to_cm.log_tail = s_tail;
    return(n);
}
