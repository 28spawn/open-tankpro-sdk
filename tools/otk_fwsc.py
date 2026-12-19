# SPDX-License-Identifier: GPL-3.0-only
# SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors
"""Clean-room FWSC / PRCT container helpers for the M-VAVE Tank Pro (AC792N / WL83).

Implements only the documented container framing, CRC-16/XMODEM, JieLi LFSR stream cipher,
and PRCT app-directory packing needed by Open TankPro SDK. No vendor firmware is bundled here;
callers supply their own stock `.fwsc`, `.prct`, or full 8 MiB flash dump.
"""
from __future__ import annotations

import struct

APP_DIR_BASE = 0x5000
APP_FLASH_REL = 0x000120
XIP_BASE = 0x18000120
PRCT_SIZE = 0x13C000
CONFIG_OFFSET = 0x4450
CONFIG_SIZE = 666
DEFAULT_SFC_KEY = 0x980F


def crc16_xmodem(data: bytes, init: int = 0x0000) -> int:
    """CRC-16/XMODEM (poly 0x1021, init 0x0000)."""
    crc = init & 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else ((crc << 1) & 0xFFFF)
    return crc


def jl_lfsr(length: int, seed: int = 0xFFFF) -> bytes:
    """JieLi 16-bit LFSR keystream (poly 0x1021)."""
    crc = seed & 0xFFFF
    out = bytearray(length)
    for i in range(length):
        out[i] = crc & 0xFF
        crc = ((crc << 1) ^ (0x1021 if (crc & 0x8000) else 0)) & 0xFFFF
    return bytes(out)


def xor_bytes(a: bytes, b: bytes) -> bytes:
    return bytes(x ^ y for x, y in zip(a, b))


def sfc_crypt_region(
    flash: bytes, start: int, length: int, sfc_key: int = DEFAULT_SFC_KEY, base_addr: int = APP_DIR_BASE
) -> bytes:
    """Encrypt or decrypt (symmetric XOR) an SFC-scrambled flash region relative to base_addr."""
    out = bytearray(length)
    end = start + length
    pos = start
    while pos < end:
        rel_blk = (pos - base_addr) & ~0x1F
        blk_start = base_addr + rel_blk
        ks = jl_lfsr(32, sfc_key ^ ((rel_blk >> 2) & 0xFFFF))
        blk_end = min(blk_start + 32, end)
        for p in range(pos, blk_end):
            out[p - start] = flash[p] ^ ks[p - blk_start]
        pos = blk_end
    return bytes(out)


def strip_fwsc_watermark(raw: bytes) -> tuple[bytes, str]:
    """Remove the 20-byte watermark interleaved at 0x2F + 0x30*i in the first 960 bytes."""
    if len(raw) < 960:
        raise ValueError("Incomplete FWSC container (shorter than 960 bytes)")
    out = bytearray()
    wm = bytearray()
    pos = 0
    for _ in range(20):
        out.extend(raw[pos : pos + 47])
        wm.append(raw[pos + 47])
        pos += 48
    out.extend(raw[pos:])
    chars = []
    for i, b in enumerate(wm):
        if b == 0x7D:
            break
        chars.append(chr((b - (i + 1)) & 0xFF))
    return bytes(out), "".join(chars)


def extract_prct_from_fwsc(raw: bytes) -> bytes:
    """Extract and CRC-verify the 0x13C000-byte Tank Pro flash.bin (PRCT) from a .fwsc file."""
    ufw, _ = strip_fwsc_watermark(raw)
    header = xor_bytes(ufw[:64], jl_lfsr(64))
    crc, _, length, count = struct.unpack_from("<HHIH", header)
    dir_end = 64 + count * 80
    if (
        crc16_xmodem(header[2:]) != crc
        or length != len(ufw)
        or dir_end > len(ufw)
        or header[16:32].split(b"\0", 1)[0] != b"AC792N"
    ):
        raise ValueError("Invalid AC792N FWSC header or directory")
    key = jl_lfsr(80)
    image = None
    for off in range(64, dir_end, 80):
        entry = xor_bytes(ufw[off : off + 80], key)
        if entry[64:80].split(b"\0", 1)[0] != b"flash.bin":
            continue
        _, _, checksum, _, start, size, _, encrypted = struct.unpack_from("<HHHHIIII", entry)
        if image is not None or size != PRCT_SIZE or start < dir_end or start + size > len(ufw) or encrypted:
            raise ValueError("FWSC must contain one unencrypted 0x13C000-byte flash.bin entry")
        image = ufw[start : start + size]
        if crc16_xmodem(image) != checksum:
            raise ValueError("FWSC flash.bin CRC mismatch")
    if image is None:
        raise ValueError("FWSC does not contain a Tank Pro flash.bin entry")
    return image


