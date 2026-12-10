/*
 * Derived from Texas Instruments C2000Ware: Copyright (C) Texas Instruments
 * Incorporated - http://www.ti.com/, BSD-3-Clause (LICENSES/BSD-3-Clause-TI.txt).
 * cm_probe_flash.cmd -- CM_FLASH linker command file of the raw EtherCAT
 * probe (target ecat_cm_probe, see cm/build/targets.py). Used INSTEAD of a
 * C2000Ware .cmd (cmd_override), together with cm_ecat_sections.cmd.
 *
 * Copy of C2000Ware 26.02.00.00
 *   device_support/f2838x/common/cmd/2838x_FLASH_lnk_shared_cm.cmd
 * (the file this target linked before, chosen over 2838x_FLASH_lnk_cm.cmd
 * for the reason in cm/README.md section 4.1) with ONE change:
 *
 *   .vftable is placed in C0RAM instead of CMBANK0_SECTOR0.
 *
 * startup_cm.c's vectorTableFlash (the table VTOR points to in _FLASH
 * builds, cm.c:89) is initialised, non-const data. With --rom_model the
 * linker emits it as a cinit copy record whose run address was in flash, so
 * the table itself was never programmed (map: .vftable UNINITIALIZED at
 * 0x00200400, cm/README.md section 4.3). Any fault -- e.g. the "bkpt #0" of
 * driverlib's __error__() for a failed ASSERT in these DEBUG builds, which
 * escalates to HardFault without a debugger -- then vectored to erased
 * flash (lock-up) instead of faultISR. In C0RAM the same cinit record
 * builds a valid table before main(). Its DATA_ALIGN(1024) satisfies the
 * VTOR alignment. Same fix as cm_soem_flash.cmd (note 2 there).
 * build.py checks that vectorTableFlash ends up in C0RAM (symbol_ranges).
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
   S0RAM            : origin = 0x20000800, length = 0x000037FF
   S1RAM            : origin = 0x20004000, length = 0x00003FFF
   S2RAM            : origin = 0x20008000, length = 0x00003FFF
   S3RAM            : origin = 0x2000C000, length = 0x00003FFF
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
   .vftable         : > C0RAM             /* CHANGED: see note in the header */
   .vtable          : > S0RAM             /* Application placed vector table in RAM*/
   .text            : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1 | CMBANK0_SECTOR2, ALIGN(16)
   .cinit           : > CMBANK0_SECTOR2, ALIGN(16)
   .pinit           : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1, ALIGN(16)
   .switch          : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1, ALIGN(16)
   .sysmem          : > S2RAM

   .stack           : > C1RAM
   .ebss            : > C1RAM
   .econst          : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1, ALIGN(16)
   .esysmem         : > C1RAM
   .data            : > S3RAM
   .bss             : > S3RAM
   .const           : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1 | CMBANK0_SECTOR2, ALIGN(16)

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

    /* The following section definition are for DCSM dual core examples */
    ZONE1_RAM       : > C0RAM
    UNSECURE_RAM    : > C1RAM
}

/*
//===========================================================================
// End of file.
//===========================================================================
*/
