/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: LEDs.
 *   - 12 RGB WS2812-style LEDs on PA7 (3 per footswitch) driven by the LEDC0 peripheral with DMA.
 *   - 12 single-colour button LEDs behind the two 74HC595 shift registers (active low).
 */
#include "otk_priv.h"

#define OMAP_PA7_OUT REG32(0x00FC6800u + 7u * 4u) /* output crossbar for PA7 */
#define FO_LEDC0_DO  ((20u << 2) | 3u)            /* function: LEDC0 data out */
#define PORTA_HD0    REG32(0x00FC7124u)
#define PORTA_HD1    REG32(0x00FC7128u)
#define LEDCK_CLK    REG32(0x00FC3900u)
#define LEDC0_CON    REG32(0x00FC3904u)
#define LEDC0_FD     REG32(0x00FC3908u)
#define LEDC0_LP     REG32(0x00FC390Cu)
#define LEDC0_TIX    REG32(0x00FC3910u)
#define LEDC0_RSTX   REG32(0x00FC3914u)
#define LEDC0_ADR    REG32(0x00FC3918u)

#define LED_COUNT 12u
/* One frame = 12*24 bits at 800 kHz ~= 360 us, plus the reset gap. */
#define LED_FRAME_US 500u

static uint8_t s_grb[LED_COUNT * 3u] __attribute__((aligned(4))); /* SRAM: DMA reads it directly */
static uint32_t s_last_push;
static uint8_t s_pushed;
static uint16_t s_btn_mask = 0xFFFFu; /* active low: bit set = LED off */

void otk_led_init(void) {
    OMAP_PA7_OUT = FO_LEDC0_DO;
    PORTA_DIE |= (1u << 7);
    PORTA_OUT &= ~(1u << 7);
    PORTA_DIR &= ~(1u << 7);
    PORTA_HD0 &= ~(1u << 7);
    PORTA_HD1 &= ~(1u << 7);
    LEDCK_CLK  = 0x00000001u;
    LEDC0_CON  = 0x00000040u;
    LEDC0_LP   = 0u;
    LEDC0_TIX  = 0x27120B2Fu; /* WS2812 bit timing at the 360 MHz-derived LED clock */
    LEDC0_RSTX = 0x0012C000u; /* reset (latch) gap */
    otk_led_show();
}

void otk_led_rgb(unsigned led, uint8_t r, uint8_t g, uint8_t b) {
    if (led >= LED_COUNT) return;
    s_grb[led * 3u + 0u] = g;
    s_grb[led * 3u + 1u] = r;
    s_grb[led * 3u + 2u] = b;
}

/* The chain runs right-to-left: LEDs 0..2 belong to FS4, 3..5 to FS3, 6..8 to FS2, 9..11 to FS1. */
void otk_fs_led(unsigned fs, uint8_t r, uint8_t g, uint8_t b) {
    if (fs >= 4u) return;
    const unsigned first = (3u - fs) * 3u;
    for (unsigned i = 0; i < 3u; i++) otk_led_rgb(first + i, r, g, b);
}

void otk_led_clear(void) {
    for (unsigned i = 0; i < sizeof(s_grb); i++) s_grb[i] = 0;
}

void otk_led_show(void) {
    if (s_pushed) {
        const uint32_t span = LED_FRAME_US * (OTK_CPU_HZ / 1000000u);
        while ((uint32_t)(otk_ticks() - s_last_push) < span) {} /* previous frame still shifting out */
    }
    __asm__ volatile("csync" ::: "memory");
    LEDC0_CON = 0x00000040u;
    LEDC0_ADR = (uint32_t)(uintptr_t)s_grb;
    LEDC0_FD  = LED_COUNT * 24u;
    LEDC0_CON = 0x00000003u; /* enable + start */
    s_last_push = otk_ticks();
    s_pushed = 1u;
}

/* ---- button LEDs on the 74HC595 chain ---- */
void otk_btn_led_set(unsigned led, int on) {
    if (led > 15u) return;
    if (on) s_btn_mask &= (uint16_t)~(1u << led);
    else    s_btn_mask |= (uint16_t)(1u << led);
}

void otk_btn_led_mask(uint16_t on_bits) { s_btn_mask = (uint16_t)~on_bits; }

void otk_btn_led_show(void) { otk_hc595_write(s_btn_mask); }
