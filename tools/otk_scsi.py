# SPDX-License-Identifier: GPL-3.0-only
# SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors
"""Standalone Windows USB-SCSI transport for JieLi WL83 UBOOT1.00.

Communicates directly with the pedal's built-in USB bootloader via IOCTL_SCSI_PASS_THROUGH_DIRECT.
No external workspace or USB-serial bridge is required; run PowerShell as Administrator on Windows.
The WL83 CrcDecode stream cipher follows the public jl-uboot-tool documentation.
"""
from __future__ import annotations

import ctypes
import struct
import subprocess
import sys
import time

if sys.platform == "win32":
    from ctypes import wintypes

    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _kernel32.CreateFileW.restype = wintypes.HANDLE
    _kernel32.CreateFileW.argtypes = [
        wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
        wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE,
    ]
    _kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    _kernel32.DeviceIoControl.argtypes = [
        wintypes.HANDLE, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD,
        wintypes.LPVOID, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID,
    ]
    _INVALID_HANDLE = ctypes.c_void_p(-1).value
else:
    _kernel32 = None
    _INVALID_HANDLE = -1

_GENERIC_READ = 0x80000000
_GENERIC_WRITE = 0x40000000
_FILE_SHARE_READ = 0x00000001
_FILE_SHARE_WRITE = 0x00000002
_OPEN_EXISTING = 3
_IOCTL_SCSI_PASS_THROUGH_DIRECT = 0x4D014
_SCSI_DATA_OUT = 0
_SCSI_DATA_IN = 1

_CIPHER_MAGIC = "孟黎我爱你，玉林".encode("gb2312")


class _ScsiPassThroughDirect(ctypes.Structure):
    _fields_ = [
        ("Length", ctypes.c_uint16),
        ("ScsiStatus", ctypes.c_uint8),
        ("PathId", ctypes.c_uint8),
        ("TargetId", ctypes.c_uint8),
        ("Lun", ctypes.c_uint8),
        ("CdbLength", ctypes.c_uint8),
        ("SenseInfoLength", ctypes.c_uint8),
        ("DataIn", ctypes.c_uint8),
        ("DataTransferLength", ctypes.c_uint32),
        ("TimeOutValue", ctypes.c_uint32),
        ("DataBuffer", ctypes.c_void_p),
        ("SenseInfoOffset", ctypes.c_uint32),
        ("Cdb", ctypes.c_uint8 * 16),
    ]


class _SptdWithSense(ctypes.Structure):
    _fields_ = [
        ("sptd", _ScsiPassThroughDirect),
        ("filler", ctypes.c_uint32),
        ("sense", ctypes.c_uint8 * 32),
    ]


def crc16_xmodem(data: bytes, init: int = 0) -> int:
    crc = init & 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else ((crc << 1) & 0xFFFF)
    return crc


def jl_crc_cipher(data: bytes, key: int = 0xFFFFFFFF) -> bytes:
    """Symmetric WL83 UBOOT1.00 stream cipher."""
    crc = crc16_xmodem((key >> 16).to_bytes(2, "little"), key & 0xFFFF)
    out = bytearray(data)
    mlen = len(_CIPHER_MAGIC)
    for i in range(len(out)):
        crc = crc16_xmodem(_CIPHER_MAGIC[i % mlen : (i % mlen) + 1], crc)
        out[i] ^= crc & 0xFF
    return bytes(out)


