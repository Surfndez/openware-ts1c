#!/usr/bin/env python3
"""Talk to the TS1C station over USB: its resident loader and application.

  ts1c.py info                       what the station reports
  ts1c.py read ADDR LEN [-o FILE]    read memory (hex dump, or a file)
  ts1c.py reset [--loader]           reset; --loader stays in the loader
  ts1c.py flash FILE.hex             flash the application, restart it, check it runs

The vendor protocol is described in fw/common/ts1c.h. The station may run the
loader or the application; `flash` switches to the loader by itself and, when
the application hangs, grabs the loader in the window after the watchdog reset.
"""

import argparse
import struct
import sys
import time
from pathlib import Path

import usb.core
import usb.util

VID = 0x1209
PID = 0x0001

REQ_INFO = 0x00
REQ_READ = 0x01
REQ_ERASE = 0x02
REQ_WRITE = 0x03
REQ_RESET = 0x06
BMREQ_VENDOR_IN = 0xC0
BMREQ_VENDOR_OUT = 0x40
CHUNK = 64

MODE_LOADER = 1
MODE_APP = 2
MODE_NAMES = {MODE_LOADER: "loader", MODE_APP: "app"}
RESET_FLAGS = {0: "software", 1: "power-on", 2: "watchdog", 3: "reset pin", 5: "wake from shutdown"}

APP_BASE = 0x6000
IMAGE_ID_ADDR = APP_BASE + 0x1C
WRITE_END = 0x3F000
PAGE = 0x200

WAIT_S = 10.0


def find_device():
    return usb.core.find(idVendor=VID, idProduct=PID)


def get_info(dev):
    raw = bytes(dev.ctrl_transfer(BMREQ_VENDOR_IN, REQ_INFO, 0, 0, 16))
    magic, mode, protocol, reset_flag, _, app_base, image_id = struct.unpack("<4sBBBBII", raw)
    if magic != b"TS1C":
        raise usb.core.USBError(f"unexpected INFO reply {raw.hex()}")
    return {"mode": mode, "protocol": protocol, "reset_flag": reset_flag,
            "app_base": app_base, "image_id": image_id}


def read_memory(dev, start, size, progress=None):
    """Read size bytes from the given address in 64-byte control transfers."""
    data = bytearray()
    while len(data) < size:
        address = start + len(data)
        length = min(CHUNK, size - len(data))
        chunk = dev.ctrl_transfer(BMREQ_VENDOR_IN, REQ_READ, address & 0xFFFF, address >> 16, length)
        if len(chunk) != length:
            sys.exit(f"short read at 0x{address:05X}: got {len(chunk)} of {length} bytes")
        data += chunk
        if progress:
            progress(len(data), size)
    return bytes(data)


def erase_page(dev, address):
    dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_ERASE, address & 0xFFFF, address >> 16, None)


def write_memory(dev, address, data):
    dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_WRITE, address & 0xFFFF, address >> 16, data)


def send_reset(dev, to_loader):
    # The device resets right after the status stage; an error here is checked by waiting for it to come back.
    try:
        dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_RESET, 1 if to_loader else 0, 0, None)
    except usb.core.USBError:
        pass


def describe(info):
    flag = RESET_FLAGS.get(info["reset_flag"], f"flag {info['reset_flag']}")
    return (f"{MODE_NAMES.get(info['mode'], info['mode'])}, protocol {info['protocol']}, "
            f"app base 0x{info['app_base']:X}, image id {info['image_id']}, last reset: {flag}")


# ---- Waiting for the device -------------------------------------------------------

