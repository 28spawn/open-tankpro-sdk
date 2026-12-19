/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/* Open TankPro SDK example: USB-MIDI messages.
 *
 * Demonstrates sending and receiving the main MIDI message types over USB-C ("Tank Pro MIDI"):
 *   FS1       Note On / Off  (channel 1, note 60 / C4, velocity 100)
 *   FS2       Control Change (channel 1, CC 64 sustain on/off)
 *   FS3       Program Change (channel 1, cycles programs 0..7)
 *   FS4       SysEx          (F0 7D 01 02 03 F7 - non-commercial test ID)
 *   PARA      Control Change (channel 1, CC 1 modulation, 0..127)
 *   MASTER    Pitch Bend     (channel 1, 0..16383)
 *
 * Incoming short messages are shown on the LCD and echoed back.
 * Hold HOME+SAVE for 1 s (or send SysEx F0 22 24 35 7D F7) to return to the USB bootloader.
 */
#include "otk.h"
#include "otk_usb_midi.h"

static uint8_t clamp7(int v) { return (uint8_t)(v < 0 ? 0 : (v > 127 ? 127 : v)); }

static void draw_msg(int x, int y, const char *label, uint8_t st, uint8_t d1, uint8_t d2, otk_color_t c, otk_color_t bg) {
    otk_text(x, y, label, OTK_WHITE, bg, 2);
    if (st) otk_hex32(x + 8 * 12, y, ((uint32_t)st << 16) | ((uint32_t)d1 << 8) | d2, c, bg, 2);
    else otk_text(x + 8 * 12, y, "-", c, bg, 2);
}

