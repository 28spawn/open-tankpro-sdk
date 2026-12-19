/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/*
 * Open TankPro SDK (OTK) - public API.
 *
 * Target: M-VAVE Tank Pro (Jieli AC792N / WL83, pi32v2 @ 360 MHz, 320x240 ST7789V LCD).
 * Scope : boot, timing, display, footswitch/button matrix, recovery. Nothing else.
 *         (No audio engine, Bluetooth, USB, Wi-Fi, NAND or synth.)
 *
 * A program is just:
 *
 *     #include "otk.h"
 *     int main(void) {
 *         otk_clear(OTK_BLACK);
 *         otk_text(8, 8, "HELLO WORLD", OTK_WHITE, OTK_BLACK, 3);
 *         otk_present();
 *         for (;;) otk_update();
 *     }
 */
#ifndef OTK_H
#define OTK_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Display                                                             */
/* ------------------------------------------------------------------ */
#define OTK_LCD_W 320u
#define OTK_LCD_H 240u

typedef uint16_t otk_color_t; /* RGB565, natural byte order */
#define OTK_RGB(r, g, b) ((otk_color_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | (((b) & 0xFF) >> 3)))
#define OTK_BLACK  OTK_RGB(0, 0, 0)
#define OTK_WHITE  OTK_RGB(255, 255, 255)
#define OTK_RED    OTK_RGB(255, 0, 0)
#define OTK_GREEN  OTK_RGB(0, 255, 0)
#define OTK_BLUE   OTK_RGB(0, 0, 255)
#define OTK_YELLOW OTK_RGB(255, 255, 0)
#define OTK_CYAN   OTK_RGB(0, 255, 255)
#define OTK_GREY   OTK_RGB(128, 128, 128)

/* The 320x240 framebuffer (row-major, natural RGB565). Draw into it freely, then call otk_present(). */
otk_color_t *otk_fb(void);
void otk_clear(otk_color_t c);
void otk_pixel(int x, int y, otk_color_t c);
void otk_fill_rect(int x, int y, int w, int h, otk_color_t c);
void otk_rect(int x, int y, int w, int h, otk_color_t c); /* 1 px outline */
/* Built-in 5x7 font (upper-case, digits, basic punctuation; lower-case maps to upper-case).
 * scale 1 => 6x7 px cell, scale 2 => 12x14 ... */
void otk_text(int x, int y, const char *s, otk_color_t fg, otk_color_t bg, int scale);
int  otk_text_width(const char *s, int scale);
void otk_u32(int x, int y, uint32_t v, otk_color_t fg, otk_color_t bg, int scale);
void otk_hex32(int x, int y, uint32_t v, otk_color_t fg, otk_color_t bg, int scale);
/* Push the whole framebuffer to the panel (blocking, ~10 ms class). */
void otk_present(void);
void otk_backlight(int on);

/* ------------------------------------------------------------------ */
/* Time                                                                */
/* ------------------------------------------------------------------ */
#define OTK_CPU_HZ 360000000u
uint32_t otk_ticks(void);    /* raw 360 MHz free-running counter (wraps every ~11.9 s) */
uint32_t otk_millis(void);   /* ms since boot; call at least once every ~10 s to stay correct */
void     otk_delay_ms(uint32_t ms);
void     otk_delay_us(uint32_t us);

/* ------------------------------------------------------------------ */
/* Buttons and footswitches (5x5 matrix)                               */
/* ------------------------------------------------------------------ */
#define OTK_KEY_DS     0u
#define OTK_KEY_HOME   1u
#define OTK_KEY_CAB    2u
#define OTK_KEY_PARA   3u
#define OTK_KEY_EQ     5u
#define OTK_KEY_SAVE   6u
#define OTK_KEY_REV    7u
#define OTK_KEY_MOD    10u
#define OTK_KEY_FX1    11u
#define OTK_KEY_DLY    12u
#define OTK_KEY_FS4    15u
#define OTK_KEY_FS2    16u
#define OTK_KEY_WAH    17u
#define OTK_KEY_AMP    19u
#define OTK_KEY_FS3    20u
#define OTK_KEY_FS1    21u
#define OTK_KEY_FX2    22u
#define OTK_KEY(n)     (1u << (n))

