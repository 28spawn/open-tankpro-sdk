# OTK USB-MIDI

See [the USB-MIDI API](../include/otk_usb_midi.h) and the [MIDI Messages example](../examples/midi_messages/main.c).

This loop sends middle C on MIDI channel 1 while FS1 is held and echoes incoming short messages so the host can confirm receipt.

```c
#include "otk.h"
#include "otk_usb_midi.h"

int main(void) {
    otk_usb_midi_init();
    for (;;) {
        otk_update();
        if (otk_keys_pressed() & OTK_KEY(OTK_KEY_FS1))
            otk_usb_midi_send(0x90, 60, 100);
        if (otk_keys_released() & OTK_KEY(OTK_KEY_FS1))
            otk_usb_midi_send(0x80, 60, 0);

        uint8_t status, data1, data2;
        while (otk_usb_midi_read(&status, &data1, &data2))
            otk_usb_midi_send(status, data1, data2);
    }
}
```

**Status: builds; UNVERIFIED ON HARDWARE.** Controller bring-up and the endpoint/DMA handling follow what the stock
firmware does; enumeration has not been observed on a host yet. Please report what the LCD counters
(`SETUPS`, `RESETS`) show if it does not enumerate.

## What it is

A polled, full-speed, class-compliant USB-MIDI 1.0 device: one bulk-OUT and one bulk-IN endpoint (EP1, 64 bytes), one
virtual cable. No audio, mass-storage or vendor protocols. VID:PID `0x1209:0x0001` (pid.codes shared test ID â€” replace
with your own for anything you distribute), strings "Open TankPro SDK" / "Tank Pro MIDI".

`otk_update()` calls `otk_usb_midi_poll()` once `otk_usb_midi_init()` ran. During enumeration the host expects EP0
answers within tens of ms, so keep the main loop turning.

## Enumeration flow handled

GET_DESCRIPTOR (device, configuration, strings 0â€“2) Â· SET_ADDRESS (applied after the status stage) Â·
SET_CONFIGURATION 0/1 Â· GET_STATUS Â· GET_CONFIGURATION Â· SET/GET_INTERFACE (alt 0 only). Anything else is stalled.
Bus reset clears the state and queues.

## Registers used

| Address | Name | Meaning |
|---|---|---|
| `0x00FD000C..18` | HUSB_PHY0..3 | USB PHY power/PLL setup (values in `otk_usb_midi_init`) |
| `0x00FD2000` | HUSB_CON0 | wrapper control: `3` enable, `0x10` PHY locked (status), `0x800` FIFO0 read window, `0x1000` interrupt-flag latch |
| `0x00FC7D30` | PORTHUSB_CON | pad control (cleared) |
| `0x00FD2008` | EP1 TX length | bytes to DMA out |
| `0x00FD2020 / 24` | EP1 TX / RX DMA address | SRAM buffers |
| `0x00FD1000` | FADDR | device address |
| `0x00FD1001` | POWER | bit 6 SoftConn: attach |
| `0x00FD1002/04/06/08/0A/0B` | INTRTX / INTRRX / INTRTXE / INTRRXE / INTRUSB / INTRUSBE | read-to-clear flags (poll them), bit 2 of INTRUSB = bus reset |
| `0x00FD1020` | FIFO0 | EP0 data |
| `0x00FD1102 / 08` | EP0 CSR / COUNT | `0x01` RxPktRdy, `0x02` TxPktRdy, `0x08` DataEnd, `0x40` ServicedRxPktRdy, `0x60` stall |
| `0x00FD1110..18` | EP1 TXMAXP / TXCSR / RXMAXP / RXCSR / RXCOUNT | `TXCSR` bit 0 TxPktRdy, `RXCSR` bit 0 RxPktRdy |

Interrupts (the controller's IRQ 18) are not used; everything is polled.

## Limits

- One event per EP1 transfer on TX (roughly 1000 events/s at full-speed frame rate).
- 64-entry software queues each way; overflow drops.
- While this module owns the port the bootloader is not reachable directly, but the module itself understands the remote recovery command (below). The key combo (HOME + SAVE) also still works.
- TRS MIDI IN (UART1, 31 250 baud on PC10) is not implemented yet.

## Remote bootloader command

Send the SysEx message `F0 22 24 35 7D F7` to the *Tank Pro MIDI* port: the module detaches from USB and reboots into the WL83 bootloader (UBOOT1.00), after which the normal flasher can write a new image. `python tools/otk.py recover` sends it on Windows; any MIDI tool works too. It is matched on the SysEx byte stream across USB packets. Disable with `otk_usb_midi_enable_bootloader_command(0)` if your app uses that message for something else. The stock firmware accepts the same message.
