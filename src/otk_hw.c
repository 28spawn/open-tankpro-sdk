/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: start-up, timing, recovery. */
#include "otk_priv.h"

#ifndef OTK_BUILD_ID
#define OTK_BUILD_ID 0u
#endif

uint32_t otk_build_id(void) { return OTK_BUILD_ID; }

/* ------------------------------------------------------------------ */
/* Recovery                                                            */
/* ------------------------------------------------------------------ */
void otk_reboot_to_bootloader(void) {
    /* Soft-key handoff to WL83 UBOOT1.00 (identical to the stock firmware's). */
    REG32(0x0011F110u) = 0xED627375u;
    REG32(0x0011F114u) = 0xEF678163u;
    __asm__ volatile("csync");
    REG32(0x00FE0404u) |= 0x800u;
    REG32(0x00FE0404u) |= 0x10u;
    for (;;) {}
}

__attribute__((weak)) void otk_fault_hook(uint32_t *saved_regs) {
    (void)saved_regs;
    otk_reboot_to_bootloader();
}

void otk_fault_c(uint32_t *saved_regs) {
    otk_fault_hook(saved_regs);
    otk_reboot_to_bootloader();
}

/* ------------------------------------------------------------------ */
/* Time                                                                */
/* ------------------------------------------------------------------ */
#define TICKS_PER_MS (OTK_CPU_HZ / 1000u)
#define TICKS_PER_US (OTK_CPU_HZ / 1000000u)

static uint32_t s_last_ticks;
static uint32_t s_ms;
static uint32_t s_rem; /* ticks not yet worth a millisecond */

void otk_time_init(void) {
    TTMR0_PRD = 0xFFFFFFFFu;
    TTMR0_CNT = 0u;
    TTMR0_CON = 1u;
    s_last_ticks = 0u;
    s_ms = 0u;
    s_rem = 0u;
}

uint32_t otk_ticks(void) { return TTMR0_CNT; }

uint32_t otk_millis(void) {
    const uint32_t now = TTMR0_CNT;
    const uint32_t delta = now - s_last_ticks; /* wraps correctly while polled every < 11.9 s */
    s_last_ticks = now;
    const uint32_t total = delta + s_rem;
    const uint32_t ms = total / TICKS_PER_MS;
    s_ms += ms;
    s_rem = total - ms * TICKS_PER_MS;
    return s_ms;
}

void otk_delay_us(uint32_t us) {
    while (us > 0u) {
        const uint32_t chunk = us > 1000000u ? 1000000u : us;
        const uint32_t t0 = TTMR0_CNT, span = chunk * TICKS_PER_US;
        while ((uint32_t)(TTMR0_CNT - t0) < span) {}
        us -= chunk;
    }
}

void otk_delay_ms(uint32_t ms) {
    while (ms > 0u) {
        const uint32_t chunk = ms > 1000u ? 1000u : ms;
        otk_delay_us(chunk * 1000u);
        ms -= chunk;
    }
}

/* ------------------------------------------------------------------ */
/* C entry (called from otk_crt0.S after .bss/.data/SDRAM are set up)   */
/* ------------------------------------------------------------------ */
/* Core/analog supply setup, in the order the stock firmware writes it (PMU registers 0x30/0x36/0x37, voltage
 * fields in 0x06/0x08, analog rails AVD28 = 0x1B and AVD18 = 0x1A). The codec and SARADC sit on these rails. */
static void p33_field(uint16_t reg, uint8_t pos, uint8_t width, uint8_t val) {
    const uint8_t mask = (uint8_t)(((1u << width) - 1u) << pos);
    const uint8_t cur = otk_p33_read(reg);
    otk_p33_write(reg, (uint8_t)((cur & (uint8_t)~mask) | ((uint8_t)(val << pos) & mask)));
}

static void power_init(void) {
    otk_p33_write(0x0030u, 0x29u);
    otk_p33_write(0x0036u, 0x00u);
    otk_p33_write(0x0037u, 0x02u);
    p33_field(0x0006u, 4u, 2u, 0u);
    p33_field(0x0006u, 0u, 3u, 6u);
    p33_field(0x0008u, 0u, 3u, 5u);
    otk_p33_write(0x001Bu, 0x0Du);
    otk_p33_write(0x001Au, 0x0Du);
    for (volatile uint32_t d = 0u; d < 40000u; d++) {}   /* >= 100 us */
    otk_p33_or(0x001Au, 0x02u);
    otk_p33_or(0x001Bu, 0x02u);
}

void otk_start(void) {
    /* 1. The bootloader leaves the PMU watchdog armed (it would reset the pedal after ~2 s). Disable it. */
    otk_p33_and(0x0018u, 0xEFu); /* clear WDT_EN */
    otk_p33_or(0x0018u, 0x40u);  /* WDT_CLR */

    power_init();

    /* 2. Power-hold / analog rail enable on PE3 (IO_MAP: PE3 is also matrix row 0, driven by the key scan). */
    PORTE_DIE |= (1u << 3);
    PORTE_OUT |= (1u << 3);
    PORTE_DIR &= ~(1u << 3);

    /* 3. Recovery first: HOME+SAVE or FS1+FS4 held at power-on => USB bootloader, before anything can hang. */
    otk_keys_init();
    if (otk_keys_boot_combo()) otk_reboot_to_bootloader();

    /* 4. Timer, then the display. */
    otk_time_init();
    otk_lcd_init();
    otk_led_init();
    otk_adc_init();

    main();

    /* main() returned: idle but keep the recovery combo alive. */
    for (;;) otk_update();
}
