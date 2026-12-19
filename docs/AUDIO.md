# OTK audio

API: [include/otk_audio.h](../include/otk_audio.h). Example: [examples/hello_world](../examples/hello_world/main.c).

**Status: builds; UNVERIFIED ON HARDWARE.** Bring-up order, register values and the 48 kHz clock recipe come from
the stock-firmware analysis; nothing here has been heard on a pedal yet. First test with the amp volume low.

## Signal path

```
guitar INPUT -> codec ADC -> I2S DATA in (PC5) -> ALNK0 RX DMA -> otk_audio_process() -> ALNK0 TX DMA -> I2S DATA out (PC6) -> codec DAC -> OUTPUT / phones
```

The SoC is the I2S master: MCLK PC9, SCLK PC8, LRCK PC7. The codec needs no control-bus setup from the SoC (none
is done by the stock firmware).

- The SDK uses a fixed nominal rate of 44.1 kHz. The nominal 192 MHz source divided by 17 and 256 gives about 44.12 kHz. The actual clock and pitch should be measured on hardware.
- Samples: interleaved L,R, 24-bit signed, sign-extended in `int32_t`. The guitar arrives on the left channel (the
  stock firmware reads channel 0 for its mono input); both are provided.
- Latency: one block of DMA each way plus one block of software staging, ~3 blocks (â‰ˆ4 ms) + converters.
- The callback has a ~1.45 ms deadline (522 432 core cycles at 44.1 kHz, 360 MHz core). `otk_audio_load_percent()` reports the worst
  block since the last call; 100 means the deadline. Overruns are counted (`otk_audio_overruns()`).
- Runs on the supervisor stack (8 KiB). No LCD, USB or blocking calls in the callback.

## Registers used

| Address | Name | Meaning |
|---|---|---|
| `0x00F20400` | ALNK_CON0 | `0x800` enable, `0x100` MCLK out, `0x80` LRCK/SCLK out, bits 12/13 = DMA half in use (RX/TX), `0x600` mode (0 = ping-pong) |
| `0x00F20404` | ALNK_CON1 | ch0: `0x01` en, `0x08` RX, `0x04` 24-bit; ch1: `0x10` en, `0x40` 24-bit, `0x80` clear = TX |
| `0x00F20408` | ALNK_CON2 | `0x1000` ch0 interrupt enable, `0x01` write to acknowledge |
| `0x00F2040C` | ALNK_CON3 | `0x83`: 256Ã—Fs MCLK, 32-bit slots |
| `0x00F20410/14` | ALNK_ADR0/1 | RX / TX ping-pong buffer base (SRAM) |
| `0x00F20420` | ALNK_LEN | words per half buffer (128) |
| `0x00FE0424` | CLK_REF_CON0 | bits 8â€“11 = 3 |
| `0x00FE041C` | CLK_PRP_CON0 | bits 14:12 = 2 |
| `0x00FE042C` | CLK_PRP_CON1 | bit 8 set, source (14:12) = 3, divider (21:16) = 12, bit 11 = release audio block from reset |
| `0x00FE0430` | CLK_PRP_CON2 | audio/bus clock enables (see source) |
| `0x00FE0504` | clock taps | `|= 5` |
| `0x00F4C8C8` | WL/audio PLL | configured then bits 0..3 enabled in sequence |
| P33 `0xA0, 0x09, 0x0A, 0x00` | PMU | powers the audio/analog block |
| `0x00FC6800 + 4*pin` | output crossbar | PC6 â† `0xD3`, PC7 â† `0xC7`, PC8 â† `0xCB`, PC9 â† `0xC3` |
| `0x00FC6C00 + 4*42` | input crossbar | ALNK0 DAT0 input â† PC5 (id 38) |
| `0x0011FE00 + 4*91` | IRQ vector | ALNK0 = interrupt 91, priority 4 (`0x00FFE100` config nibble) |

## Not covered

Sample-rate changes, 44.1 kHz, USB audio, headphone/volume hardware controls, input gain, the internal ADC.
