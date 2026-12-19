# SPDX-License-Identifier: GPL-3.0-only
# SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors
"""Clean-room USB-MIDI recovery reboot helper (Windows winmm) for the M-VAVE Tank Pro.

Sends the standard SysEx command  F0 22 24 35 7D F7  which both the stock firmware and
Open TankPro SDK USB-MIDI apps recognise to detach cleanly and reboot into WL83 UBOOT1.00.
"""
from __future__ import annotations

import ctypes
import sys
import threading
import time

RECOVERY_SYSEX = bytes([0xF0, 0x22, 0x24, 0x35, 0x7D, 0xF7])


def send_recovery_reboot(log=print) -> None:
    if sys.platform != "win32":
        raise RuntimeError(
            "Automatic USB-MIDI recovery reboot is currently implemented for Windows only. "
            "Send SysEx F0 22 24 35 7D F7 manually, or hold HOME+SAVE (or FS1+FS4) while powering on."
        )

    winmm = ctypes.windll.winmm
    winmm.midiOutGetNumDevs.argtypes = []
    winmm.midiOutGetNumDevs.restype = ctypes.c_uint
    winmm.midiOutGetDevCapsW.argtypes = [ctypes.c_size_t, ctypes.c_void_p, ctypes.c_uint]
    winmm.midiOutGetDevCapsW.restype = ctypes.c_uint
    winmm.midiOutOpen.argtypes = [
        ctypes.POINTER(ctypes.c_void_p), ctypes.c_uint, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_uint32
    ]
    winmm.midiOutOpen.restype = ctypes.c_uint
    winmm.midiOutPrepareHeader.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
    winmm.midiOutPrepareHeader.restype = ctypes.c_uint
    winmm.midiOutLongMsg.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
    winmm.midiOutLongMsg.restype = ctypes.c_uint
    winmm.midiOutUnprepareHeader.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
    winmm.midiOutUnprepareHeader.restype = ctypes.c_uint
    winmm.midiOutClose.argtypes = [ctypes.c_void_p]
    winmm.midiOutClose.restype = ctypes.c_uint

    class MIDIOUTCAPSW(ctypes.Structure):
        _fields_ = [
            ("wMid", ctypes.c_uint16), ("wPid", ctypes.c_uint16),
            ("vDriverVersion", ctypes.c_uint32), ("szPname", ctypes.c_wchar * 32),
            ("wTechnology", ctypes.c_uint16), ("wVoices", ctypes.c_uint16),
            ("wNotes", ctypes.c_uint16), ("wChannelMask", ctypes.c_uint16),
            ("dwSupport", ctypes.c_uint32),
        ]

    class MIDIHDR(ctypes.Structure):
        _fields_ = [
            ("lpData", ctypes.c_char_p), ("dwBufferLength", ctypes.c_uint32),
            ("dwBytesRecorded", ctypes.c_uint32), ("dwUser", ctypes.c_size_t),
            ("dwFlags", ctypes.c_uint32), ("lpNext", ctypes.c_void_p),
            ("reserved", ctypes.c_size_t), ("dwOffset", ctypes.c_uint32),
            ("dwReserved", ctypes.c_size_t * 8),
        ]

    preferred = []
    generic = []
    for i in range(winmm.midiOutGetNumDevs()):
        caps = MIDIOUTCAPSW()
        if winmm.midiOutGetDevCapsW(i, ctypes.byref(caps), ctypes.sizeof(caps)):
            continue
        name = caps.szPname
        if "tank pro" in name.lower():
            preferred.append((i, name))
        elif "usb-midi" in name.lower():
            generic.append((i, name))

    ports = preferred or generic
    if not ports:
        raise RuntimeError("Tank Pro USB MIDI port not found. Connect the pedal via USB and retry.")
    if len(ports) != 1:
        raise RuntimeError("Multiple matching USB MIDI ports found. Disconnect other MIDI devices and retry.")

    dev_id, name = ports[0]
    h = ctypes.c_void_p()
    rc = winmm.midiOutOpen(ctypes.byref(h), dev_id, 0, 0, 0)
    if rc != 0:
        raise RuntimeError(f"Could not open {name} (MIDI error {rc}). Close other MIDI apps and retry.")

    buf = ctypes.create_string_buffer(RECOVERY_SYSEX, len(RECOVERY_SYSEX))
    hdr = MIDIHDR()
    hdr.lpData = ctypes.cast(buf, ctypes.c_char_p)
    hdr.dwBufferLength = len(RECOVERY_SYSEX)
    prepared = False
    try:
        rc = winmm.midiOutPrepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
        if rc != 0:
            raise RuntimeError(f"Could not prepare recovery command (MIDI error {rc})")
        prepared = True
        rc = winmm.midiOutLongMsg(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
        if rc != 0:
            raise RuntimeError(f"Could not send recovery command to {name} (MIDI error {rc})")
        log(f"[recover] Sent USB-MIDI recovery SysEx to {name}.")
        time.sleep(0.3)
    finally:
        def _cleanup() -> None:
            try:
                if prepared:
                    winmm.midiOutUnprepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
            finally:
                winmm.midiOutClose(h)

        t = threading.Thread(target=_cleanup, name="otk-midi-close", daemon=True)
        t.start()
        t.join(timeout=2.0)
