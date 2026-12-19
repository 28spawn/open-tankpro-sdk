#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# SPDX-FileCopyrightText: 2026 28spawn (Open TankPro SDK) and contributors
"""otk.py - Open TankPro SDK build / pack / backup / flash / restore tool for the M-VAVE Tank Pro.

  python tools/otk.py doctor
  python tools/otk.py backup [--out DIR]                     # full 8 MiB SPI0 NOR backup over USB (UBOOT, Admin)
  python tools/otk.py build  examples/hello_world            # -> <project>/build/app.bin + tankpro.prct
  python tools/otk.py flash  examples/hello_world            # build + flash over USB (UBOOT mode, Admin)
  python tools/otk.py flash-file <file.{fwsc,prct,bin}>      # flash an original .fwsc, .prct, full dump, or app.bin
  python tools/otk.py restore --base-fw <file>               # restore stock firmware (checks boot region, Admin)
  python tools/otk.py recover                                # send USB-MIDI SysEx to reboot into UBOOT

Environment overrides:
  OTK_TOOLCHAIN     directory containing clang / pi32v2-ld / llvm-objcopy (Jieli pi32 toolchain)
  OTK_BASE_FW       your stock .fwsc, .prct (0x13C000 B), or 8 MiB full flash dump used as the packing/restore base
"""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
SDK = HERE.parent
sys.path.insert(0, str(HERE))
import otk_fwsc  # noqa: E402
import otk_scsi  # noqa: E402
import otk_usb   # noqa: E402

XIP_BASE = otk_fwsc.XIP_BASE
TRAILER_MAGIC = 0x4F544B21  # "OTK!"
MAX_APP_BYTES = 0x130000
PRCT_SIZE = otk_fwsc.PRCT_SIZE
FULL_FLASH_SIZE = 0x800000
ALLOW_CONFIG_SECTOR_KEY = 0x4C5A3443

STUB_ADDR = 0x00110000
CTRL_ADDR = 0x00110F00
BUF_ADDR = 0x00111000
BACKUP_CHUNK = 16 * 1024
SUPPORTED_JEDEC = {
    0xEF4017: "Winbond W25Q64",
    0xC84017: "GigaDevice GD25Q64",
}


def _find_toolchain() -> Path:
    env = os.environ.get("OTK_TOOLCHAIN")
    if env:
        return Path(env).expanduser().resolve()
    exe = shutil.which("pi32v2-ld")
    if exe:
        return Path(exe).resolve().parent
    candidates = [
        Path.home() / "tools" / "jieli" / "C$" / "JL" / "pi32" / "bin",
        Path(r"C:\JL\pi32\bin"),
        Path("/opt/jieli/pi32v2/bin"),
    ]
    for c in candidates:
        if c.is_dir():
            return c
    return candidates[0]


def _find_base_fw(explicit: Path | None) -> Path | None:
    if explicit is not None:
        return explicit.expanduser().resolve()
    env = os.environ.get("OTK_BASE_FW")
    if env:
        return Path(env).expanduser().resolve()
    return None


TOOLCHAIN = _find_toolchain()


def run(cmd: list[str]) -> str:
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if p.returncode != 0:
        raise SystemExit(f"command failed ({p.returncode}): {' '.join(map(str, cmd))}\n{p.stdout}\n{p.stderr}")
    if p.stderr.strip():
        print(p.stderr.strip())
    return p.stdout


def tool(name: str) -> Path:
    return TOOLCHAIN / (name + (".exe" if os.name == "nt" else ""))


def build_nor_stub() -> bytes:
    """Compile the standalone SPI0 NOR reader/writer stub (tools/otk_nor_stub.c) for SRAM 0x00110000."""
    src = HERE / "otk_nor_stub.c"
    ld = HERE / "otk_nor_stub.ld"
    out_dir = HERE / "build"
    out_dir.mkdir(parents=True, exist_ok=True)
    obj = out_dir / "otk_nor_stub.o"
    elf = out_dir / "otk_nor_stub.elf"
    raw = out_dir / "otk_nor_stub.bin"
    run([
        tool("clang"), "-target", "pi32v2", "-mcpu=r3", "-Os",
        "-ffreestanding", "-fno-builtin", "-fno-pic", "-c", src, "-o", obj,
    ])
    run([tool("pi32v2-ld"), "-T", ld, obj, "-o", elf])
    run([tool("llvm-objcopy"), "-O", "binary", "-j", ".text", elf, raw])
    data = raw.read_bytes()
    if not data or len(data) > (CTRL_ADDR - STUB_ADDR):
        raise SystemExit(f"NOR stub out of bounds: {len(data)} bytes")
    return data


