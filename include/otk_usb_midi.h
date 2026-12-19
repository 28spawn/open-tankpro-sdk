/* SPDX-License-Identifier: GPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors */
/*
 * Open TankPro SDK - USB-MIDI device.
 *
 * The pedal appears on its USB-C port as a class-compliant USB-MIDI 1.0 device (1 input + 1 output port, no
 * driver needed on Windows/macOS/Linux). The module is polling-based: it makes progress when
 * otk_usb_midi_poll() runs, and otk_update() calls it for you. Keep your main loop turning at least every
 * ~10 ms while the host enumerates the device (long blocking drawing delays enumeration but does not break it).
 *
 *     otk_usb_midi_init();
 *     for (;;) {
 *         otk_update();
 *         uint8_t st, d1, d2;
 *         while (otk_usb_midi_read(&st, &d1, &d2)) otk_usb_midi_send(st, d1, d2);   // echo
 *     }
 *
 * Recovery: the SysEx message F0 22 24 35 7D F7 reboots the pedal into the USB bootloader (see below), so
 * `otk.py flash` and `otk.py recover` work while your app is running. HOME+SAVE for 1 s also works.
 */
#ifndef OTK_USB_MIDI_H
#define OTK_USB_MIDI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void otk_usb_midi_init(void);     /* bring up the USB PHY/controller and attach to the host */
void otk_usb_midi_deinit(void);   /* detach from the bus */
void otk_usb_midi_poll(void);     /* service the controller; called by otk_update() once initialised */
int  otk_usb_midi_connected(void);/* 1 once the host has configured the device */

/* Channel/system messages. status = full status byte (e.g. 0x90 | channel). Returns 1 if queued, 0 if the
 * queue is full or the host is not connected. Data bytes are masked to 7 bits. */
int otk_usb_midi_send(uint8_t status, uint8_t d1, uint8_t d2);
/* Next received short message (note, CC, program, bend, real-time...). SysEx packets are skipped. */
int otk_usb_midi_read(uint8_t *status, uint8_t *d1, uint8_t *d2);

/* System-exclusive: msg must start with 0xF0 and end with 0xF7. Blocks briefly while its packets drain;
 * returns the number of bytes sent. */
uint32_t otk_usb_midi_send_sysex(const uint8_t *msg, uint32_t len);

/* Raw USB-MIDI event packets (4 bytes: cable/CIN, b1, b2, b3), including SysEx continuation packets. */
int otk_usb_midi_send_packet(const uint8_t pkt[4]);
int otk_usb_midi_read_packet(uint8_t pkt[4]);

/* Remote recovery: while this module runs, the SysEx message F0 22 24 35 7D F7 makes the pedal detach and reboot
 * into the USB bootloader (UBOOT), so a PC can reflash it without touching the pedal. Enabled by default;
 * python tools/otk.py recover sends it. */
void otk_usb_midi_enable_bootloader_command(int enable);

/* Counters for debugging. */
uint32_t otk_usb_midi_rx_packets(void);
uint32_t otk_usb_midi_tx_packets(void);
uint32_t otk_usb_midi_resets(void);   /* bus resets seen (each replug/host start counts) */
uint32_t otk_usb_midi_setups(void);   /* control requests handled */

#ifdef __cplusplus
}
#endif
#endif /* OTK_USB_MIDI_H */
