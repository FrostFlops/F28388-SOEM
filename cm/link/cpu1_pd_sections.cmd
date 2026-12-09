/*
 * cpu1_pd_sections.cmd -- CPU1 <-> CM process-data blocks
 * (common/ecat_pd_ipc.h) for the CPU1 PD image (target ecat_cpu1_esc_pd),
 * linked IN ADDITION to C2000Ware's 2838x_{RAM,FLASH}_lnk_cpu1.cmd and
 * cpu1_ecat_sections.cmd. C28x word addresses of the CM's
 * 0x20080400 / 0x20082800 (cm_pd_sections.cmd):
 *   ecat_pd_c1  0x039200 = CPUXTOCMMSGRAM0_BASE 0x39000 + 0x200 words (written by CPU1)
 *   ecat_pd_cm  0x038400 = CMTOCPUXMSGRAM1_BASE                (read-only for CPU1)
 * (driverlib/inc/hw_memmap.h).
 */
SECTIONS
{
    ecat_pd_c1   : > 0x039200, type = NOINIT   /* written by CPU1           */
    ecat_pd_cm   : > 0x038400, type = NOINIT   /* read-only for CPU1        */
}