def doctor(base_fw: Path | None) -> int:
    ok = True
    checks: list[tuple[str, Path | None, bool]] = [
        ("toolchain clang", tool("clang"), True),
        ("toolchain linker", tool("pi32v2-ld"), True),
        ("toolchain objcopy", tool("llvm-objcopy"), True),
        ("toolchain nm", tool("llvm-nm"), True),
        ("pi32v2 libc", TOOLCHAIN.parent / "pi32v2-lib" / "r3" / "libc.a", True),
        ("FWSC/PRCT helper (built-in)", HERE / "otk_fwsc.py", True),
        ("USB-MIDI recovery helper (built-in)", HERE / "otk_usb.py", True),
        ("WL83 USB-SCSI transport (built-in)", HERE / "otk_scsi.py", True),
        ("SPI0 NOR stub source (built-in)", HERE / "otk_nor_stub.c", True),
    ]
    fw = _find_base_fw(base_fw)
    checks.append(("base stock firmware (OTK_BASE_FW / --base-fw)", fw, False))
    for label, path, required in checks:
        good = path is not None and path.exists()
        if required:
            ok &= good
        tag = "ok" if good else ("MISSING" if required else "OPTIONAL")
        print(f"[{tag}] {label}: {path if path is not None else '(not set — pass --base-fw when packing/restoring)'}")
    return 0 if ok else 1


def collect_sources(project: Path) -> list[Path]:
    srcs = sorted((SDK / "src").glob("*.c")) + sorted((SDK / "src").glob("*.S"))
    user = [p for p in sorted(project.rglob("*.c")) if "build" not in p.relative_to(project).parts]
    if not user:
        raise SystemExit(f"no .c files found in {project}")
    return srcs + user


def build(project: Path, out: Path | None = None, opt: str = "-Os") -> tuple[bytes, Path]:
    project = project.resolve()
    bdir = (out or project / "build").resolve()
    bdir.mkdir(parents=True, exist_ok=True)
    sources = collect_sources(project)

    digest = hashlib.sha256()
    for s in sources + sorted((SDK / "include").glob("*.h")) + sorted((SDK / "src").glob("*.h")) + [SDK / "src" / "otk.ld"]:
        digest.update(s.read_bytes())
    build_id = int.from_bytes(digest.digest()[:4], "big") or 1

    common = ["-target", "pi32v2", "-mcpu=r3"]
    cflags = common + [
        opt, "-g", "-Wall", "-ffreestanding", "-fno-builtin", "-fno-pic",
        "-ffunction-sections", "-fdata-sections",
        "-isystem", TOOLCHAIN.parent / "pi32v2-include",
        "-I", SDK / "include", "-I", SDK / "src", "-I", project,
        f"-DOTK_BUILD_ID=0x{build_id:08X}u",
    ]
    objs: list[Path] = []
    for src in sources:
        obj = bdir / (src.stem + (".S.o" if src.suffix == ".S" else ".o"))
        if any(o.name == obj.name for o in objs):
            obj = bdir / f"{abs(hash(str(src))) & 0xFFFFFF:06x}_{obj.name}"
        if src.suffix == ".S":
            run([tool("clang"), *common, f"-DOTK_BUILD_ID_ASM=0x{build_id:08X}", "-c", src, "-o", obj])
        else:
            run([tool("clang"), *cflags, "-c", src, "-o", obj])
        objs.append(obj)

    lib = TOOLCHAIN.parent / "pi32v2-lib" / "r3"
    elf = bdir / "app.elf"
    run([
        tool("pi32v2-ld"), "--gc-sections", "-T", SDK / "src" / "otk.ld", *objs,
        lib / "libm.a", lib / "libc.a", lib / "libcompiler-rt.a", "-o", elf,
    ])

    syms: dict[str, int] = {}
    for line in run([tool("llvm-nm"), "-n", elf]).splitlines():
        parts = line.split()
        if len(parts) >= 3:
            syms[parts[2]] = int(parts[0], 16)

    parts_out = []
    for sec, load_sym in ((".text", None), (".data", "_data_load"), (".app_trailer", "_app_trailer_start")):
        p = bdir / f"sec{sec}.bin"
        if p.exists():
            p.unlink()
        run([tool("llvm-objcopy"), "-O", "binary", "-j", sec, elf, p])
        data = p.read_bytes() if p.exists() else b""
        parts_out.append((0 if load_sym is None else syms[load_sym] - XIP_BASE, data))
    img = bytearray(max(off + len(d) for off, d in parts_out))
    for off, d in parts_out:
        img[off : off + len(d)] = d
    app = bytes(img)

    trailer = struct.pack("<III", TRAILER_MAGIC, build_id, (~build_id) & 0xFFFFFFFF)
    if app[-12:] != trailer:
        raise SystemExit("internal error: end-of-image trailer is not at the tail of app.bin")
    if len(app) > MAX_APP_BYTES:
        raise SystemExit(f"app too large: {len(app)} > {MAX_APP_BYTES}")
    bss_end, ustack = syms["_bss_end"], syms["_ustack_top"]
    (bdir / "app.bin").write_bytes(app)
    print(f"[build] id=0x{build_id:08X}  app.bin={len(app):,} B  SRAM bss ends 0x{bss_end:08X} "
          f"(user stack headroom {ustack - bss_end:,} B)")
    return app, bdir


