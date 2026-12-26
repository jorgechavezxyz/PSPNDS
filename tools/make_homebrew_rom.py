#!/usr/bin/env python3
import os
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build" / "homebrew"
OUT = ROOT / "testdata" / "homebrew_pattern.nds"
DEVKITARM = Path("/opt/devkitpro/devkitARM/bin")


def run(cmd):
    subprocess.check_call(cmd)


def compile_cpu(cpu, srcs, out_elf, out_bin, ld_addr):
    objs = []
    for src in srcs:
        obj = BUILD / (Path(src).stem + f".{cpu}.o")
        if src.endswith(".s"):
            run([
                str(DEVKITARM / "arm-none-eabi-gcc"),
                f"-mcpu={cpu}", "-marm", "-c", str(ROOT / src), "-o", str(obj),
            ])
        else:
            run([
                str(DEVKITARM / "arm-none-eabi-gcc"),
                f"-mcpu={cpu}", "-marm", "-O2", "-ffreestanding", "-fno-builtin",
                "-c", str(ROOT / src), "-o", str(obj),
            ])
        objs.append(str(obj))
    run([
        str(DEVKITARM / "arm-none-eabi-gcc"),
        f"-mcpu={cpu}", "-nostdlib", f"-Wl,-Ttext,{ld_addr}", "-Wl,-e,_start",
        "-o", str(out_elf), *objs,
    ])
    run([
        str(DEVKITARM / "arm-none-eabi-objcopy"),
        "-O", "binary", str(out_elf), str(out_bin),
    ])
    nm = subprocess.check_output([
        str(DEVKITARM / "arm-none-eabi-nm"), str(out_elf),
    ], text=True)
    entry = int(ld_addr, 16)
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[2] == "_start":
            entry = int(parts[0], 16)
            break
    return entry


def nintendo_logo():
    # Minimal placeholder; DeSmuME does not require a matching logo for direct boot.
    return bytes(156)


def main():
    BUILD.mkdir(parents=True, exist_ok=True)
    OUT.parent.mkdir(parents=True, exist_ok=True)

    arm9_bin = BUILD / "arm9.bin"
    arm7_bin = BUILD / "arm7.bin"
    arm9_entry = compile_cpu("arm946e-s", ["tools/homebrew/start.s", "tools/homebrew/arm9.c"], BUILD / "arm9.elf", arm9_bin, "0x02000000")
    arm7_entry = compile_cpu("arm7tdmi", ["tools/homebrew/start.s", "tools/homebrew/arm7.c"], BUILD / "arm7.elf", arm7_bin, "0x037F8000")

    arm9 = arm9_bin.read_bytes()
    arm7 = arm7_bin.read_bytes()
    header_size = 0x200
    arm9_off = header_size
    arm7_off = header_size + ((len(arm9) + 0x1FF) & ~0x1FF)
    total = arm7_off + len(arm7)

    header = bytearray(header_size)
    header[0:12] = b"PSPNDS HOME"
    header[0x0C:0x10] = b"PNDS"
    header[0x10:0x12] = b"01"
    header[0x12] = 0
    struct.pack_into("<I", header, 0x20, arm9_off)
    struct.pack_into("<I", header, 0x24, arm9_entry)
    struct.pack_into("<I", header, 0x28, 0x02000000)
    struct.pack_into("<I", header, 0x2C, len(arm9))
    struct.pack_into("<I", header, 0x30, arm7_off)
    struct.pack_into("<I", header, 0x34, arm7_entry)
    struct.pack_into("<I", header, 0x38, 0x037F8000)
    struct.pack_into("<I", header, 0x3C, len(arm7))
    struct.pack_into("<I", header, 0x80, total)
    header[0xC0:0xC0 + 156] = nintendo_logo()

    rom = bytearray(total)
    rom[0:header_size] = header
    rom[arm9_off:arm9_off + len(arm9)] = arm9
    rom[arm7_off:arm7_off + len(arm7)] = arm7
    OUT.write_bytes(rom)
    print(f"wrote {OUT} ({len(rom)} bytes)")


if __name__ == "__main__":
    main()