def wait_for(mode, timeout):
    """Return (device, info) once the station reports the given mode; None on timeout."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        dev = find_device()
        if dev is not None:
            try:
                info = get_info(dev)
                if info["mode"] == mode:
                    return dev, info
            except usb.core.USBError:
                pass                    # enumerating or resetting: try again
            usb.util.dispose_resources(dev)
        time.sleep(0.1)
    return None


def acquire_loader():
    """Get the station into the loader whatever it runs now, or has run before the next watchdog reset."""
    deadline = time.monotonic() + WAIT_S
    reset_sent = False
    waiting_said = False
    while time.monotonic() < deadline:
        dev = find_device()
        if dev is not None:
            try:
                info = get_info(dev)
                if info["mode"] == MODE_LOADER:
                    return dev
                if not reset_sent:
                    print("app is running: resetting into the loader")
                    send_reset(dev, to_loader=True)
                    reset_sent = True
                    deadline = time.monotonic() + WAIT_S
            except usb.core.USBError:
                pass
            usb.util.dispose_resources(dev)
        elif not waiting_said:
            print("no device: waiting for it to appear")
            waiting_said = True
        time.sleep(0.1)
    sys.exit(f"the loader did not appear within {WAIT_S:.0f} s")


# ---- Intel HEX --------------------------------------------------------------------

def parse_hex(path):
    """Return {address: byte} from an Intel HEX file (data, end, linear address and start records)."""
    memory = {}
    base = 0
    with open(path) as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            try:
                raw = bytes.fromhex(line[1:]) if line[0] == ":" else b""
            except ValueError:
                raw = b""
            if len(raw) < 5 or sum(raw) & 0xFF:
                sys.exit(f"{path}:{number}: bad record")
            length, address, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
            data = raw[4:4 + length]
            if rtype == 0x00:
                for i, byte in enumerate(data):
                    memory[base + address + i] = byte
            elif rtype == 0x04:
                base = int.from_bytes(data, "big") << 16
            elif rtype == 0x01:
                break
            elif rtype not in (0x03, 0x05):
                sys.exit(f"{path}:{number}: unsupported record type {rtype:02X}")
    return memory


def image_pages(memory):
    """Split the image into {page address: 512 bytes}, unused bytes 0xFF."""
    pages = {}
    for address, byte in memory.items():
        page = address & ~(PAGE - 1)
        pages.setdefault(page, bytearray(b"\xFF" * PAGE))[address - page] = byte
    return {page: bytes(data) for page, data in pages.items()}


# ---- Commands ---------------------------------------------------------------------

def write_page(dev, page, data):
    """Program one page (erased already); 64-byte chunks that stay 0xFF are skipped."""
    for offset in range(0, PAGE, CHUNK):
        chunk = data[offset:offset + CHUNK]
        if chunk != b"\xFF" * CHUNK:
            write_memory(dev, page + offset, chunk)


def verify_page(dev, page, data):
    if read_memory(dev, page, PAGE) != data:
        sys.exit(f"verify failed at page 0x{page:05X}")


def cmd_flash(args):
    memory = parse_hex(args.file)
    if not memory:
        sys.exit("no data in the hex file")
    low, high = min(memory), max(memory) + 1
    if low < APP_BASE or high > WRITE_END:
        sys.exit(f"image 0x{low:X}-0x{high:X} is outside the writable range 0x{APP_BASE:X}-0x{WRITE_END:X}")
    if not all(IMAGE_ID_ADDR + i in memory for i in range(4)):
        sys.exit(f"the image has no id word at 0x{IMAGE_ID_ADDR:X}")
    image_id = struct.unpack("<I", bytes(memory[IMAGE_ID_ADDR + i] for i in range(4)))[0]
    pages = image_pages(memory)
    print(f"image: 0x{low:X}-0x{high:X}, {len(pages)} pages, id {image_id}")

    dev = acquire_loader()
    print(f"loader: {describe(get_info(dev))}")

    # Erasing every page, the first one included, invalidates the old image: the loader stays put until
    # the first 64 bytes at APP_BASE (initial SP and reset vector) are written, last of all.
    for page in sorted(pages):
        erase_page(dev, page)
    print(f"erased {len(pages)} pages")
    rest = [page for page in sorted(pages) if page != APP_BASE]
    for page in rest:
        write_page(dev, page, pages[page])
    print(f"written {len(rest)} pages")
    for page in rest:
        verify_page(dev, page, pages[page])
    print(f"verified {len(rest)} pages")
    first = pages[APP_BASE]
    write_page(dev, APP_BASE, b"\xFF" * CHUNK + first[CHUNK:])
    if read_memory(dev, APP_BASE + CHUNK, PAGE - CHUNK) != first[CHUNK:]:
        sys.exit(f"verify failed at page 0x{APP_BASE:05X}")
    print("commit: initial SP and reset vector")
    write_memory(dev, APP_BASE, first[:CHUNK])
    verify_page(dev, APP_BASE, first)

    send_reset(dev, to_loader=False)
    usb.util.dispose_resources(dev)
    print("reset, waiting for the app")
    found = wait_for(MODE_APP, WAIT_S)
    if found is None:
        sys.exit("the app did not appear: the station is still in the loader or hung")
    info = found[1]
    if info["image_id"] != image_id:
        sys.exit(f"the app reports image id {info['image_id']}, expected {image_id}")
    print(f"ok: {describe(info)}")


def cmd_info(_args):
    dev = find_device()
    if dev is None:
        sys.exit(f"station {VID:04x}:{PID:04x} not found")
    print(describe(get_info(dev)))


def cmd_read(args):
    dev = find_device()
    if dev is None:
        sys.exit(f"station {VID:04x}:{PID:04x} not found")
    data = read_memory(dev, args.addr, args.len)
    if args.output:
        Path(args.output).write_bytes(data)
        print(f"{len(data)} bytes from 0x{args.addr:X} written to {args.output}")
        return
    for offset in range(0, len(data), 16):
        row = data[offset:offset + 16]
        text = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
        print(f"{args.addr + offset:08X}  {row.hex(' '):<47}  {text}")


def cmd_reset(args):
    dev = find_device()
    if dev is None:
        sys.exit(f"station {VID:04x}:{PID:04x} not found")
    send_reset(dev, to_loader=args.loader)
    usb.util.dispose_resources(dev)
    mode = MODE_LOADER if args.loader else MODE_APP
    found = wait_for(mode, WAIT_S)
    if found is None:
        sys.exit(f"the {MODE_NAMES[mode]} did not appear within {WAIT_S:.0f} s")
    print(describe(found[1]))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("info").set_defaults(func=cmd_info)
    read = sub.add_parser("read")
    read.add_argument("addr", type=lambda s: int(s, 0))
    read.add_argument("len", type=lambda s: int(s, 0))
    read.add_argument("-o", "--output")
    read.set_defaults(func=cmd_read)
    reset = sub.add_parser("reset")
    reset.add_argument("--loader", action="store_true", help="stay in the loader")
    reset.set_defaults(func=cmd_reset)
    flash = sub.add_parser("flash")
    flash.add_argument("file")
    flash.set_defaults(func=cmd_flash)
    args = parser.parse_args()
    try:
        args.func(args)
    except usb.core.USBError as error:
        sys.exit(f"USB error: {error}")


if __name__ == "__main__":
    main()
