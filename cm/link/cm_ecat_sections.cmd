/*
 * cm_ecat_sections.cmd -- extra placement for the CM image, linked IN
 * ADDITION to C2000Ware's unmodified
 *   device_support/f2838x/common/cmd/2838x_RAM_lnk_cm.cmd   (CM_RAM)
 *   device_support/f2838x/common/cmd/2838x_FLASH_lnk_cm.cmd (CM_FLASH)
 * which define the MEMORY ranges used here (E0RAM = 0x20010000, 16 KB;
 * CPU1TOCMMSGRAM0 = 0x20080000; CMTOCPU1MSGRAM0 = 0x20082000).
 *
 * EMAC DMA buffers must be in E0 or S0..S3 (SPRSP14E 8.3.8.9), never in the
 * CPU-only C0/C1 RAM (8.3.8.8). E0 is unused by both C2000Ware CM command
 * files. NOINIT: nic_open() clears the buffers itself (E0 has ECC).
 *
 * The CPU1<->CM shared objects (common/ecat_ipc.h) are BOUND to the start
 * of the message RAMs; the same addresses are bound on CPU1 by
 * cpu1_ecat_sections.cmd. Other users of the same RAMs (driverlib ipc.obj
 * queues in MSGRAM_CPU1_TO_CM / MSGRAM_CM_TO_CPU1) are placed around them.
 */
SECTIONS
{
    .nicbuf_rx   : > E0RAM, type = NOINIT, ALIGN(32)
    .nicbuf_tx   : > E0RAM, type = NOINIT, ALIGN(32)

    ecat_ipc_c1  : > 0x20080000, type = NOINIT   /* read-only for the CM  */
    ecat_ipc_log : > 0x20082000, type = NOINIT   /* written by the CM     */
}
