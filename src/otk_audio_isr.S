/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: interrupt glue for the audio stream (and the global interrupt enable switch). */

    .section .text.isr_audio, "ax", @progbits
    .global otk_audio_isr
    .type otk_audio_isr, @function
otk_audio_isr:
    [--sp] = {psr, rets, reti}
    [--sp] = {r15-r0}
    call otk_audio_isr_c
    {r15-r0} = [sp++]
    {psr, rets, reti} = [sp++]
    csync
    rti
    .size otk_audio_isr, . - otk_audio_isr

    .section .text.irq_en, "ax", @progbits
    .global otk_irq_enable
    .type otk_irq_enable, @function
otk_irq_enable:
    r0 = icfg
    r1 = 0x100
    r0 = r0 | r1
    icfg = r0
    csync
    sti
    rts
    .size otk_irq_enable, . - otk_irq_enable

    .global otk_irq_disable
    .type otk_irq_disable, @function
otk_irq_disable:
    cli
    rts
    .size otk_irq_disable, . - otk_irq_disable
