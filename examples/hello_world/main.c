/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK example: Hello World + everything on one screen.
 *
 *   Controls   PARA (encoder 0) = output gain.  K1, K2, K3 = encoders 1..3.  MASTER = analog knob.
 *   LEDs       Each button lights its own LED while held. Footswitches go white while held.
 *              FS1 = mute (dim red LED while muted), FS2 = audio input source L / R / L+R.
 *   Audio      44.1 kHz stereo passthrough, guitar INPUT -> OUTPUT (start with the amp volume low!).
 *   USB-MIDI   "Tank Pro MIDI" device: incoming short messages are echoed. Every key press sends a note,
 *              the 4 encoders send CC 1..4, MASTER sends CC 7.
 *   Recovery   Hold HOME+SAVE for 1 s (or send SysEx F0 22 24 35 7D F7) to return to the USB bootloader.
 */
#include "otk.h"
#include "otk_audio.h"
#include "otk_usb_midi.h"

static const struct { uint8_t key, led; } k_btn[] = {
    { OTK_KEY_AMP, OTK_BTNLED_AMP }, { OTK_KEY_DS, OTK_BTNLED_DS },     { OTK_KEY_FX2, OTK_BTNLED_FX2 },
    { OTK_KEY_FX1, OTK_BTNLED_FX1 }, { OTK_KEY_WAH, OTK_BTNLED_WAH },   { OTK_KEY_HOME, OTK_BTNLED_HOME },
    { OTK_KEY_SAVE, OTK_BTNLED_SAVE }, { OTK_KEY_REV, OTK_BTNLED_REV }, { OTK_KEY_DLY, OTK_BTNLED_DLY },
    { OTK_KEY_MOD, OTK_BTNLED_MOD }, { OTK_KEY_EQ, OTK_BTNLED_EQ },     { OTK_KEY_CAB, OTK_BTNLED_CAB },
};
static const uint8_t k_fs_key[4] = { OTK_KEY_FS1, OTK_KEY_FS2, OTK_KEY_FS3, OTK_KEY_FS4 };

/* ---- audio (runs in the audio interrupt: integer maths, keep it short) ---- */
static volatile int32_t g_gain_q8 = 256;   /* 1.0 */
static volatile uint8_t g_src;             /* 0 = left, 1 = right, 2 = left+right */
static volatile int32_t g_pk_l, g_pk_r;

void otk_audio_process(const int32_t *in, int32_t *out, int frames) {
    const int32_t g = g_gain_q8;
    const uint8_t src = g_src;
    int32_t pl = g_pk_l, pr = g_pk_r;
    for (int i = 0; i < frames; i++) {
        const int32_t l = in[2 * i], r = in[2 * i + 1];
        const int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
        if (al > pl) pl = al;
        if (ar > pr) pr = ar;
        const int32_t m = src == 0 ? l : (src == 1 ? r : (l >> 1) + (r >> 1));
        const int32_t v = ((m >> 4) * g) >> 4;      /* 20-bit x 10-bit fits in 32 bits */
        out[2 * i] = v;
        out[2 * i + 1] = v;
    }
    g_pk_l = pl; g_pk_r = pr;
}

/* ---- helpers ---- */
static void put_signed(int x, int y, int32_t v, otk_color_t c, otk_color_t bg) {
    otk_text(x, y, v < 0 ? "-" : "+", c, bg, 2);
    otk_u32(x + 12, y, (uint32_t)(v < 0 ? -v : v), c, bg, 2);
}

static void bar(int x, int y, int w, int32_t peak, otk_color_t c, otk_color_t bg) {
    int n = (int)(((uint32_t)peak >> 8) * (uint32_t)w / 32768u);
    if (n > w) n = w;
    otk_fill_rect(x, y, w, 7, bg);
    otk_fill_rect(x, y, n, 7, c);
    otk_rect(x - 1, y - 1, w + 2, 9, OTK_GREY);
}

static uint8_t clamp7(int v) { return (uint8_t)(v < 0 ? 0 : (v > 127 ? 127 : v)); }

