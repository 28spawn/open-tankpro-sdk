/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: pi32v2 reset entry for the Tank Pro (AC792N / WL83).
 * Derived from research on the Tank Pro v40 boot sequence. */

#ifndef OTK_BUILD_ID_ASM
#define OTK_BUILD_ID_ASM 0x4F544B31
#endif
#define OTK_TRAILER_MAGIC 0x4F544B21

    .section .text.crt0, "ax", @progbits
    .global _start
    .type _start, @function
_start:
    goto _crt0_init
    rts

_crt0_init:
    cli

    /* 0. Check the end-of-image trailer. If flashing stopped half-way the last sector will not carry this
     *    build's token: drop straight back to the USB bootloader so the pedal can be reflashed. */
    r0 = _app_trailer_start
    r1 = [r0++=4]
    r2 = OTK_TRAILER_MAGIC
    if (r1 != r2) goto _crt0_enter_uboot
    r1 = [r0++=4]
    r2 = OTK_BUILD_ID_ASM
    if (r1 != r2) goto _crt0_enter_uboot
    r1 = [r0]
    r2 = (~OTK_BUILD_ID_ASM) & 0xFFFFFFFF
    if (r1 != r2) goto _crt0_enter_uboot

    sp  = _ustack_top
    ssp = _sstack_top

    /* 1. Zero SRAM .bss */
    r3 = _bss_start
    r2 = _bss_end
    r2 = r2 - r3
    r2 = r2 >> 2
    r1 = 0
1:
    if (r2 == 0) goto 2f
    [r3++=4] = r1
    r2 += -1
    goto 1b
2:

    /* 2. Copy .data from XIP flash to SRAM */
    r4 = _data_start
    r1 = _data_load
    r2 = _data_end
    r2 = r2 - r4
    r2 = r2 >> 2
5:
    if (r2 == 0) goto 6f
    r3 = [r1++=4]
    [r4++=4] = r3
    r2 += -1
    goto 5b
6:

    /* 3. Zero SDRAM .sdram_bss (the bootloader already trained the SDRAM) */
    r3 = _sdram_bss_start
    r2 = _sdram_bss_end
    r2 = r2 - r3
    r2 = r2 >> 2
    r1 = 0
7:
    if (r2 == 0) goto 8f
    [r3++=4] = r1
    r2 += -1
    goto 7b
8:

    /* 4. CPU exception vector 1 (0x0011FE04) */
    r0 = 0x0011FE04
    r1 = otk_fault_entry
    [r0] = r1
    csync

    /* 5. C runtime entry */
    call otk_start
9:
    idle
    goto 9b

_crt0_enter_uboot:
    /* Same soft-key handoff the stock firmware uses to enter the MaskROM/UBOOT USB loader. */
    r0 = 0x0011F110
    r1 = 0xED627375
    [r0] = r1
    r0 = 0x0011F114
    r1 = 0xEF678163
    [r0] = r1
    csync
    r0 = 0x00FE0404
    r1 = [r0]
    r2 = 0x800
    r1 = r1 | r2
    [r0] = r1
    r1 = [r0]
    r2 = 0x10
    r1 = r1 | r2
    [r0] = r1
99:
    goto 99b
    .size _start, . - _start

    .section .app_trailer, "a", @progbits
    .balign 4
    .global _app_trailer_magic
_app_trailer_magic:
    .long OTK_TRAILER_MAGIC
    .long OTK_BUILD_ID_ASM
    .long (~OTK_BUILD_ID_ASM) & 0xFFFFFFFF

    .section .text.fault, "ax", @progbits
    .global otk_fault_entry
    .type otk_fault_entry, @function
otk_fault_entry:
    cli
    [--sp] = {sp, ssp, usp, icfg, psr, rets, retx, rete, reti}
    [--sp] = {r15-r0}
    r0 = sp
    r1 = otk_fault_c
    call r1
10:
    goto 10b
    .size otk_fault_entry, . - otk_fault_entry