const char *otk_key_name(unsigned key);
/* Currently held keys, one bit per OTK_KEY_*. Does one matrix scan (~tens of us). */
uint32_t otk_keys(void);

/*
 * Housekeeping call: put it in your main loop. It scans the keys, records edges and enforces the
 * recovery combo (HOME + SAVE held for 1 s => reboot into the USB bootloader).
 */
void     otk_update(void);
uint32_t otk_keys_down(void);     /* held as of the last otk_update() */
uint32_t otk_keys_pressed(void);  /* went down during the last otk_update() */
uint32_t otk_keys_released(void); /* went up during the last otk_update() */

/* ------------------------------------------------------------------ */
/* Rotary encoders (read by otk_update(); call it at least every ~5 ms  */
/* while you expect fast turns, and never block for long)              */
/* ------------------------------------------------------------------ */
#define OTK_ENC_COUNT 4u
#define OTK_ENC_PARA  0u  /* the PARA knob (it also pushes: OTK_KEY_PARA) */
#define OTK_ENC_1     1u  /* KNOB1/2/3 are encoders 1..3; which is which is NOT yet verified - turn them in hello_world */
#define OTK_ENC_2     2u
#define OTK_ENC_3     3u
int     otk_enc_delta(unsigned n);    /* detents turned since the last call (clockwise positive); clears */
int32_t otk_enc_position(unsigned n); /* running total of detents since boot */

/* ------------------------------------------------------------------ */
/* Analog inputs (10-bit, 0..1023, smoothed; refreshed by otk_update())  */
/* ------------------------------------------------------------------ */
#define OTK_ADC_MASTER 0u  /* MASTER volume knob */
#define OTK_ADC_EXP    1u  /* EXP pedal jack */
#define OTK_ADC_AUX    2u  /* third input on PD8 (role unverified) */
uint16_t otk_adc(unsigned ch);

/* ------------------------------------------------------------------ */
/* LEDs                                                                */
/* ------------------------------------------------------------------ */
/* 12 RGB LEDs, 3 per footswitch. Nothing changes on the pedal until otk_led_show(). Keep brightness
 * <= ~220 per channel to limit current. */
void otk_fs_led(unsigned fs, uint8_t r, uint8_t g, uint8_t b); /* fs 0..3 = FS1..FS4 (all 3 LEDs) */
void otk_led_rgb(unsigned led, uint8_t r, uint8_t g, uint8_t b); /* led 0..11, chain order */
void otk_led_clear(void);
void otk_led_show(void);          /* push the RGB state (blocks if the previous frame is still shifting) */

/* Single-colour button LEDs (HOME, SAVE, the 10 FX buttons). Nothing changes until otk_btn_led_show(). */
#define OTK_BTNLED_AMP  1u
#define OTK_BTNLED_DS   2u
#define OTK_BTNLED_FX2  3u
#define OTK_BTNLED_FX1  4u
#define OTK_BTNLED_WAH  5u
#define OTK_BTNLED_HOME 6u
#define OTK_BTNLED_SAVE 9u
#define OTK_BTNLED_REV  10u
#define OTK_BTNLED_DLY  11u
#define OTK_BTNLED_MOD  12u
#define OTK_BTNLED_EQ   13u
#define OTK_BTNLED_CAB  14u
void otk_btn_led_set(unsigned led, int on);
void otk_btn_led_mask(uint16_t on_bits); /* bit n = OTK_BTNLED n on */
void otk_btn_led_show(void);

/* ------------------------------------------------------------------ */
/* System                                                              */
/* ------------------------------------------------------------------ */
/* Reboot into the WL83 UBOOT1.00 USB bootloader so the pedal can be reflashed from the PC. Never returns. */
void otk_reboot_to_bootloader(void) __attribute__((noreturn));
/* Build ID that was baked in by tools/otk.py. */
uint32_t otk_build_id(void);

/* Called if the CPU takes an exception; the default shows nothing and enters the bootloader. Override to
 * log. Must not return. */
void otk_fault_hook(uint32_t *saved_regs);

/* Your entry point. Called after hardware init, with the LCD on. */
int main(void);

#ifdef __cplusplus
}
#endif
#endif /* OTK_H */
