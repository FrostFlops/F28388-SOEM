/* 02_soem_probe link probe (probe3 variant: .text starts in SECTOR1 so .cinit fits SECTOR0): adapted (copy, not modified in place) from
 * C2000Ware 26.02 device_support/f2838x/common/cmd/2838x_FLASH_combined_sxram_lnk_cm.cmd
 * Memory map identical; .text allowed to spill into more flash sectors and
 * the SOEM context lands in combined S0..S3 RAM (SxRAM, 0xF7F8 bytes).
 * Derived from Texas Instruments C2000Ware: Copyright (C) Texas Instruments
 * Incorporated - http://www.ti.com/, BSD-3-Clause (LICENSES/BSD-3-Clause-TI.txt). */
MEMORY
{
   CMBANK0_RESETISR : origin = 0x00200000, length = 0x00000008
   CMBANK0_SECTOR0  : origin = 0x00200008, length = 0x00003FF8
   CMBANK0_SECTOR1  : origin = 0x00204000, length = 0x00004000
   CMBANK0_SECTOR2  : origin = 0x00208000, length = 0x00004000
   CMBANK0_SECTOR3  : origin = 0x0020C000, length = 0x00004000
   CMBANK0_SECTOR4  : origin = 0x00210000, length = 0x00010000
   CMBANK0_SECTOR5  : origin = 0x00220000, length = 0x00010000
   C1RAM            : origin = 0x1FFFC000, length = 0x00002000
   C0RAM            : origin = 0x1FFFE000, length = 0x00002000
   BOOT_RSVD        : origin = 0x20000000, length = 0x00000800
   SxRAM            : origin = 0x20000808, length = 0x0000F7F8
   E0RAM            : origin = 0x20010000, length = 0x00004000
}
SECTIONS
{
   .resetisr : > CMBANK0_RESETISR
   .vftable  : > CMBANK0_SECTOR0, ALIGN(16)
   .text     : >> CMBANK0_SECTOR1 | CMBANK0_SECTOR2 | CMBANK0_SECTOR3 | CMBANK0_SECTOR4 | CMBANK0_SECTOR5, ALIGN(16)
   .cinit    : > CMBANK0_SECTOR0 | CMBANK0_SECTOR5, ALIGN(16)
   .pinit    : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1, ALIGN(16)
   .switch   : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1 | CMBANK0_SECTOR4, ALIGN(16)
   .const    : >> CMBANK0_SECTOR0 | CMBANK0_SECTOR1 | CMBANK0_SECTOR4, ALIGN(16)
   .ARM.exidx : > CMBANK0_SECTOR4
   .stack    : > C1RAM
   .sysmem   : > E0RAM
   .data     : > SxRAM
   .bss      : > SxRAM
}
