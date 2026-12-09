/*
 * ecat_cpu1.h -- CPU1 (C28x) side of the CM EtherCAT master setup.
 *
 * Reusable pieces, so that a later CPU1 firmware (e.g. the ESC slave init
 * planned for this card) can link ecat_cpu1.c instead of copying it:
 *   ecat_cpu1_enet_setup()   ENETCLK + J4 PHY MII/MDIO pinmux + PHY pins
 *   ecat_cpu1_handshake()    fill the CPU1->CM MSGRAM block (before boot)
 *   ecat_cpu1_boot_cm()      Device_bootCM() with the matching boot mode
 *   ecat_cpu1_log_init()/ecat_cpu1_log_pump()
 *                            SCIA (XDS100v2 virtual COM port) + forwarding
 *                            of the CM log ring
 */
#ifndef ECAT_CPU1_H
#define ECAT_CPU1_H

#include <stdint.h>

/* ---- build-time options (-D in build/targets.py) ----------------------- */
#ifndef ECAT_PHY_RESET_PULSE
#define ECAT_PHY_RESET_PULSE     1     /* pulse J4 PHY RESET_N low first    */
#endif
#ifndef ECAT_MII_QUAL_ASYNC
#define ECAT_MII_QUAL_ASYNC      0     /* 1: GPIO_QUAL_ASYNC on MII inputs  */
#endif                                 /* (TI's enet config leaves default) */
#ifndef ECAT_LOG_BAUD
#define ECAT_LOG_BAUD            115200UL
#endif
#ifndef ECAT_CM_BOOT_FROM_FLASH        /* default follows the CPU1 config   */
#ifdef _FLASH
#define ECAT_CM_BOOT_FROM_FLASH  1
#else
#define ECAT_CM_BOOT_FROM_FLASH  0
#endif
#endif

/* GPIOs (C2000Ware cm_common_config_c28x.c:89-128, controlCARD J4 / U17) */
#define ECAT_GPIO_PHY_PWDN       108U  /* DP83822 INT/PWDN, board pull-up    */
#define ECAT_GPIO_PHY_RESETN     119U  /* DP83822 RESET_N                    */

uint32_t ecat_cpu1_enet_setup(void);       /* returns ECAT_C1F_* flags      */
/* allow_phy_reset = 0: never pulse the PHY's RESET_N (CM already running) */
uint32_t ecat_cpu1_enet_setup_ex(uint16_t allow_phy_reset);
uint16_t ecat_cpu1_cm_running(void);       /* 1: CM is out of reset         */
void     ecat_cpu1_handshake(uint32_t flags);
/* CM already running: keep nonce/heartbeat/log_tail, update the flags;
 * returns 0 (nothing done) if the block in MSGRAM is not valid */
uint16_t ecat_cpu1_handshake_resume(uint32_t flags);
void     ecat_cpu1_boot_cm(void);
void     ecat_cpu1_log_init(void);
void     ecat_cpu1_puts(const char *s);    /* blocking, CPU1's own lines    */
void     ecat_cpu1_putu(uint32_t v);
void     ecat_cpu1_puthex(uint32_t v, uint16_t digits);
uint16_t ecat_cpu1_log_pump(void);         /* non-blocking, returns chars   */
uint16_t ecat_cpu1_log_at_line_start(void);
uint16_t ecat_cpu1_cm_log_valid(void);
void     ecat_cpu1_heartbeat(void);

#endif /* ECAT_CPU1_H */
