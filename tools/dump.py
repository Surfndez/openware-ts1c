#!/usr/bin/env python3
"""Dump the TS1C station flash over USB through the loader or the application.

Both answer the vendor request 0xC0/0x01 (READ, fw/common/ts1c.h) with memory
contents. Runs next to the station: `make dump` copies it there and fetches the files.

Writes into vendor/miniware/dump/:
  flash_00000_3ffff.bin     CodeFlash, DataFlash and the WCH ROM bootloader, 0x00000-0x3FFFF
  boot_00000_03fff.bin      the Miniware bootloader, 0x0000-0x3FFF (a slice of the file above)
  infoflash_40000_403ff.bin InfoFlash, 0x40000-0x403FF
"""

import struct
import sys
from pathlib import Path

import ts1c

FLASH_START, FLASH_SIZE = 0x00000, 0x40000
BOOT_SIZE = 0x4000
INFO_START, INFO_SIZE = 0x40000, 0x400
CONFIG_ADDR = 0x40010

OUT_DIR = Path(__file__).resolve().parent.parent / "vendor" / "miniware" / "dump"


def read_memory(dev, start, size, label):
    """Read size bytes from the given address, printing progress every 16 KB."""
    def progress(done, total):
        if done % 0x4000 == 0 or done == total:
            print(f"  {label}: {done:#08x} / {total:#08x}", flush=True)
    return ts1c.read_memory(dev, start, size, progress)


def describe_config(word):
    """Decode the user configuration word of the CH579 InfoFlash (datasheet table 2-3)."""
    valid_sig = word >> 28
    flags = [
        ("CFG_RESET_EN", 3, "RST# pin enabled"),
        ("CFG_DEBUG_EN", 4, "two-wire debug interface enabled"),
        ("CFG_BOOT_EN", 6, "system BootLoader enabled"),
        ("CFG_ROM_READ", 7, "programmer may read FlashROM"),
    ]
    print(f"config word at 0x{CONFIG_ADDR:05X}: 0x{word:08X}")
    for name, bit, meaning in flags:
        print(f"  {name:13} bit {bit} = {(word >> bit) & 1}  ({meaning} when 1)")
    verdict = "valid" if valid_sig == 0b0101 else "INVALID, expected 0b0101"
    print(f"  VALID_SIG     bits 31:28 = {valid_sig:#06b}  ({verdict})")


def main():
    dev = ts1c.find_device()
    if dev is None:
        sys.exit(f"station {ts1c.VID:04x}:{ts1c.PID:04x} not found")

    OUT_DIR.mkdir(parents=True, exist_ok=True)

    # The bootloader is the point of the dump: save it before reading anything else.
    print("reading the Miniware bootloader")
    boot = read_memory(dev, FLASH_START, BOOT_SIZE, "boot")
    (OUT_DIR / "boot_00000_03fff.bin").write_bytes(boot)

    print("reading InfoFlash")
    info = read_memory(dev, INFO_START, INFO_SIZE, "infoflash")
    (OUT_DIR / "infoflash_40000_403ff.bin").write_bytes(info)
    describe_config(struct.unpack_from("<I", info, CONFIG_ADDR - INFO_START)[0])

    print("reading flash")
    rest = read_memory(dev, FLASH_START + BOOT_SIZE, FLASH_SIZE - BOOT_SIZE, "flash")
    (OUT_DIR / "flash_00000_3ffff.bin").write_bytes(boot + rest)
    print(f"written to {OUT_DIR}")


if __name__ == "__main__":
    main()
