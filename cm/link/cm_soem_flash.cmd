/*
 * Derived from Texas Instruments C2000Ware: Copyright (C) Texas Instruments
 * Incorporated - http://www.ti.com/, BSD-3-Clause (LICENSES/BSD-3-Clause-TI.txt).
 * cm_soem_flash.cmd -- CM_FLASH linker command file for the SOEM images
 * (targets ecat_cm_slaveinfo*, see cm/build/targets.py). Used INSTEAD of a
 * C2000Ware .cmd (cmd_override), together with cm_ecat_sections.cmd
 * (EMAC DMA buffers in E0RAM, CPU1<->CM blocks bound in the MSGRAMs).
 *
 * Derived from C2000Ware 26.02.00.00
 *   device_support/f2838x/common/cmd/2838x_FLASH_combined_sxram_lnk_cm.cmd
 * (MEMORY copied unchanged: S0..S3 combined into one SxRAM range so the
 * ~32 KB SOEM context fits). Changes in SECTIONS, and why:
 *  1. More flash: .text in sectors 4..5 (128 KB), .const in 1..3 (48 KB);
 *     TI's file allows sectors 0..1 only (32 KB) and SOEM + driverlib
 *     Ethernet + RTS is larger. Sector 0 holds only the small sections
 *     (.cinit, .pinit, .switch, the .TI.ramfunc load image), so .cinit can
 *     no longer be squeezed out by .text (the #10099 failure of the stock
 *     .cmd, cm/README.md section 4.1).
 *  2. .vftable (startup_cm.c vectorTableFlash, the table VTOR points to in
 *     _FLASH builds, cm.c:89) is placed in C0RAM instead of flash. The
 *     table is initialised, non-const data; with --rom_model the linker
 *     emits it as a cinit copy record, so in flash its run image is never
 *     programmed (seen in the map of every CM_FLASH image, cm/README.md
 *     section 4.3) and a fault would vector into erased flash. In RAM the
 *     same cinit record produces a valid table before main(). Its
 *     DATA_ALIGN(1024) satisfies the VTOR alignment.
 *  3. .stack stays in C1RAM; the stack size comes from build.py
 *     (--stack_size, 4 KB for the SOEM images). .sysmem: heap size 0.
 */
MEMORY
{
   /* Flash sectors */
   CMBANK0_RESETISR : origin = 0x00200000, length = 0x00000008 /* Boot to Flash Entry Point */
   CMBANK0_SECTOR0  : origin = 0x00200008, length = 0x00003FF7
   CMBANK0_SECTOR1  : origin = 0x00204000, length = 0x00004000
   CMBANK0_SECTOR2  : origin = 0x00208000, length = 0x00004000
   CMBANK0_SECTOR3  : origin = 0x0020C000, length = 0x00004000
   CMBANK0_SECTOR4  : origin = 0x00210000, length = 0x00010000
   CMBANK0_SECTOR5  : origin = 0x00220000, length = 0x00010000
   CMBANK0_SECTOR6  : origin = 0x00230000, length = 0x00010000
   CMBANK0_SECTOR7  : origin = 0x00240000, length = 0x00010000
   CMBANK0_SECTOR8  : origin = 0x00250000, length = 0x00010000
   CMBANK0_SECTOR9  : origin = 0x00260000, length = 0x00010000
   CMBANK0_SECTOR10 : origin = 0x00270000, length = 0x00004000
   CMBANK0_SECTOR11 : origin = 0x00274000, length = 0x00004000
   CMBANK0_SECTOR12 : origin = 0x00278000, length = 0x00004000
   CMBANK0_SECTOR13 : origin = 0x0027C000, length = 0x00004000

   C1RAM            : origin = 0x1FFFC000, length = 0x00001FFF
   C0RAM            : origin = 0x1FFFE000, length = 0x00001FFF

   BOOT_RSVD        : origin = 0x20000000, length = 0x00000800 /* Part of S0, BOOT rom will use this for stack */
   SxRAM            : origin = 0x20000808, length = 0x0000F7F8
   E0RAM            : origin = 0x20010000, length = 0x00003FFF

   CPU1TOCMMSGRAM0  : origin = 0x20080000, length = 0x00000800
   CPU1TOCMMSGRAM1  : origin = 0x20080800, length = 0x00000800
   CMTOCPU1MSGRAM0  : origin = 0x20082000, length = 0x00000800
   CMTOCPU1MSGRAM1  : origin = 0x20082800, length = 0x00000800
   CPU2TOCMMSGRAM0  : origin = 0x20084000, length = 0x00000800
   CPU2TOCMMSGRAM1  : origin = 0x20084800, length = 0x00000800
   CMTOCPU2MSGRAM0  : origin = 0x20086000, length = 0x00000800
   CMTOCPU2MSGRAM1  : origin = 0x20086800, length = 0x00000800
}

SECTIONS
{
   .resetisr        : > CMBANK0_RESETISR, ALIGN(16)
   .cinit           : > CMBANK0_SECTOR0, ALIGN(16)
   .vftable         : > C0RAM              /* see note 2 above */
   .vtable          : > C0RAM
   .pinit           : > CMBANK0_SECTOR0, ALIGN(16)
   .switch          : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1, ALIGN(16)
   .const           : >> CMBANK0_SECTOR1 | CMBANK0_SECTOR2 | CMBANK0_SECTOR3, ALIGN(16)
   .econst          : >> CMBANK0_SECTOR1 | CMBANK0_SECTOR2 | CMBANK0_SECTOR3, ALIGN(16)
   .text            : >> CMBANK0_SECTOR4 | CMBANK0_SECTOR5, ALIGN(16)
   .sysmem          : > SxRAM

   .stack           : > C1RAM
   .ebss            : > C1RAM
   .esysmem         : > C1RAM
   .data            : > SxRAM
   .bss             : > SxRAM

    MSGRAM_CM_TO_CPU1 : > CMTOCPU1MSGRAM0, type=NOINIT
    MSGRAM_CM_TO_CPU2 : > CMTOCPU2MSGRAM0, type=NOINIT
    MSGRAM_CPU1_TO_CM : > CPU1TOCMMSGRAM0, type=NOINIT
    MSGRAM_CPU2_TO_CM : > CPU2TOCMMSGRAM0, type=NOINIT

    .TI.ramfunc : {} LOAD = CMBANK0_SECTOR0,
                     RUN = C0RAM,
                     LOAD_START(RamfuncsLoadStart),
                     LOAD_SIZE(RamfuncsLoadSize),
                     LOAD_END(RamfuncsLoadEnd),
                     RUN_START(RamfuncsRunStart),
                     RUN_SIZE(RamfuncsRunSize),
                     RUN_END(RamfuncsRunEnd),
                     ALIGN(16)
}
