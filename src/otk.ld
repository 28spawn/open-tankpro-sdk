/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK linker script: Tank Pro (AC792N / WL83).
 *
 *   XIP   0x18000120  code + rodata + the load image of .data, executed in place from SPI NOR
 *   SRAM  0x00100000  .data/.bss and the stacks (top 0x11E000 and above is reserved, see below)
 *   SDRAM 0x18200000  large buffers (the 150 KiB framebuffer lives here), cached DDR
 */

ENTRY(_start)

MEMORY
{
    XIP   (rx)  : ORIGIN = 0x18000120, LENGTH = 0x130000
    SRAM  (rwx) : ORIGIN = 0x00100000, LENGTH = 0x01E000
    SDRAM (rwx) : ORIGIN = 0x18200000, LENGTH = 0x600000
}

SECTIONS
{
    .text : {
        KEEP(*(.text.crt0))
        *(.text*)
        . = ALIGN(4);
        *(.rodata*)
        . = ALIGN(4);
        _etext = .;
    } > XIP

    .data : {
        . = ALIGN(4);
        _data_start = .;
        *(.data*)
        *(.sdata*)
        . = ALIGN(4);
        _data_end = .;
    } > SRAM AT > XIP
    _data_load = LOADADDR(.data);

    .sdram_bss (NOLOAD) : {
        . = ALIGN(32);
        _sdram_bss_start = .;
        *(.sdram_bss*)
        . = ALIGN(32);
        _sdram_bss_end = .;
    } > SDRAM

    /* End-of-image commit trailer: the very last words of the flash image. */
    .app_trailer (ALIGN(LOADADDR(.data) + SIZEOF(.data), 4)) : {
        _app_trailer_start = .;
        KEEP(*(.app_trailer))
        _app_trailer_end = .;
    } > XIP

    .bss (NOLOAD) : {
        . = ALIGN(4);
        _bss_start = .;
        *(SORT_BY_ALIGNMENT(.bss*))
        *(SORT_BY_ALIGNMENT(.sbss*))
        *(COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > SRAM

    /* Core 0 stacks stay clear of the bootloader mailbox / diag area at 0x0011E000..0x0011FFFF.
     * 0x2000 = 8 KiB supervisor stack, 0x2000 = 8 KiB user stack. */
    _sstack_top = 0x0011E000;
    _ustack_top = _sstack_top - 0x2000;
    ASSERT(_bss_end + 0x2000 <= _ustack_top, "OTK: .data/.bss leave less than 8 KiB for the user stack")

    /DISCARD/ : {
        *(.comment*)
        *(.eh_frame*)
        *(.note*)
    }
}
