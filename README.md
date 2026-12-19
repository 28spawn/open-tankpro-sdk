# Open TankPro SDK (OTK)

## About This Repository

Open TankPro SDK contains minimal hardware bring-up notes and a bare-metal Hello World starting point for custom firmware on the **M-VAVE Tank Pro** (Jieli AC792N / WL83). I’m sharing it as-is to help others explore the hardware and build their own projects.

## Scope and Support

My personal DSP code and full custom firmware source remain private.

- **Runtime:** bare-metal startup, power hold, watchdog setup, timing, fault handling, and bootloader recovery.
- **Display and controls:** 320×240 LCD framebuffer and text, buttons, footswitches, four encoders, MASTER and EXP ADC inputs, RGB footswitch LEDs, and button LEDs.
- **Audio:** 44.1 kHz stereo I2S callbacks, mute, peak levels, and load and overrun counters.
- **USB-MIDI:** channel messages, SysEx output, raw USB-MIDI packets, and backup and flash recovery over USB-C.
- **Examples and host tools:** Hello World with audio passthrough, a MIDI message demo, and standalone Windows commands for backup, packing, flashing, and restoring.

TRS MIDI input, battery monitoring, app-level flash storage, Bluetooth, Wi-Fi, DSP engines, presets, and second-core support are outside the current SDK scope.

I don’t have the bandwidth to provide technical support, troubleshoot builds, review pull requests, or answer how-to questions. Issues and Discussions are disabled to keep the project manageable.

Use the SDK at your own risk. Back up your pedal’s stock flash before experimenting, and have fun hacking.

> **Hardware verification:** Flashing an Open TankPro SDK build, USB-MIDI recovery into `WL83 UBOOT1.00`, and restoring the original firmware from a user-created backup have all been verified on a real Tank Pro. Both examples build and pack. Audio and other hardware features still need verification. Back up your pedal before experimenting and turn down the audio output for initial tests.

> **Unofficial community project.** Open TankPro SDK has no affiliation with M-VAVE and is neither sponsored nor endorsed by M-VAVE. The source distribution contains SDK code and documentation. Each user supplies a base image from their own Tank Pro for packing and keeps their backup and packed images private.

## Hello World

```c
#include "otk.h"

int main(void) {
    otk_clear(OTK_BLACK);
    otk_text(40, 100, "HELLO WORLD", OTK_CYAN, OTK_BLACK, 4);
    otk_present();
    for (;;) otk_update();      /* scan keys + USB-MIDI; HOME+SAVE for 1 s => USB bootloader */
}
```

