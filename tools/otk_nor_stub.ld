/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
MEMORY {
    SRAM (rwx) : ORIGIN = 0x00110000, LENGTH = 0x00000F00
}

SECTIONS {
    .text 0x00110000 : {
        *(.text.entry)
        *(.text*)
        . = ALIGN(4);
        *(.rodata*)
    } > SRAM

    /DISCARD/ : {
        *(.comment*)
        *(.eh_frame*)
        *(.note*)
    }
}