int main(void) {
    const otk_color_t bg = OTK_RGB(7, 9, 12);
    int mod_cc = 64;
    int prog = 0;
    int last_bend = -1;
    uint8_t tx_s = 0, tx_1 = 0, tx_2 = 0;
    uint8_t rx_s = 0, rx_1 = 0, rx_2 = 0;
    const char *tx_name = "-";
    uint32_t last_draw = 0;
    int dirty = 1;

    otk_clear(bg);
    otk_text(8, 8, "MIDI MESSAGES", OTK_CYAN, bg, 3);
    otk_text(8, 224, "HOLD HOME+SAVE 1S: USB BOOTLOADER", OTK_GREY, bg, 1);
    otk_present();

    otk_usb_midi_init();

    for (;;) {
        otk_update();

        const uint32_t pressed = otk_keys_pressed();
        const uint32_t released = otk_keys_released();

        /* FS1: Note On / Off (C4 = 60) */
        if (pressed & OTK_KEY(OTK_KEY_FS1)) {
            tx_s = 0x90; tx_1 = 60; tx_2 = 100; tx_name = "NOTE ON";
            otk_usb_midi_send(tx_s, tx_1, tx_2);
            otk_fs_led(0, 0, 180, 0); otk_led_show();
            dirty = 1;
        }
        if (released & OTK_KEY(OTK_KEY_FS1)) {
            tx_s = 0x80; tx_1 = 60; tx_2 = 0; tx_name = "NOTE OFF";
            otk_usb_midi_send(tx_s, tx_1, tx_2);
            otk_fs_led(0, 0, 0, 0); otk_led_show();
            dirty = 1;
        }

        /* FS2: Control Change (CC 64 = sustain pedal) */
        if (pressed & OTK_KEY(OTK_KEY_FS2)) {
            tx_s = 0xB0; tx_1 = 64; tx_2 = 127; tx_name = "CC ON";
            otk_usb_midi_send(tx_s, tx_1, tx_2);
            otk_fs_led(1, 0, 0, 180); otk_led_show();
            dirty = 1;
        }
        if (released & OTK_KEY(OTK_KEY_FS2)) {
            tx_s = 0xB0; tx_1 = 64; tx_2 = 0; tx_name = "CC OFF";
            otk_usb_midi_send(tx_s, tx_1, tx_2);
            otk_fs_led(1, 0, 0, 0); otk_led_show();
            dirty = 1;
        }

        /* FS3: Program Change (cycles 0..7) */
        if (pressed & OTK_KEY(OTK_KEY_FS3)) {
            tx_s = 0xC0; tx_1 = (uint8_t)prog; tx_2 = 0; tx_name = "PROG CHG";
            otk_usb_midi_send(tx_s, tx_1, tx_2);
            prog = (prog + 1) & 7;
            otk_fs_led(2, 180, 120, 0); otk_led_show();
            dirty = 1;
        }
        if (released & OTK_KEY(OTK_KEY_FS3)) {
            otk_fs_led(2, 0, 0, 0); otk_led_show();
        }

        /* FS4: SysEx (manufacturer ID 0x7D = educational/non-commercial) */
        if (pressed & OTK_KEY(OTK_KEY_FS4)) {
            static const uint8_t sysex[] = { 0xF0, 0x7D, 0x01, 0x02, 0x03, 0xF7 };
            otk_usb_midi_send_sysex(sysex, sizeof(sysex));
            tx_s = sysex[0]; tx_1 = sysex[1]; tx_2 = sysex[2]; tx_name = "SYSEX START";
            otk_fs_led(3, 180, 0, 180); otk_led_show();
            dirty = 1;
        }
        if (released & OTK_KEY(OTK_KEY_FS4)) {
            otk_fs_led(3, 0, 0, 0); otk_led_show();
        }

        /* PARA: Control Change (CC 1 = modulation wheel) */
        const int dp = otk_enc_delta(OTK_ENC_PARA);
        if (dp) {
            mod_cc = clamp7(mod_cc + dp * 2);
            tx_s = 0xB0; tx_1 = 1; tx_2 = (uint8_t)mod_cc; tx_name = "CC MOD";
            otk_usb_midi_send(tx_s, tx_1, tx_2);
            dirty = 1;
        }

        /* MASTER: Pitch Bend (14-bit: LSB in d1, MSB in d2) */
        const int bend = (int)otk_adc(OTK_ADC_MASTER) << 4; /* 0..16368 */
        if (last_bend < 0 || bend > last_bend + 256 || bend < last_bend - 256) {
            last_bend = bend;
            tx_s = 0xE0;
            tx_1 = (uint8_t)(bend & 0x7F);
            tx_2 = (uint8_t)((bend >> 7) & 0x7F);
            tx_name = "P.BEND";
            otk_usb_midi_send(tx_s, tx_1, tx_2);
            dirty = 1;
        }

        /* Echo any incoming short MIDI message back to the host */
        uint8_t st, d1, d2;
        while (otk_usb_midi_read(&st, &d1, &d2)) {
            rx_s = st; rx_1 = d1; rx_2 = d2;
            otk_usb_midi_send(st, d1, d2);
            dirty = 1;
        }

        const uint32_t now = otk_millis();
        if (dirty || now - last_draw >= 250u) {
            dirty = 0; last_draw = now;
            otk_fill_rect(0, 42, (int)OTK_LCD_W, 176, bg);

            const int ok = otk_usb_midi_connected();
            otk_text(8, 46, ok ? "HOST: CONNECTED" : "HOST: WAITING", ok ? OTK_GREEN : OTK_YELLOW, bg, 2);

            draw_msg(8, 78, "CONTROL", tx_s, tx_1, tx_2, OTK_CYAN, bg);
            otk_text(8, 100, tx_name, OTK_CYAN, bg, 2);

            draw_msg(8, 130, "LAST RX", rx_s, rx_1, rx_2, OTK_YELLOW, bg);

            otk_text(8, 162, "RX:", OTK_WHITE, bg, 1); otk_u32(32, 162, otk_usb_midi_rx_packets(), OTK_WHITE, bg, 1);
            otk_text(100, 162, "TX:", OTK_WHITE, bg, 1); otk_u32(124, 162, otk_usb_midi_tx_packets(), OTK_WHITE, bg, 1);

            otk_text(8, 184, "FS1 NOTE  FS2 CC64  FS3 PC  FS4 SYSEX", OTK_GREY, bg, 1);
            otk_text(8, 198, "PARA CC1  MASTER PITCH BEND", OTK_GREY, bg, 1);
            otk_present();
        }
    }
}