def find_sfc_key(flash: bytes, app_dir_addr: int = APP_DIR_BASE) -> int:
    """Recover the 16-bit SFC key from the 0xFF-padded tail slot at app_dir_addr + 0x100."""
    ks32 = bytes(b ^ 0xFF for b in flash[app_dir_addr + 0x100 : app_dir_addr + 0x120])
    for seed in range(65536):
        if jl_lfsr(6, seed) == ks32[:6] and jl_lfsr(32, seed) == ks32:
            return seed ^ ((0x100 >> 2) & 0xFFFF)
    raise ValueError("Could not recover SFC key from PRCT app directory")


def validate_prct(image: bytes, sfc_key: int | None = None) -> tuple[int, int]:
    """Validate PRCT app directory and payload CRCs. Returns (app_len, area_size)."""
    if len(image) != PRCT_SIZE:
        raise ValueError(f"PRCT image must be exactly 0x{PRCT_SIZE:X} bytes, got {len(image):#x}")
    if sfc_key is None:
        sfc_key = DEFAULT_SFC_KEY
    app_dir = sfc_crypt_region(image, APP_DIR_BASE, 0x120, sfc_key, APP_DIR_BASE)
    for entry_off in (0, 32, 64):
        entry = app_dir[entry_off : entry_off + 32]
        if struct.unpack_from("<H", entry, 0)[0] != crc16_xmodem(entry[2:]):
            raise ValueError(f"Invalid PRCT app directory entry CRC at 0x{entry_off:X}")
    _, area_crc, area_rel, area_size, _ = struct.unpack_from("<HHIII", app_dir, 0)
    if area_rel != XIP_BASE or area_size < 0x120 or APP_DIR_BASE + area_size > len(image):
        raise ValueError("Invalid PRCT app_area_head bounds")
    area = sfc_crypt_region(image, APP_DIR_BASE, area_size, sfc_key, APP_DIR_BASE)
    if crc16_xmodem(area[0x20:]) != area_crc:
        raise ValueError("PRCT app_area_head data CRC mismatch")
    _, app_crc, app_rel, app_len, _ = struct.unpack_from("<HHIII", app_dir, 32)
    _, cfg_crc, cfg_rel, cfg_len, _ = struct.unpack_from("<HHIII", app_dir, 64)
    if (
        app_rel < 0x120
        or app_len == 0
        or app_rel + app_len > area_size
        or cfg_rel < app_rel + app_len
        or cfg_rel + cfg_len > area_size
    ):
        raise ValueError("PRCT app/cfg entries lie outside app_area_head")
    app_data = sfc_crypt_region(image, APP_DIR_BASE + app_rel, app_len, sfc_key, APP_DIR_BASE)
    cfg_data = sfc_crypt_region(image, APP_DIR_BASE + cfg_rel, cfg_len, sfc_key, APP_DIR_BASE)
    if crc16_xmodem(app_data) != app_crc:
        raise ValueError("PRCT app.bin payload CRC mismatch")
    if crc16_xmodem(cfg_data) != cfg_crc:
        raise ValueError("PRCT cfg_tool.bin payload CRC mismatch")
    return app_len, area_size