def pack(app: bytes, bdir: Path, base_fw: Path | None) -> tuple[Path, bytes, list[int]]:
    fw_path = _find_base_fw(base_fw)
    if fw_path is None or not fw_path.is_file():
        raise SystemExit(
            "Base stock firmware not found. Provide your own Tank Pro .fwsc, .prct, or full 8 MiB backup "
            "via --base-fw <path> or OTK_BASE_FW."
        )
    base_prct = otk_fwsc.load_base_prct(fw_path.read_bytes())
    new_prct, sectors = otk_fwsc.pack_prct(app, base_prct)
    out = bdir / "tankpro.prct"
    out.write_bytes(new_prct)
    print(f"[pack] {out}  ({len(sectors)} flash sector(s) change, base={fw_path.name})")
    return out, new_prct, sectors


def _open_uboot(wait_s: float = 20.0) -> otk_scsi.UsbUboot:
    drv = otk_scsi.find_uboot_drive()
    if not drv:
        print("[usb] WL83 UBOOT1.00 not found -- sending USB-MIDI recovery reboot...")
        try:
            otk_usb.send_recovery_reboot()
        except RuntimeError as exc:
            raise SystemExit(
                f"{exc}\nPut the pedal in UBOOT mode (hold HOME+SAVE or FS1+FS4 while powering on) and retry."
            )
        deadline = time.monotonic() + wait_s
        while time.monotonic() < deadline:
            drv = otk_scsi.find_uboot_drive()
            if drv:
                break
            time.sleep(0.25)
    if not drv:
        raise SystemExit("WL83 UBOOT1.00 USB drive not found. Run PowerShell as Administrator and retry.")
    print(f"[usb] Connected to {drv}")
    return otk_scsi.UsbUboot(drv)


def _stub_cmd(ub: otk_scsi.UsbUboot, addr: int, mode: int, unlock: int, arg: int, expected: int) -> int:
    ub.memw(CTRL_ADDR, struct.pack("<8I", addr, mode, 0, 0, 0, unlock, arg, 0))
    ub.jump(STUB_ADDR, 0)
    resp = ub.memr(CTRL_ADDR, 32)
    if len(resp) != 32:
        raise SystemExit(f"Short response from NOR stub at {addr:#08x}")
    _, _, status, jedec, verr, *_ = struct.unpack("<8I", resp)
    if status != expected:
        raise SystemExit(f"NOR stub failed at {addr:#08x}: status={status:#010x} (expected {expected:#010x}) verr={verr}")
    return jedec