Examples included:
- [examples/hello_world](examples/hello_world/main.c) — keys, LEDs, audio passthrough, and USB-MIDI echo. Press **FS1** to toggle mute.
- [examples/midi_messages](examples/midi_messages/main.c) — send notes, CC, Program Change, Pitch Bend, and SysEx. The LCD shows the last incoming short message, and the pedal echoes it to the host. See the [USB-MIDI test steps](docs/USER_GUIDE.md#step-6--test-usb-midi-with-midi_messages).

All register addresses, pins, and confidence levels: [docs/HARDWARE.md](docs/HARDWARE.md).

## Requirements

- **Python 3.10+**
- **Jieli `pi32v2` toolchain** (`clang`, `pi32v2-ld`, `llvm-objcopy`, `llvm-nm`, `pi32v2-lib/r3/libc.a`).
  `otk.py` checks `OTK_TOOLCHAIN`, then `PATH`, then common install paths.
- **Your own Tank Pro stock firmware** (`.fwsc`, `0x13C000`-byte `.prct`, or 8 MiB flash backup `.bin`)
  passed via `--base-fw <path>` or `OTK_BASE_FW`.
- **Windows Administrator shell** for direct USB-C flashing/backup (WL83 `UBOOT1.00` SCSI transport,
  built into `tools/otk_scsi.py` and `tools/otk_nor_stub.c`). No external workspace is required.

## Recommended first-time workflow

```powershell
python tools/otk.py doctor
python tools/otk.py backup
$env:OTK_BASE_FW = "backups\tank-pro-<timestamp>\tank-pro-spi0-nor.bin"
python tools/otk.py build examples/hello_world
python tools/otk.py flash examples/hello_world
```

Replace `<timestamp>` with the folder printed by `backup`. Keep a second copy of the full backup somewhere safe. The [user guide](docs/USER_GUIDE.md) covers restoring it.

Optional environment variables:
- `OTK_TOOLCHAIN` — path to the Jieli `pi32/bin` directory
- `OTK_BASE_FW` — default stock `.fwsc` / `.prct` / 8 MiB backup `.bin`

## API summary ([include/otk.h](include/otk.h))

| Area | Functions |
|---|---|
| Display | `otk_fb`, `otk_clear`, `otk_pixel`, `otk_fill_rect`, `otk_rect`, `otk_text`, `otk_text_width`, `otk_u32`, `otk_hex32`, `otk_present`, `otk_backlight`, `OTK_RGB()` |
| Audio | `otk_audio_start`, `otk_audio_stop`, `otk_audio_process` (user callback), `otk_audio_mute`, `otk_audio_load_percent`, `otk_audio_overruns`, peaks |
| USB-MIDI | `otk_usb_midi_init`, `otk_usb_midi_deinit`, `otk_usb_midi_send`, `otk_usb_midi_read`, `otk_usb_midi_send_sysex`, `otk_usb_midi_connected`, `otk_usb_midi_enable_bootloader_command` |
| LEDs | `otk_fs_led`, `otk_led_rgb`, `otk_led_clear`, `otk_led_show`, `otk_btn_led_set/mask/show` |
| Encoders | `otk_enc_delta`, `otk_enc_position` |
| Keys | `otk_update`, `otk_keys`, `otk_keys_down/pressed/released`, `otk_key_name`, `OTK_KEY_*` |
| Time | `otk_millis`, `otk_ticks`, `otk_delay_ms`, `otk_delay_us` |
| System | `otk_reboot_to_bootloader`, `otk_build_id`, `otk_fault_hook` |

`otk_millis()` must be called at least once per ~10 s (the 32-bit 360 MHz counter wraps every 11.9 s);
`otk_update()` handles that and also services USB-MIDI.

## Recovery & safety

- **Hold HOME + SAVE, or FS1 + FS4, while powering on** → straight into WL83 `UBOOT1.00`, before user code runs.
- **Hold HOME + SAVE for 1 s** while calling `otk_update()` → reboots to `UBOOT1.00`.
- **USB-MIDI remote recovery:** sending `F0 22 24 35 7D F7` (via `python tools/otk.py recover` or any MIDI tool)
  detaches and reboots OTK USB-MIDI apps into `UBOOT1.00`.
- **Trailer check & fault handler:** a CPU exception or an interrupted flash drops back to `UBOOT1.00`.
- **Bootloader guard:** `flash`, `flash-file`, and `restore` compare bootloader sectors `0x000000..0x003FFF`
  before writing and refuse to proceed if they do not match the connected pedal.

## Note on USB VID:PID

`src/otk_usb_midi.c` uses the shared `pid.codes` test ID (`0x1209:0x0001`). If you distribute a product or
firmware built on Open TankPro SDK, obtain and set your own USB VID:PID.

## Documentation

- [docs/USER_GUIDE.md](docs/USER_GUIDE.md) — step-by-step setup, backup, flashing, testing, and restore guide
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — boot flow, memory map, PRCT layout
- [docs/HARDWARE.md](docs/HARDWARE.md) — register addresses, pinout, key/encoder/LED maps
- [docs/AUDIO.md](docs/AUDIO.md) — I2S signal path, clock recipes, latency
- [docs/USB_MIDI.md](docs/USB_MIDI.md) — descriptors, enumeration, remote recovery
- [CHANGELOG.md](CHANGELOG.md) — release history

## License and attribution

Copyright © 2026 [28spawn](https://github.com/28spawn) and Open TankPro SDK contributors.

Open TankPro SDK is licensed under the **GNU General Public License, version 3 only** (`GPL-3.0-only`). See [LICENSE](LICENSE) for the full text.

The startup, LCD, audio, and USB-MIDI drivers build on earlier work by the Tank Pro bare-metal firmware contributors. That work documented the pedal's board-specific setup and used Jieli WL83 register definitions as a reference for audio bring-up. See the [Jieli AC792 SDK](https://gitee.com/Jieli-Tech/fw-AC792_SDK/blob/ecedfc3f5909aeade281e43d29f03d95bc5d158c/LICENSE) and the [USB-IF MIDI 1.0 specification](https://www.usb.org/sites/default/files/midi10.pdf).

28spawn, the copyright holder of the earlier Tank Pro firmware, has authorized the portions reused in Open TankPro SDK for release under GPL-3.0-only. This authorization applies to the reused code included in this SDK.

M-VAVE Tank Pro and Jieli are identified for hardware compatibility. The Jieli toolchain and user-supplied firmware are separate from the SDK and retain their own terms.
