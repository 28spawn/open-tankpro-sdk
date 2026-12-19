# OTK architecture

## Layout

```
include/otk.h            public API
src/otk_crt0.S           reset entry: trailer check, .bss/.data/SDRAM init, fault vector, -> otk_start
src/otk.ld               linker script (XIP / SRAM / SDRAM)
src/otk_hw.c             otk_start(), watchdog, power hold, timer, bootloader handoff
src/otk_keys.c           5x5 key matrix scan + recovery combo
src/otk_lcd.c            ST7789V over JL_PAP, framebuffer, 5x7 font
tools/otk.py             build + PRCT pack + flash wrapper
examples/hello_world/    sample project
```

## Boot flow

1. WL83 MaskROM/UBOOT validates the PRCT app directory and CRCs and jumps to `app.bin` at XIP `0x18000120`.
2. `_start` (`otk_crt0.S`) checks the 12-byte end-of-image trailer (`"OTK!"`, build id, ~build id). If it does not
   match (interrupted flash) it hands off to UBOOT. Then it zeroes `.bss`, copies `.data`, zeroes `.sdram_bss`,
   installs the exception vector at `0x0011FE04` and calls `otk_start`.
3. `otk_start`: disable the P33 PMU watchdog, hold power (PE3), **check the recovery key combo**, start the tick
   timer (`TTMR0`), initialise the LCD, call `main()`.

The bootloader has already trained the SDRAM and set the CPU to 360 MHz; OTK does not touch clocks or PLLs.

## Memory map

| Region | Address | Use |
|---|---|---|
| XIP (SPI NOR) | `0x18000120`, ≤1.2 MiB | code, rodata, `.data` load image, trailer |
| SRAM | `0x00100000`–`0x0011DFFF` | `.data`, `.bss`, 8 KiB user stack, 8 KiB supervisor stack (top at `0x0011E000`) |
| Reserved SRAM | `0x0011E000`–`0x0011FFFF` | bootloader mailbox / diag area / vectors — **never use** |
| SDRAM (cached) | `0x18200000`, 6 MiB | `.sdram_bss` (framebuffer 150 KiB) |

Put large buffers in SDRAM with `__attribute__((section(".sdram_bss")))` (zero-initialised at boot).
XIP code runs through a flash cache; there is no second core, interrupts are left disabled.

## Flash image

`otk.py` links to an ELF, assembles `app.bin` (`.text` + `.data` load image + trailer), then
`tools/otk_fwsc.py` (`pack_prct()`) places it in the user-supplied stock PRCT: it rewrites only the encrypted app directory and
app area (`0x5000…`), keeps `cfg_tool.bin` (RF calibration) right after the app, and recomputes the CRCs.
Only the changed sectors are written.

## Hardware notes used by the SDK

- LCD: ST7789V on the JL_PAP 8-bit 8080 bus (PB0–PB7 data, PA12 WR#, PA13 D/C, PA14 CS#), backlight PC4 (active low),
  two 74HC595 on PE0–PE2 with OE# on PD15. The panel wants byte-swapped RGB565; `otk_present()` swaps while copying.
- Keys: 5 rows (PE3, PA4, PA8, PF2, P33:PP0) × 5 columns (PA5, PA6, PA9, PA10, PA11), active low.
- Watchdog: P33 register `0x18` (clear bit 4, set bit 6).
- Bootloader handoff: write `0xED627375 / 0xEF678163` to `0x0011F110/14`, then set bits 11 and 4 of `0x00FE0404`.

## Driver coverage

The SDK provides display, LEDs, keys, encoders, ADC, USB-MIDI, and audio drivers. TRS MIDI input, battery monitoring, and application-level NAND/NOR storage are outside the current scope.
