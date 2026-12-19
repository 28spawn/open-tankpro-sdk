/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: analog inputs on the 10-bit SARADC (MASTER knob, EXP pedal jack, one spare input). */
#include "otk_priv.h"

#define PORTD_PU0 REG32(0x00FC7414u)
#define PORTD_PD0 REG32(0x00FC741Cu)
#define PORTE_PU0 REG32(0x00FC7514u)
#define PORTE_PD0 REG32(0x00FC751Cu)
#define ADC_CON   REG32(0x00FC4000u)   /* bit 6 start, bit 7 done; low half selects the channel */
#define ADC_RES   REG32(0x00FC4004u)   /* 10-bit result */

static const uint32_t k_ch_con[3] = { 0xB040F804u, 0xB020F804u, 0xB038F804u };
static uint16_t s_raw[3];
static uint8_t s_ch, s_primed, s_started;

void otk_adc_init(void) {
    /* PE4, PE5, PD8 as analog inputs: digital input off, direction = input, no pulls. */
    PORTE_DIE &= ~((1u << 4) | (1u << 5));
    PORTE_DIR |=  ((1u << 4) | (1u << 5));
    PORTE_PU0 &= ~((1u << 4) | (1u << 5));
    PORTE_PD0 &= ~((1u << 4) | (1u << 5));
    PORTD_DIE &= ~(1u << 8);
    PORTD_DIR |= (1u << 8);
    PORTD_PU0 &= ~(1u << 8);
    PORTD_PD0 &= ~(1u << 8);
    s_ch = 0u; s_primed = 0u;
    ADC_CON = k_ch_con[0] | (1u << 6);
    s_started = 1u;
}

/* Non-blocking round robin: collect a finished conversion, then start the next channel. */
void otk_adc_poll(void) {
    if (!s_started || !(ADC_CON & (1u << 7))) return;
    const uint16_t raw = (uint16_t)(ADC_RES & 0x3FFu);
    const uint8_t ch = s_ch;
    if (!s_primed) {
        s_raw[ch] = raw;
        if (ch == 2u) s_primed = 1u;
    } else {
        s_raw[ch] = (uint16_t)((s_raw[ch] * 7u + raw) >> 3);   /* 1/8 smoothing */
    }
    s_ch = (uint8_t)((ch + 1u) % 3u);
    ADC_CON = k_ch_con[s_ch] | (1u << 6);
}

uint16_t otk_adc(unsigned ch) { return ch < 3u ? s_raw[ch] : 0u; }
