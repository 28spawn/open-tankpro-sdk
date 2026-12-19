/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK: 5x5 key matrix, the 4 rotary encoders that share it, and the recovery combo. */
#include "otk_priv.h"

/* Bits of the raw 25-bit matrix word that are plain switches (encoder phases excluded). */
#define MATRIX_SW_MASK 0x007B9CEFu

static uint32_t s_down, s_pressed, s_released;
static uint32_t s_combo_since; /* otk_millis() when HOME+SAVE became held, 0 if not */

/* Encoders: phase A/B bit positions inside the raw (active-low) matrix word. */
static const uint8_t k_enc_a[OTK_ENC_COUNT] = { 18, 13, 14, 24 };
static const uint8_t k_enc_b[OTK_ENC_COUNT] = { 23,  8,  9,  4 };
#define ENC_TICKS_PER_DETENT 4

static uint8_t s_enc_prev[OTK_ENC_COUNT];
static int8_t  s_enc_acc[OTK_ENC_COUNT];
static int8_t  s_enc_dir[OTK_ENC_COUNT];
static int32_t s_enc_delta[OTK_ENC_COUNT];
static int32_t s_enc_pos[OTK_ENC_COUNT];

static uint32_t matrix_scan_all(void);

static uint8_t enc_phase(uint32_t raw, unsigned n) {
    return (uint8_t)(((raw >> k_enc_a[n]) & 1u) | (((raw >> k_enc_b[n]) & 1u) << 1));
}

void otk_keys_init(void) {
    const uint32_t col_bits = (1u << 5) | (1u << 6) | (1u << 9) | (1u << 10) | (1u << 11);
    PORTA_DIE |= col_bits;      /* columns: inputs with pull-ups */
    PORTA_DIR |= col_bits;
    PORTA_PD0 &= ~col_bits;
    PORTA_PU0 |= col_bits;

    /* Rows: PE3, PA4, PA8, PF2, P33:PP0, idle high. */
    PORTE_DIE |= (1u << 3); PORTE_OUT |= (1u << 3); PORTE_DIR &= ~(1u << 3);
    PORTA_DIE |= (1u << 4) | (1u << 8);
    PORTA_OUT |= (1u << 4) | (1u << 8);
    PORTA_DIR &= ~((1u << 4) | (1u << 8));
    PFTZ_DIE |= (1u << 2); PFTZ_OUT |= (1u << 2); PFTZ_DIR &= ~(1u << 2);
    otk_p33_and(0x809Du, 0xFEu);
    otk_p33_and(0x809Eu, 0xFEu);
    otk_p33_and(0x809Bu, 0xFEu);
    otk_p33_or(0x809Au, 0x01u);

    const uint32_t raw = matrix_scan_all();
    for (unsigned n = 0; n < OTK_ENC_COUNT; n++) {
        s_enc_prev[n] = enc_phase(raw, n);
        s_enc_acc[n] = 0; s_enc_dir[n] = 0; s_enc_delta[n] = 0; s_enc_pos[n] = 0;
    }
}

static uint32_t matrix_scan_all(void) {
    uint32_t m = 0u;
    for (uint32_t row = 0u; row < 5u; row++) {
        PORTE_BSR = 0x00000008u; /* PE3 high */
        PORTA_BSR = 0x00000110u; /* PA4, PA8 high */
        PFTZ_BSR  = 0x00000004u; /* PF2 high */
        /* This slow PMU-bus write doubles as the settle time that stops a closed contact ghosting into
         * the next row. Do not remove it without adding an equivalent delay. */
        otk_p33_or(0x809Au, 0x01u);

        if      (row == 0u) PORTE_BSR = 0x00080000u;
        else if (row == 1u) PORTA_BSR = 0x00100000u;
        else if (row == 2u) PORTA_BSR = 0x01000000u;
        else if (row == 3u) PFTZ_BSR  = 0x00040000u;
        else                otk_p33_and(0x809Au, 0xFEu);

        for (volatile int d = 0; d < 120; d++) __asm__ volatile("nop");

        const uint32_t pa = PORTA_IN;
        const uint32_t cols = ((pa >> 5) & 0x03u) | ((pa >> 7) & 0x1Cu);
        m |= (cols << (row * 5u));
    }
    PORTE_BSR = 0x00000008u;
    PORTA_BSR = 0x00000110u;
    PFTZ_BSR  = 0x00000004u;
    otk_p33_or(0x809Au, 0x01u);
    return m;
}

