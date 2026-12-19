# Contributing to Open TankPro SDK

Thank you for helping make bare-metal development on the M-VAVE Tank Pro open and approachable.

## Rules of thumb

- **License contributions under GPL-3.0-only.** Submit only material you have the right to contribute under that license and retain applicable attribution.
  Do not commit copyrighted vendor firmware (`.fwsc`, `flash.bin`, `.prct`, NAND dumps, or presets).
- **Document confidence honestly.** Mark hardware claims in `docs/` as verified on real hardware only after
  they have actually been tested on a Tank Pro. Note the firmware/hardware revision tested.
- **Safety first.** Keep the power-on recovery combo (`HOME+SAVE` / `FS1+FS4`), end-of-image trailer check,
  and bootloader region guard (`0x000000..0x003FFF`) intact.

## Highest-value contributions right now

1. **Hardware verification reports** for `hello_world` (including the audio sample rate), `midi_messages`, `backup`, and `restore`.
2. **Encoder mapping:** confirm which of `OTK_ENC_1`, `OTK_ENC_2`, and `OTK_ENC_3` corresponds to physical
   KNOB1, KNOB2, and KNOB3 using `examples/hello_world`.
3. **Linux/macOS USB-SCSI & MIDI recovery backends** (Windows is built in today).
4. **Missing minimal drivers:** TRS MIDI IN (UART1 on PC10) and battery voltage (PMU ADC).

## Checks before opening a PR

```powershell
python tools/otk.py doctor --base-fw path\to\your-stock.fwsc
python tools/otk.py build examples/hello_world --base-fw path\to\your-stock.fwsc
python tools/otk.py build examples/midi_messages --base-fw path\to\your-stock.fwsc
```