def load_base_prct(raw: bytes) -> bytes:
    """Accept a .fwsc, a 0x13C000-byte .prct, or an 8 MiB full flash dump and return the PRCT bytes."""
    if len(raw) == PRCT_SIZE:
        validate_prct(raw)
        return raw
    if len(raw) == 0x800000:
        prct = raw[:PRCT_SIZE]
        validate_prct(prct)
        return prct
    prct = extract_prct_from_fwsc(raw)
    validate_prct(prct)
    return prct


def pack_prct(app_bytes: bytes, base_prct: bytes, sfc_key: int = DEFAULT_SFC_KEY) -> tuple[bytes, list[int]]:
    """Pack a bare app.bin into a copy of base_prct, preserving boot/config/cfg_tool.bin.

    Returns (new_prct_bytes, changed_4k_sector_addresses).
    """
    if len(base_prct) != PRCT_SIZE:
        raise ValueError(f"Base PRCT must be 0x{PRCT_SIZE:X} bytes, got {len(base_prct):#x}")
    app_dir = bytearray(sfc_crypt_region(base_prct, APP_DIR_BASE, 0x120, sfc_key, APP_DIR_BASE))
    _, _, orig_a0_off, _, _ = struct.unpack_from("<HHIII", app_dir, 0)
    _, _, app_rel, stock_app_len, _ = struct.unpack_from("<HHIII", app_dir, 32)
    _, _, cfg_rel, cfg_len, _ = struct.unpack_from("<HHIII", app_dir, 64)
    if app_rel != APP_FLASH_REL:
        raise ValueError(f"Unexpected base app flash offset: {app_rel:#x} != {APP_FLASH_REL:#x}")
    if len(app_bytes) > stock_app_len:
        raise ValueError(f"App too large for slot: {len(app_bytes):,} > {stock_app_len:,} B")

    stock_cfg = sfc_crypt_region(base_prct, APP_DIR_BASE + cfg_rel, cfg_len, sfc_key, APP_DIR_BASE)
    aligned_app = app_bytes + b"\x00" * ((16 - (len(app_bytes) % 16)) % 16)
    new_app_len = len(aligned_app)
    new_cfg_rel = APP_FLASH_REL + new_app_len
    new_a0_sz = new_cfg_rel + len(stock_cfg) + 1

    struct.pack_into("<HII", app_dir, 32 + 2, crc16_xmodem(aligned_app), APP_FLASH_REL, new_app_len)
    struct.pack_into("<H", app_dir, 32, crc16_xmodem(bytes(app_dir[32 + 2 : 64])))

    struct.pack_into("<HII", app_dir, 64 + 2, crc16_xmodem(stock_cfg), new_cfg_rel, len(stock_cfg))
    struct.pack_into("<H", app_dir, 64, crc16_xmodem(bytes(app_dir[64 + 2 : 96])))

    area_plain = bytearray(new_a0_sz)
    area_plain[0:0x120] = app_dir
    area_plain[APP_FLASH_REL : APP_FLASH_REL + new_app_len] = aligned_app
    area_plain[new_cfg_rel : new_cfg_rel + len(stock_cfg)] = stock_cfg
    area_plain[new_a0_sz - 1] = 0xFF

    struct.pack_into("<HII", app_dir, 2, crc16_xmodem(bytes(area_plain[0x20:new_a0_sz])), orig_a0_off, new_a0_sz)
    struct.pack_into("<H", app_dir, 0, crc16_xmodem(bytes(app_dir[2:32])))
    area_plain[0:0x120] = app_dir

    tmp = bytearray(base_prct)
    tmp[APP_DIR_BASE : APP_DIR_BASE + new_a0_sz] = area_plain
    new_flash = bytearray(base_prct)
    new_flash[APP_DIR_BASE : APP_DIR_BASE + new_a0_sz] = sfc_crypt_region(
        bytes(tmp), APP_DIR_BASE, new_a0_sz, sfc_key, APP_DIR_BASE
    )
    validate_prct(bytes(new_flash), sfc_key)
    end_sec = (APP_DIR_BASE + new_a0_sz + 0xFFF) & ~0xFFF
    sectors = list(range(APP_DIR_BASE, end_sec, 0x1000))
    return bytes(new_flash), sectors
