# Open TankPro SDK — Step-by-Step User Guide

This guide walks you from a fresh checkout to backing up your **M-VAVE Tank Pro**, building and flashing the
two examples, verifying hardware, writing your own app, and restoring stock firmware safely.

> **Before you start:** Open TankPro SDK is unofficial and hardware-unverified (pre-v0.1). Always take a full
> **8 MiB backup** before flashing anything custom, and start audio tests with your amp or headphones turned down.

---

## Step 1 — Prerequisites

1. **Windows 10/11 (x64)** — direct USB-C flashing/backup currently uses Windows APIs.
2. **Python 3.10+** on `PATH`.
3. **Jieli `pi32v2` toolchain** (`clang`, `pi32v2-ld`, `llvm-objcopy`, `llvm-nm`, and `pi32v2-lib/r3/libc.a`).
   - Either add its `bin` folder to `PATH`, or set the `OTK_TOOLCHAIN` environment variable:
     ```powershell
     $env:OTK_TOOLCHAIN = "C:\path\to\pi32\bin"
     ```
4. **Your own stock Tank Pro firmware** (`.fwsc`, `0x13C000`-byte `.prct`, or an 8 MiB backup `.bin`).
   - Set it once per shell so you don't have to pass `--base-fw` on every command:
     ```powershell
     $env:OTK_BASE_FW = "C:\path\to\your\TANK_PRO_v40.fwsc"
     ```
5. **A USB-C data cable** (not charge-only). Close any DAW or MIDI apps before flashing or recovering.

---

## Step 2 — Check your environment (`doctor`)

Open PowerShell inside the `open-tankpro-sdk` folder and run:

```powershell
python tools/otk.py doctor
```

Confirm every built-in line shows `[ok]`. If `base stock firmware` shows `[OPTIONAL]`, pass `--base-fw <path>`
or set `$env:OTK_BASE_FW`.

---

## Step 3 — Back up your pedal first (Administrator)

Open **PowerShell as Administrator**, `cd` into `open-tankpro-sdk`, and run:

```powershell
python tools/otk.py backup
```

- If the pedal is running stock firmware (or an OTK USB-MIDI app), `otk.py` sends the USB-MIDI recovery SysEx
  (`F0 22 24 35 7D F7`) to reboot it into `WL83 UBOOT1.00`.
- If it does not enter recovery automatically, **power off**, hold **HOME + SAVE** (or **FS1 + FS4**), and
  **power on** while holding them, then re-run `python tools/otk.py backup`.
- Wait until all 8 MiB are read. The backup is saved under `backups/tank-pro-<timestamp>/`:
  - `tank-pro-spi0-nor.bin` — complete 8 MiB SPI0 NOR flash image
  - `backup_manifest.json` — chip JEDEC ID and SHA-256 checksum

Keep a copy of this folder somewhere safe outside the repo.

You can also use that backup directly as your base firmware:

```powershell
$env:OTK_BASE_FW = "backups\tank-pro-<timestamp>\tank-pro-spi0-nor.bin"
```

---

## Step 4 — Build and flash `hello_world`

Build and flash the example to check the display, controls, audio passthrough, and USB-MIDI.

```powershell
python tools/otk.py build examples/hello_world
python tools/otk.py flash examples/hello_world
```

- Press a button or footswitch and check its name next to `KEYS:`.
- Hold **HOME + SAVE for 1 second** to reboot into `WL83 UBOOT1.00`.

## Step 5 — Test audio in Hello World

Turn the amp or interface down before testing passthrough. If the screen says `MUTED`, tap **FS1** once to unmute. FS1 toggles mute and glows dim red while muted. **PARA** adjusts gain, and **FS2** cycles the input source through left, right, and left plus right. Check the input and output meters while playing. `NO IRQ` means the audio callback has processed zero blocks.

## Step 6 — Test USB-MIDI with `midi_messages`

```powershell
python tools/otk.py flash examples/midi_messages
```

1. Connect the pedal with a USB-C data cable. Open **Tank Pro MIDI** for input and output in a MIDI monitor or DAW. Keep MIDI thru off to prevent an echo loop.
2. Press and release **FS1**. The host should see channel 1 Note On `90 3C 64` and Note Off `80 3C 00`. **FS2** sends CC 64, **FS3** cycles Program Change, and **FS4** sends test SysEx. **PARA** sends CC 1, and **MASTER** sends Pitch Bend.
3. Send channel 1 CC 1 with value 64 (`B0 01 40`) from the host. The pedal should show `00B00140` on its `LAST RX` row, and the same three bytes should arrive back at the host. Incoming short MIDI messages are echoed.

- Test remote recovery from the PC:
  ```powershell
  python tools/otk.py recover
  ```
  The pedal should detach from MIDI and reappear as `WL83 UBOOT1.00`.

---

## Step 7 — Restore stock firmware (or flash another file)

To return to your stock firmware safely:

```powershell
python tools/otk.py restore --base-fw path\to\your\TANK_PRO_v40.fwsc
```

Or pass any supported image to `flash-file`:

```powershell
python tools/otk.py flash-file path\to\original.fwsc             # official .fwsc package
python tools/otk.py flash-file path\to\tank-pro-spi0-nor.bin     # full 8 MiB backup dump
python tools/otk.py flash-file path\to\custom.prct               # 0x13C000-byte PRCT image
python tools/otk.py flash-file path\to\app.bin                   # bare app.bin (requires --base-fw / OTK_BASE_FW)
```

Before writing, `otk.py` checks bootloader sectors `0x000000..0x003FFF` and **refuses to flash** if they do
not match the connected pedal. Only differing 4 KiB writable sectors are written, and each one is read back
and verified.

---

## Step 9 — Create your own app

1. Create a folder anywhere (for example `my_app/`) with a `main.c`:
   ```c
   #include "otk.h"

   int main(void) {
       otk_clear(OTK_BLACK);
       otk_text(20, 100, "MY TANK APP", OTK_GREEN, OTK_BLACK, 3);
       otk_present();
       for (;;) otk_update();
   }
   ```
2. Build and flash it:
   ```powershell
   python tools/otk.py build path\to\my_app
   python tools/otk.py flash path\to\my_app
   ```
3. To add audio, `#include "otk_audio.h"`, implement `void otk_audio_process(...)`, and call `otk_audio_start()`.
4. To add USB-MIDI, `#include "otk_usb_midi.h"` and call `otk_usb_midi_init()` (`otk_update()` polls it).

---

## Troubleshooting

| Symptom | Fix |
|---|---|
| `WinError 5` / Access denied | Re-run PowerShell **as Administrator**. |
| `WL83 UBOOT1.00 USB drive not found` | Use a data-capable USB-C cable, or power on while holding **HOME + SAVE** (or **FS1 + FS4**). |
| `Tank Pro USB MIDI port not found` during `recover` | Close other MIDI apps/DAWs, or use the power-on button combo instead. |
| `Refusing to flash: boot region sector ... does not match` | You supplied a different firmware revision's bootloader. Use your own pedal's backup or matching `.fwsc`. |
| Screen stays dark after booting | Hold **HOME + SAVE** while powering on to enter UBOOT, then `restore`. |
| Wrong audio pitch | Measure the output rate and report it with your hardware revision. |
| `Base stock firmware not found` | Set `$env:OTK_BASE_FW` or pass `--base-fw path\to\stock.fwsc`. |
