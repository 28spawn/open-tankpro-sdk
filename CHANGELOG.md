# Changelog

## Unreleased (pre-v0.1, hardware-unverified)

- Minimal bare-metal runtime (`otk_crt0.S`, `otk.ld`, `otk_hw.c`): end-of-image trailer check, watchdog disable,
  power hold, 360 MHz tick timer, fault handler, and bootloader handoff.
- Display driver (`otk_lcd.c`): ST7789V 320×240 RGB565 over JL_PAP, rectangles, built-in 5×7 font, backlight.
- Input & LEDs (`otk_keys.c`, `otk_led.c`): 5×5 switch matrix, 4 quadrature encoders, 12 WS2812 RGB LEDs on PA7
  (LEDC0), 12 single-colour button LEDs (74HC595 chain), and `HOME+SAVE` / `FS1+FS4` recovery combos.
- Audio I/O (`otk_audio.c`, `otk_audio_isr.S`): 44.1 kHz stereo
  24-bit I2S callback over ALNK0 ping-pong DMA with peak meters, mute, load %, and overrun counter.
- USB-MIDI (`otk_usb_midi.c`): polled class-compliant USB-MIDI 1.0 device with SysEx send and remote recovery
  command (`F0 22 24 35 7D F7`).
- Examples: `hello_world` and `midi_messages`.
- Standalone tools (`tools/otk_fwsc.py`, `tools/otk_usb.py`, `tools/otk_scsi.py`, `tools/otk_nor_stub.c`):
  clean-room FWSC extraction, PRCT packing, CRC validation, Windows USB-MIDI recovery reboot, direct WL83
  USB-SCSI transport, and SRAM SPI0 NOR reader/writer stub — zero external workspace dependencies.
- `tools/otk.py` CLI: `doctor`, `build`, `flash`, `flash-file` (`.fwsc`, `.prct`, full dump, `app.bin`),
  `backup`, `restore`, `recover`; finds the toolchain through the environment, PATH, or known install locations.
- Docs: `README.md`, `CONTRIBUTING.md`, `docs/ARCHITECTURE.md`, `docs/HARDWARE.md`, `docs/AUDIO.md`,
  `docs/USB_MIDI.md`, GPLv3 `LICENSE`.