def find_uboot_drive() -> str | None:
    if sys.platform != "win32":
        raise RuntimeError(
            "Direct WL83 USB-SCSI transport is currently implemented for Windows only."
        )
    ps = (
        "Get-CimInstance Win32_DiskDrive | "
        "Where-Object { $_.Model -match 'WL83' } | "
        "Select-Object -ExpandProperty DeviceID"
    )
    try:
        r = subprocess.run(
            ["powershell", "-NoProfile", "-Command", ps],
            capture_output=True, text=True, encoding="utf-8", errors="replace",
            timeout=15, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
    except subprocess.TimeoutExpired:
        return None
    drives = sorted({
        line.strip() for line in r.stdout.splitlines()
        if line.strip().upper().startswith(r"\\.\PHYSICALDRIVE")
    })
    if len(drives) > 1:
        raise RuntimeError(
            "Multiple WL83 UBOOT drives detected; disconnect other WL83 boards and retry: "
            + ", ".join(drives)
        )
    return drives[0] if drives else None


class UsbUboot:
    def __init__(self, path: str):
        if sys.platform != "win32" or _kernel32 is None:
            raise RuntimeError("UsbUboot requires Windows.")
        self.path = path
        self.h = _kernel32.CreateFileW(
            path,
            _GENERIC_READ | _GENERIC_WRITE,
            _FILE_SHARE_READ | _FILE_SHARE_WRITE,
            None,
            _OPEN_EXISTING,
            0,
            None,
        )
        if self.h == _INVALID_HANDLE:
            err = ctypes.get_last_error()
            raise OSError(f"CreateFileW({path}) failed: WinError {err} (run as Administrator if error 5)")

    def close(self) -> None:
        if _kernel32 is not None and self.h and self.h != _INVALID_HANDLE:
            _kernel32.CloseHandle(self.h)
            self.h = _INVALID_HANDLE

    def _scsi(self, cdb: bytes, data_in: int, buf: ctypes.Array | None, timeout_s: int = 10) -> bytes:
        req = _SptdWithSense()
        req.sptd.Length = ctypes.sizeof(_ScsiPassThroughDirect)
        req.sptd.CdbLength = len(cdb)
        req.sptd.SenseInfoLength = 32
        req.sptd.DataIn = data_in
        req.sptd.DataTransferLength = len(buf) if buf is not None else 0
        req.sptd.TimeOutValue = timeout_s
        req.sptd.DataBuffer = ctypes.addressof(buf) if buf is not None else 0
        req.sptd.SenseInfoOffset = _SptdWithSense.sense.offset
        for i, b in enumerate(cdb):
            req.sptd.Cdb[i] = b
        returned = wintypes.DWORD(0)
        for attempt in range(4):
            req.sptd.ScsiStatus = 0
            req.sptd.SenseInfoLength = 32
            req.sptd.DataIn = data_in
            req.sptd.DataTransferLength = len(buf) if buf is not None else 0
            ok = _kernel32.DeviceIoControl(
                self.h,
                _IOCTL_SCSI_PASS_THROUGH_DIRECT,
                ctypes.byref(req),
                ctypes.sizeof(req),
                ctypes.byref(req),
                ctypes.sizeof(req),
                ctypes.byref(returned),
                None,
            )
            if ok:
                break
            err = ctypes.get_last_error()
            if err not in (31, 121) or attempt == 3:
                raise OSError(f"DeviceIoControl(SCSI) failed: WinError {err}")
            time.sleep(0.05)
        if req.sptd.ScsiStatus != 0:
            raise OSError(f"SCSI status 0x{req.sptd.ScsiStatus:02x}")
        return bytes(buf) if buf is not None else b""

    def memr(self, addr: int, length: int) -> bytes:
        out = bytearray()
        off = 0
        while off < length:
            chunk = min(512, length - off)
            cdb = struct.pack(">HIH", 0xFD07, addr + off, chunk) + b"\xFF" * 8
            buf = (ctypes.c_uint8 * chunk)()
            out.extend(jl_crc_cipher(self._scsi(cdb, _SCSI_DATA_IN, buf)))
            off += chunk
        return bytes(out)

    def memw(self, addr: int, data: bytes) -> None:
        off = 0
        while off < len(data):
            chunk = jl_crc_cipher(data[off : off + 512])
            crc = crc16_xmodem(chunk)
            cdb = struct.pack(">HIHB", 0xFB06, addr + off, len(chunk), 0) + struct.pack("<H", crc) + b"\xFF" * 5
            buf = (ctypes.c_uint8 * len(chunk)).from_buffer_copy(chunk)
            self._scsi(cdb, _SCSI_DATA_OUT, buf)
            off += len(chunk)

    def jump(self, addr: int, arg: int = 0) -> bytes:
        cdb = struct.pack(">HIH", 0xFB08, addr, arg & 0xFFFF) + b"\xFF" * 8
        buf = (ctypes.c_uint8 * 16)()
        return self._scsi(cdb, _SCSI_DATA_IN, buf)
