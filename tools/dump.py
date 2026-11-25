#!/usr/bin/env python3
"""Dump the TS1C station flash through the probe firmware (fw/probe).

The probe answers the vendor request 0xC0/0x01 with memory contents: the
address is (wIndex << 16) | wValue, the length is wLength (at most 64 bytes).

Writes into vendor/miniware/dump/:
  flash_00000_3ffff.bin     CodeFlash, DataFlash and the WCH ROM bootloader, 0x00000-0x3FFFF
  boot_00000_03fff.bin      the Miniware bootloader, 0x0000-0x3FFF (a slice of the file above)
  infoflash_40000_403ff.bin InfoFlash, 0x40000-0x403FF
"""

import struct
import sys
from pathlib import Path

import usb.core

VID = 0x1209
PID = 0x0001
REQ_READ_MEMORY = 0x01
BMREQ_VENDOR_IN = 0xC0
CHUNK = 64

FLASH_START, FLASH_SIZE = 0x00000, 0x40000
BOOT_SIZE = 0x4000
INFO_START, INFO_SIZE = 0x40000, 0x400
CONFIG_ADDR = 0x40010

OUT_DIR = Path(__file__).resolve().parent.parent / "vendor" / "miniware" / "dump"


def read_memory(dev, start, size, label):
    """Read size bytes from the given address in 64-byte control transfers."""
    data = bytearray()
    while len(data) < size:
        address = start + len(data)
        length = min(CHUNK, size - len(data))
        chunk = dev.ctrl_transfer(BMREQ_VENDOR_IN, REQ_READ_MEMORY,
                                  address & 0xFFFF, address >> 16, length)
        if len(chunk) != length:
            sys.exit(f"short read at 0x{address:05X}: got {len(chunk)} of {length} bytes")
        data += chunk
        if len(data) % 0x4000 == 0 or len(data) == size:
            print(f"  {label}: {len(data):#08x} / {size:#08x}", flush=True)
    return bytes(data)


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
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        sys.exit(f"probe {VID:04x}:{PID:04x} not found: is the station running the probe image?")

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
