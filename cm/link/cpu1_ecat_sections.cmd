/*
 * cpu1_ecat_sections.cmd -- extra placement for the CPU1 companion image,
 * linked IN ADDITION to C2000Ware's unmodified
 *   device_support/f2838x/common/cmd/2838x_RAM_lnk_cpu1.cmd   (CPU1_RAM)
 *   device_support/f2838x/common/cmd/2838x_FLASH_lnk_cpu1.cmd (CPU1_FLASH)
 * which define CPUTOCMRAM (0x039000) and CMTOCPURAM (0x038000), C28x word
 * addresses of the same message RAMs the CM sees at 0x20080000 / 0x20082000.
 * See common/ecat_ipc.h and cm_ecat_sections.cmd.
 */
SECTIONS
{
    ecat_ipc_c1  : > 0x039000, type = NOINIT   /* written by CPU1           */
    ecat_ipc_log : > 0x038000, type = NOINIT   /* read-only for CPU1        */
}
