/*
 * cm_pd_sections.cmd -- CPU1 <-> CM process-data blocks (common/ecat_pd_ipc.h)
 * for the CM PD image (target ecat_cm_pd), linked IN ADDITION to
 * cm_soem_flash.cmd and cm_ecat_sections.cmd. Same addresses as
 * cpu1_pd_sections.cmd on CPU1 (build.py checks both .map files).
 *
 *   ecat_pd_c1 (read by the CM)  0x20080400 = CPU1TOCMMSGRAM0 + 1 KB; the
 *              first KB holds ecat_c1_to_cm (+0, 64 B) and driverlib ipc.obj's
 *              MSGRAM_CPU1_TO_CM (272 B). Must stay below 0x20080800:
 *              CPU1TOCMMSGRAM1 is read by the CM boot ROM (IPC-copy boot,
 *              cmbootrom.h:118).
 *   ecat_pd_cm (written by the CM) 0x20082800 = CMTOCPU1MSGRAM1 (unused by
 *              the boot ROMs and by the CM .cmd, which places
 *              MSGRAM_CM_TO_CPU1 in CMTOCPU1MSGRAM0 only).
 * NOINIT: the blocks carry their own validity words (magic, layout_gen,
 * sequence numbers).
 */
SECTIONS
{
    ecat_pd_c1   : > 0x20080400, type = NOINIT   /* read-only for the CM  */
    ecat_pd_cm   : > 0x20082800, type = NOINIT   /* written by the CM     */
}