uint32_t otk_keys(void) { return (~matrix_scan_all()) & MATRIX_SW_MASK; }

int otk_keys_boot_combo(void) {
    const uint32_t sw = otk_keys();
    const uint32_t hs = OTK_KEY(OTK_KEY_HOME) | OTK_KEY(OTK_KEY_SAVE);
    const uint32_t ad = OTK_KEY(OTK_KEY_FS1) | OTK_KEY(OTK_KEY_FS4);
    return ((sw & hs) == hs) || ((sw & ad) == ad);
}

/* Gray-code decoder: a move between adjacent phases is +/-1, a skipped state repeats the last direction. */
static void enc_feed(unsigned n, uint8_t ph) {
    static const int8_t k_dir[16] = { 0,-1,+1,0, +1,0,0,-1, -1,0,0,+1, 0,+1,-1,0 };
    const uint8_t prev = s_enc_prev[n] & 3u;
    if (prev == ph) return;
    s_enc_prev[n] = ph;
    int8_t d = k_dir[(prev << 2) | ph];
    if (d == 0) {
        d = (int8_t)(2 * s_enc_dir[n]);
        if (d == 0) return;
    } else {
        d = (int8_t)-d;          /* hardware wiring: clockwise reads as negative */
        s_enc_dir[n] = d;
    }
    s_enc_acc[n] = (int8_t)(s_enc_acc[n] + d);
    while (s_enc_acc[n] >= ENC_TICKS_PER_DETENT) { s_enc_acc[n] -= ENC_TICKS_PER_DETENT; s_enc_delta[n]++; s_enc_pos[n]++; }
    while (s_enc_acc[n] <= -ENC_TICKS_PER_DETENT) { s_enc_acc[n] += ENC_TICKS_PER_DETENT; s_enc_delta[n]--; s_enc_pos[n]--; }
}

/* Provided by otk_usb_midi.c; harmless when the USB module is not initialised. */
extern void otk_usb_midi_poll(void) __attribute__((weak));

void otk_update(void) {
    if (otk_usb_midi_poll) otk_usb_midi_poll();
    otk_adc_poll();
    const uint32_t raw = matrix_scan_all();
    for (unsigned n = 0; n < OTK_ENC_COUNT; n++) enc_feed(n, enc_phase(raw, n));

    const uint32_t now = (~raw) & MATRIX_SW_MASK;
    s_pressed  = now & ~s_down;
    s_released = s_down & ~now;
    s_down = now;

    /* Recovery combo: HOME + SAVE held for one second. */
    const uint32_t hs = OTK_KEY(OTK_KEY_HOME) | OTK_KEY(OTK_KEY_SAVE);
    const uint32_t t = otk_millis();
    if ((now & hs) == hs) {
        if (s_combo_since == 0u) s_combo_since = t ? t : 1u;
        else if ((uint32_t)(t - s_combo_since) >= 1000u) otk_reboot_to_bootloader();
    } else {
        s_combo_since = 0u;
    }
}

uint32_t otk_keys_down(void)     { return s_down; }
uint32_t otk_keys_pressed(void)  { return s_pressed; }
uint32_t otk_keys_released(void) { return s_released; }

int otk_enc_delta(unsigned n) {
    if (n >= OTK_ENC_COUNT) return 0;
    const int d = (int)s_enc_delta[n];
    s_enc_delta[n] = 0;
    return d;
}
int32_t otk_enc_position(unsigned n) { return n < OTK_ENC_COUNT ? s_enc_pos[n] : 0; }

const char *otk_key_name(unsigned key) {
    switch (key) {
    case OTK_KEY_DS:   return "DS";
    case OTK_KEY_HOME: return "HOME";
    case OTK_KEY_CAB:  return "CAB";
    case OTK_KEY_PARA: return "PARA";
    case OTK_KEY_EQ:   return "EQ";
    case OTK_KEY_SAVE: return "SAVE";
    case OTK_KEY_REV:  return "REV";
    case OTK_KEY_MOD:  return "MOD";
    case OTK_KEY_FX1:  return "FX1";
    case OTK_KEY_DLY:  return "DLY";
    case OTK_KEY_FS4:  return "FS4";
    case OTK_KEY_FS2:  return "FS2";
    case OTK_KEY_WAH:  return "WAH";
    case OTK_KEY_AMP:  return "AMP";
    case OTK_KEY_FS3:  return "FS3";
    case OTK_KEY_FS1:  return "FS1";
    case OTK_KEY_FX2:  return "FX2";
    default:           return "?";
    }
}
