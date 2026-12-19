# Tank Pro hardware reference (for OTK users)

What the pedal has, where it lives, and what the SDK does with it. Confidence: **V** = used by SDK code derived
from sequences known to run on hardware, **D** = documented from reverse engineering but not exercised by the SDK
yet, **?** = unverified/inferred.

## Chip & board

| Item | Value |
|---|---|
| SoC | Jieli AC792N (WL83 family), pi32v2 core, 360 MHz, second core (not used by OTK) |
| Memory | 112+ KiB on-chip SRAM, 8 MiB SDRAM, 8 MiB NOR (XIP, code), 128 MiB SPI-NAND (presets/data) |
| Display | 2.4" 320Ã—240 ST7789V, 8-bit 8080 bus (JL_PAP) |
| Audio | external stereo codec on I2S (SoC is master), 24-bit |
| USB | full-speed device on the USB-C port; the bootloader (UBOOT1.00) is the flashing path |
| MIDI | TRS MIDI IN (UART1 RX, 31 250 baud), USB-MIDI, BLE-MIDI |

## Memory map (OTK link layout)

| Region | Address | Notes |
|---|---|---|
| XIP flash | `0x18000120`+ | code, rodata |
| SRAM | `0x00100000`â€“`0x0011DFFF` | data, bss, stacks. `0x0011E000`â€“`0x0011FFFF` is reserved (bootloader mailbox, vectors) |
| SDRAM | `0x18200000`+ (6 MiB usable) | cached; framebuffer lives here |
| Exception vector 1 | `0x0011FE04` | OTK stores its fault entry here |
| Bootloader request | `0x0011F110`=`0xED627375`, `0x0011F114`=`0xEF678163`, then set bits 11 and 4 of `0x00FE0404` | V â€” `otk_reboot_to_bootloader()` |

## Peripheral addresses used by the SDK

| Block | Address | Meaning | Status |
|---|---|---|---|
| GPIO port A/B/C/D/E | `0x00FC7100` / `7200` / `7300` / `7400` / `7500` | +0 IN, +4 OUT, +8 DIR (0 = output), +C DIE (digital in enable), +14 PU0, +1C PD0, +34 BSR (set bit n â†’ high, bit 16+n â†’ low) | V |
| GPIO port F (PFTZ) | `0x00FE0228` OUT, `022C` DIR, `0230` DIE, `0254` BSR | PF2 = key matrix row 3 | V |
| Output crossbar | `0x00FC6800 + 4*pin` | PA7 â† `0x53` (LEDC0 data out) | V |
| Tick timer TTMR0 | `0x00FFE0EC` CON, `E0F0` CNT, `E0F4` PRD | free-running 360 MHz counter | V |
| P33 PMU SPI | `0x00FC0104` CON, `0108` DAT | reaches the power chip: watchdog reg `0x18`, matrix row reg `0x809A` | V |
| JL_PAP (LCD bus) | `0x00FC3A00` CON, `3A0C` BUF, `3A10` ADR, `3A14` CNT; route via `0x00FC701C` | | V |
| JL_LEDC0 (RGB LEDs) | `0x00FC3900` CK, `3904` CON, `3908` FD, `390C` LP, `3910` TIX, `3914` RSTX, `3918` ADR | | V |
| System reset/boot control | `0x00FE0404` | bits 11 and 4 trigger the bootloader handoff | V |
| ALNK (audio I2S) | `0x00F20400` (`CON0..3`, `ADR0/1`, `LEN`) — see [docs/AUDIO.md](AUDIO.md) | | V/D |
| UART1 (MIDI IN) | `0x00FC1900` CON0, `1904` CON1, `190C` BAUD, `1910` BUF | baud reg = 479 for 31 250; RX from PC10 via input crossbar slot 33 (`43`) | D |
| SARADC | `0x00FC4000` CON, `4004` RES | knobs MASTER / EXP: 3-channel round robin | D/? |

## Pin map

| Function | Pin(s) | Notes |
|---|---|---|
| LCD data | PB0â€“PB7 | |
| LCD WR# / D/C / CS# | PA12 / PA13 / PA14 | |
| LCD backlight | PC4 | active low |
| 74HC595 chain (button LEDs, panel enable) | PE0 RCLK, PE1 SRCLK, PE2 SER, PD15 OE# (active low) | 16 bits, LED on = bit 0 |
| RGB LED chain | PA7 (LEDC0) | 12 LEDs, GRB, 3 per footswitch, order FS4â€¦FS1 |
| Key matrix rows | PE3, PA4, PA8, PF2, P33:PP0 | driven low one at a time |
| Key matrix columns | PA5, PA6, PA9, PA10, PA11 | pull-ups, active low |
| Audio I2S | PC9 MCLK, PC8 SCLK, PC7 LRCK, PC5 DATA in (guitar ADC), PC6 DATA out (DAC) | D |
| MIDI IN | PC10 | D |
| Power hold | PE3 (also matrix row 0) | V |
| NAND | PD11 CS, PD12 MISO, PD13 MOSI, PD14 CLK | D |

## Key matrix bit numbers (`OTK_KEY_*`)

DS 0 Â· HOME 1 Â· CAB 2 Â· PARA(push) 3 Â· EQ 5 Â· SAVE 6 Â· REV 7 Â· MOD 10 Â· FX1 11 Â· DLY 12 Â· FS4 15 Â· FS2 16 Â·
WAH 17 Â· AMP 19 Â· FS3 20 Â· FS1 21 Â· FX2 22. Bits 4, 8, 9, 13, 14, 18, 23, 24 are the **encoder phases**.

## Encoders

| Index | Phase A bit | Phase B bit | Control |
|---|---|---|---|
| 0 | 18 | 23 | PARA knob (V role) |
| 1 | 13 | 8 | one of KNOB1â€“3 (?) |
| 2 | 14 | 9 | one of KNOB1â€“3 (?) |
| 3 | 24 | 4 | one of KNOB1â€“3 (?) |

4 phase transitions per detent; clockwise is positive. Run `examples/hello_world` to learn which index is which knob,
then tell us so the names can be fixed.

## LEDs

- **RGB (footswitches)**: `otk_fs_led(fs, r, g, b)`; 12 LEDs, 3 per footswitch. Stock firmware never exceeds ~220/255.
- **Button LEDs** (74HC595 bit â†’ button): AMP 1, DS 2, FX2 3, FX1 4, WAH 5, HOME 6, SAVE 9, REV 10, DLY 11, MOD 12,
  EQ 13, CAB 14. Bits 0, 7, 8, 15 are not mapped to a known button.

## Not in the SDK yet (capabilities that exist on the hardware)

| Feature | Status |
|---|---|
| Audio in/out (I2S codec, 24-bit stereo) | OTK `otk_audio` (unverified), see AUDIO.md |
| USB-MIDI device over USB-C | OTK `otk_usb_midi` (unverified), see USB_MIDI.md |
| TRS MIDI IN | UART1 @ 31 250 baud; module pending |
| MASTER knob and EXP pedal (analog) | SARADC, 3 round-robin channels; mapping unverified |
| Battery voltage / charging | PMU ADC channels (VBAT/4, VBG â€¦) |
| NAND (128 MiB) and NOR user data | SPI-NAND on SPI1; NOR via the SFC |
| Bluetooth LE / classic, Wi-Fi-less | BLE/BR-EDR radio on the WL83 |
| Second CPU core | available; OTK keeps it parked |