def backup(out_dir: Path | None, wait_s: float) -> int:
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    dest = (out_dir or (SDK / "backups" / f"tank-pro-{stamp}")).resolve()
    if dest.exists():
        raise SystemExit(f"backup destination already exists: {dest}")
    dest.parent.mkdir(parents=True, exist_ok=True)

    stub = build_nor_stub()
    ub = _open_uboot(wait_s)
    try:
        ub.memw(STUB_ADDR, stub)
        jedec = _stub_cmd(ub, 0, 0, 0, 0, 0x600D0001)
        if jedec not in SUPPORTED_JEDEC:
            raise SystemExit(f"Unsupported SPI NOR JEDEC ID: {jedec:#08x}")
        print(f"[backup] {SUPPORTED_JEDEC[jedec]} ({jedec:#08x}); reading 8 MiB -> {dest}")

        digest = hashlib.sha256()
        with tempfile.TemporaryDirectory(prefix=".otk-backup-", dir=dest.parent) as tmp:
            staging = Path(tmp) / "backup"
            staging.mkdir()
            img_path = staging / "tank-pro-spi0-nor.bin"
            with img_path.open("wb") as stream:
                for addr in range(0, FULL_FLASH_SIZE, BACKUP_CHUNK):
                    _stub_cmd(ub, addr, 3, 0, BACKUP_CHUNK, 0x600D0003)
                    data = ub.memr(BUF_ADDR, BACKUP_CHUNK)
                    if len(data) != BACKUP_CHUNK:
                        raise SystemExit(f"Short flash read at {addr:#08x}")
                    stream.write(data)
                    digest.update(data)
                    done = addr + BACKUP_CHUNK
                    if done % (512 * 1024) == 0:
                        print(f"[backup] {done:,} / {FULL_FLASH_SIZE:,} B ({100 * done // FULL_FLASH_SIZE}%)")
            manifest = {
                "schema": 1,
                "type": "tank-pro-full-spi-nor",
                "created": datetime.now(timezone.utc).isoformat(),
                "jedec_id": f"{jedec:06X}",
                "chip": SUPPORTED_JEDEC[jedec],
                "files": [{
                    "name": "tank-pro-spi0-nor.bin",
                    "offset": 0,
                    "bytes": FULL_FLASH_SIZE,
                    "sha256": digest.hexdigest(),
                }],
            }
            (staging / "backup_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
            staging.rename(dest)
    finally:
        ub.close()

    print(f"[done] Full backup saved in {dest}")
    print(f"       Image:    {dest / 'tank-pro-spi0-nor.bin'}")
    print(f"       Manifest: {dest / 'backup_manifest.json'}")
    return 0


def _flash_prct_live(target: bytes, label: str, wait_s: float) -> int:
    """Safely flash a 0x13C000-byte PRCT image by verifying the boot region and writing only differing sectors."""
    if len(target) != PRCT_SIZE:
        raise SystemExit(f"PRCT image must be exactly 0x{PRCT_SIZE:X} bytes, got {len(target):#x}")
    stub = build_nor_stub()
    ub = _open_uboot(wait_s)
    try:
        ub.memw(STUB_ADDR, stub)
        jedec = _stub_cmd(ub, 0x005000, 0, 0, 0, 0x600D0001)
        if jedec not in SUPPORTED_JEDEC:
            raise SystemExit(f"SPI0 NOR probe failed: unsupported JEDEC {jedec:#08x}")
        print(f"[probe] {SUPPORTED_JEDEC[jedec]} ({jedec:#08x})")

        # Never overwrite a differing bootloader (0x000000..0x003FFF). Write config sector 0x4000 last.
        sectors: list[int] = []
        for sec in (*range(0, 0x4000, 0x1000), *range(0x5000, len(target), 0x1000), 0x4000):
            _stub_cmd(ub, sec, 3, 0, 4096, 0x600D0003)
            if ub.memr(BUF_ADDR, 4096) != target[sec : sec + 4096]:
                if sec < 0x4000:
                    raise SystemExit(
                        f"Refusing to flash: boot region sector {sec:#08x} does not match {label}. "
                        "Use the exact firmware backup/version for this unit."
                    )
                sectors.append(sec)

        print(f"[flash] {label}: {len(sectors)} differing writable sector(s)")
        for done, sec in enumerate(sectors, 1):
            ub.memw(BUF_ADDR, target[sec : sec + 4096])
            unlock = ALLOW_CONFIG_SECTOR_KEY if sec == 0x4000 else 0
            _stub_cmd(ub, sec, 1, unlock, 0, 0x600D0000)
            print(f"[write] 0x{sec:06x}..0x{sec + 0x1000:06x} -> VERIFIED OK ({done * 100 // len(sectors):3d}%)")

        print("[boot] Triggering warm-reset into flashed image...")
        ub.memw(CTRL_ADDR, struct.pack("<8I", 0, 4, 0, 0, 0, 0, 0, 0))
        try:
            ub.jump(STUB_ADDR, 0)
        except Exception:
            pass
        print(f"[done] Flashed {len(sectors)} sector(s) for {label}")
        return 0
    finally:
        ub.close()


def flash_file(path: Path, base_fw: Path | None, wait_s: float) -> int:
    path = path.resolve()
    if not path.is_file():
        raise SystemExit(f"file not found: {path}")
    raw = path.read_bytes()
    suffix = path.suffix.lower()

    if suffix == ".fwsc":
        print(f"[fwsc] Extracting and verifying PRCT from {path.name}...")
        prct_bytes = otk_fwsc.extract_prct_from_fwsc(raw)
        print(f"[fwsc] Validated AC792N flash.bin ({len(prct_bytes):,} B, sha256={hashlib.sha256(prct_bytes).hexdigest()[:16]}...)")
        return _flash_prct_live(prct_bytes, path.name, wait_s)

    if suffix == ".prct" or len(raw) == PRCT_SIZE:
        otk_fwsc.validate_prct(raw)
        return _flash_prct_live(raw, path.name, wait_s)

    if len(raw) == FULL_FLASH_SIZE:
        print(f"[flash-file] Full 8 MiB flash dump detected; flashing only PRCT region 0x000000..0x{PRCT_SIZE:06X}")
        otk_fwsc.validate_prct(raw[:PRCT_SIZE])
        return _flash_prct_live(raw[:PRCT_SIZE], path.name, wait_s)

    if suffix == ".bin" and 0 < len(raw) <= MAX_APP_BYTES:
        print(f"[flash-file] Packing bare app.bin ({len(raw):,} B) into tankpro.prct...")
        with tempfile.TemporaryDirectory(prefix="otk-pack-") as tmp:
            _, prct_bytes, _ = pack(raw, Path(tmp), base_fw)
            return _flash_prct_live(prct_bytes, path.name, wait_s)

    raise SystemExit(
        f"Unsupported image format/size: {path} ({len(raw):,} B). "
        "Expected .fwsc, .prct (0x13C000 B), full backup .bin (0x800000 B), or bare app.bin."
    )


def restore_stock(base_fw: Path | None, wait_s: float) -> int:
    fw_path = _find_base_fw(base_fw)
    if fw_path is None or not fw_path.is_file():
        raise SystemExit(
            "Stock firmware not found. Pass --base-fw <stock.fwsc|backup.bin|prct> or set OTK_BASE_FW."
        )
    prct = otk_fwsc.load_base_prct(fw_path.read_bytes())
    print(f"[restore] Restoring {fw_path.name} (verifies boot region, writes only differing sectors).")
    return _flash_prct_live(prct, fw_path.name, wait_s)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    dp = sub.add_parser("doctor", help="check toolchain and built-in tools")
    dp.add_argument("--base-fw", type=Path, help="path to your stock .fwsc, .prct, or full backup .bin")

    sub.add_parser("recover", help="send the USB-MIDI SysEx that reboots an OTK USB-MIDI app into the bootloader")

    rp = sub.add_parser("restore", help="safely restore stock firmware over USB (Admin)")
    rp.add_argument("--base-fw", type=Path, help="path to your stock .fwsc, .prct, or full backup .bin")
    rp.add_argument("--wait", type=float, default=20.0, help="seconds to wait for WL83 UBOOT1.00")

    bp = sub.add_parser("backup", help="dump full 8 MiB SPI0 NOR flash + SHA-256 manifest over USB (Admin)")
    bp.add_argument("--out", type=Path, help="output directory (default: SDK folder/backups/tank-pro-<timestamp>)")
    bp.add_argument("--wait", type=float, default=20.0, help="seconds to wait for WL83 UBOOT1.00")

    fp = sub.add_parser("flash-file", help="flash an original .fwsc, .prct, full backup .bin, or bare app.bin (Admin)")
    fp.add_argument("image", type=Path, help="path to .fwsc, .prct, or .bin")
    fp.add_argument("--base-fw", type=Path, help="stock base firmware (only needed when flashing a bare app.bin)")
    fp.add_argument("--wait", type=float, default=20.0, help="seconds to wait for WL83 UBOOT1.00")

    for name in ("build", "flash"):
        p = sub.add_parser(name)
        p.add_argument("project", type=Path, help="directory containing your .c files")
        p.add_argument("--out", type=Path, help="build directory (default: <project>/build)")
        p.add_argument("--base-fw", type=Path, help="path to your stock .fwsc, .prct, or full backup .bin")
        p.add_argument("-O", dest="opt", default="-Os", help="optimization level (default -Os)")
        if name == "flash":
            p.add_argument("--wait", type=float, default=20.0, help="seconds to wait for WL83 UBOOT1.00")

    args = ap.parse_args()

    if args.cmd == "recover":
        otk_usb.send_recovery_reboot()
        return 0
    if args.cmd == "doctor":
        return doctor(args.base_fw)
    if args.cmd == "backup":
        return backup(args.out, args.wait)
    if args.cmd == "flash-file":
        return flash_file(args.image, args.base_fw, args.wait)
    if args.cmd == "restore":
        return restore_stock(args.base_fw, args.wait)

    app, bdir = build(args.project, args.out, args.opt)
    _, prct_bytes, _ = pack(app, bdir, args.base_fw)
    if args.cmd == "flash":
        return _flash_prct_live(prct_bytes, Path(args.project).name, args.wait)
    print("[done] built and packed; run `otk.py flash <project>` to write it to the pedal")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