int main(void) {
    const otk_color_t bg = OTK_RGB(7, 9, 12);
    int muted = 0, leds_dirty = 1;
    int cc[OTK_ENC_COUNT] = { 64, 64, 64, 64 };
    uint8_t ls = 0, l1 = 0, l2 = 0;
    int last_master_cc = -1;
    uint32_t last_draw = 0, last_down = 0;

    otk_clear(bg);
    otk_text((int)(OTK_LCD_W - (unsigned)otk_text_width("HELLO WORLD", 3)) / 2, 2, "HELLO WORLD", OTK_CYAN, bg, 3);
    otk_text(40, 27, "OPEN TANKPRO SDK ON TANK PRO", OTK_WHITE, bg, 1);
    otk_present();

    otk_usb_midi_init();
    otk_audio_start();

    for (;;) {
        otk_update();                       /* keys, encoders, MASTER, USB-MIDI, recovery combo */
        const uint32_t down = otk_keys_down();
        const uint32_t pressed = otk_keys_pressed(), released = otk_keys_released();

        /* PARA = gain, FS1 = mute, FS2 = source */
        const int dp = otk_enc_delta(OTK_ENC_PARA);
        int enc_d[OTK_ENC_COUNT] = { dp, 0, 0, 0 };
        for (unsigned n = 1; n < OTK_ENC_COUNT; n++) enc_d[n] = otk_enc_delta(n);
        if (dp) {
            int32_t g = g_gain_q8 + dp * 12;
            g_gain_q8 = g < 0 ? 0 : (g > 512 ? 512 : g);
        }
        if (pressed & OTK_KEY(OTK_KEY_FS1)) { muted = !muted; otk_audio_mute(muted); leds_dirty = 1; }
        if (pressed & OTK_KEY(OTK_KEY_FS2)) { g_src = (uint8_t)((g_src + 1u) % 3u); leds_dirty = 1; }

        /* USB-MIDI: encoders -> CC 1..4, MASTER -> CC 7, keys -> notes, echo incoming short messages. */
        for (unsigned n = 0; n < OTK_ENC_COUNT; n++)
            if (enc_d[n]) {
                cc[n] = clamp7(cc[n] + enc_d[n] * 2);
                otk_usb_midi_send(0xB0, (uint8_t)(1 + n), (uint8_t)cc[n]);
            }
        const int master_cc = (int)otk_adc(OTK_ADC_MASTER) >> 3;      /* 0..127 */
        if (master_cc > last_master_cc + 1 || master_cc < last_master_cc - 1) {
            last_master_cc = master_cc;
            otk_usb_midi_send(0xB0, 7, clamp7(master_cc));
        }
        for (unsigned k = 0; k < 32; k++) {
            if (pressed & OTK_KEY(k))  otk_usb_midi_send(0x90, (uint8_t)(36 + k), 100);
            if (released & OTK_KEY(k)) otk_usb_midi_send(0x80, (uint8_t)(36 + k), 0);
        }
        uint8_t st, d1, d2;
        while (otk_usb_midi_read(&st, &d1, &d2)) { otk_usb_midi_send(st, d1, d2); ls = st; l1 = d1; l2 = d2; }

        /* LEDs: buttons light while held; footswitches white while held, else show their function. */
        if (down != last_down) { last_down = down; leds_dirty = 1; }
        if (leds_dirty) {
            leds_dirty = 0;
            uint16_t on = 0;
            for (unsigned i = 0; i < sizeof(k_btn) / sizeof(k_btn[0]); i++)
                if (down & OTK_KEY(k_btn[i].key)) on |= (uint16_t)(1u << k_btn[i].led);
            otk_btn_led_mask(on);
            otk_btn_led_show();
            for (unsigned i = 0; i < 4; i++) {
                if (down & OTK_KEY(k_fs_key[i])) otk_fs_led(i, 200, 200, 200);
                else if (i == 0) otk_fs_led(i, muted ? 60 : 0, 0, 0);
                else if (i == 1) otk_fs_led(i, g_src == 2 ? 40 : 0, g_src == 0 ? 40 : 0, g_src != 0 ? 40 : 0);
                else otk_fs_led(i, 0, 0, 0);
            }
            otk_led_show();
        }

        /* Screen */
        const uint32_t now = otk_millis();
        if (now - last_draw >= 70u || pressed || released) {
            last_draw = now;
            otk_fill_rect(0, 38, (int)OTK_LCD_W, 202, bg);

            otk_text(6, 40, "PARA", OTK_YELLOW, bg, 2);   put_signed(6 + 7 * 12, 40, otk_enc_position(OTK_ENC_PARA), OTK_YELLOW, bg);
            otk_text(6, 58, "K1", OTK_YELLOW, bg, 2);     put_signed(6 + 7 * 12, 58, otk_enc_position(OTK_ENC_1), OTK_YELLOW, bg);
            otk_text(6, 76, "K2", OTK_YELLOW, bg, 2);     put_signed(6 + 7 * 12, 76, otk_enc_position(OTK_ENC_2), OTK_YELLOW, bg);
            otk_text(6, 94, "K3", OTK_YELLOW, bg, 2);     put_signed(6 + 7 * 12, 94, otk_enc_position(OTK_ENC_3), OTK_YELLOW, bg);
            otk_text(6, 112, "MASTER", OTK_YELLOW, bg, 2);
            otk_u32(6 + 7 * 12, 112, (uint32_t)otk_adc(OTK_ADC_MASTER) * 100u / 1023u, OTK_YELLOW, bg, 2);

            const int32_t pl = g_pk_l, pr = g_pk_r;
            g_pk_l = 0; g_pk_r = 0;
            otk_text(176, 40, "IN L", OTK_WHITE, bg, 1);  bar(206, 40, 108, pl, OTK_GREEN, bg);
            otk_text(176, 54, "IN R", OTK_WHITE, bg, 1);  bar(206, 54, 108, pr, OTK_GREEN, bg);
            otk_text(176, 68, "OUT", OTK_WHITE, bg, 1);   bar(206, 68, 108, otk_audio_peak_out(), OTK_YELLOW, bg);
            (void)otk_audio_peak_in();

            const uint32_t blocks = otk_audio_blocks();
            otk_text(176, 84, "AUDIO", OTK_WHITE, bg, 1);
            otk_text(218, 84, muted ? "MUTED" : (blocks ? "44100 HZ" : "NO IRQ"), muted || !blocks ? OTK_RED : OTK_GREEN, bg, 1);
            otk_text(176, 96, "LOAD", OTK_WHITE, bg, 1);  otk_u32(206, 96, otk_audio_load_percent(), OTK_WHITE, bg, 1);
            otk_text(236, 96, "GAIN", OTK_WHITE, bg, 1);  otk_u32(266, 96, (uint32_t)(g_gain_q8 * 100 / 256), OTK_WHITE, bg, 1);
            otk_text(176, 108, g_src == 0 ? "SRC LEFT" : (g_src == 1 ? "SRC RIGHT" : "SRC L+R"), OTK_CYAN, bg, 1);
            otk_text(176, 120, muted ? "FS1: UNMUTE" : "FS1: MUTE", OTK_WHITE, bg, 1);

            const int usb = otk_usb_midi_connected();
            otk_text(6, 134, "USB MIDI", OTK_WHITE, bg, 1);
            otk_text(60, 134, usb ? "CONNECTED" : "WAITING", usb ? OTK_GREEN : OTK_YELLOW, bg, 1);
            otk_text(132, 134, "RX", OTK_WHITE, bg, 1);  otk_u32(148, 134, otk_usb_midi_rx_packets(), OTK_WHITE, bg, 1);
            otk_text(186, 134, "TX", OTK_WHITE, bg, 1);  otk_u32(202, 134, otk_usb_midi_tx_packets(), OTK_WHITE, bg, 1);
            otk_text(224, 134, "LAST RX", OTK_WHITE, bg, 1);
            if (ls) otk_hex32(270, 134, ((uint32_t)ls << 16) | ((uint32_t)l1 << 8) | l2, OTK_GREEN, bg, 1);
            else otk_text(270, 134, "-", OTK_WHITE, bg, 1);

            otk_text(6, 152, "KEYS:", OTK_GREEN, bg, 2);
            int x = 6 + 6 * 12, y = 152;
            for (unsigned k = 0; k < 32; k++)
                if (down & OTK_KEY(k)) {
                    const char *nm = otk_key_name(k);
                    const int w = otk_text_width(nm, 2) + 12;
                    if (x + w > (int)OTK_LCD_W) { x = 6; y += 18; }
                    otk_text(x, y, nm, OTK_GREEN, bg, 2);
                    x += w;
                }
            otk_text(6, 230, "HOLD HOME+SAVE 1S: USB BOOTLOADER", OTK_GREY, bg, 1);
            otk_present();
        }
    }
}
