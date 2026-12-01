#!/usr/bin/env python3
"""Talk to the TS1C station or iron over USB: its resident loader and application.

  ts1c.py [--board {station,iron}] COMMAND   the board defaults to the station

  ts1c.py info                       what the board reports, for the app also its version string
  ts1c.py read ADDR LEN [-o FILE]    read memory (hex dump, or a file)
  ts1c.py reset [--loader]           reset; --loader stays in the loader
  ts1c.py screen ADDR OUT.png        station app: read the 1024-byte display framebuffer at ADDR (oled_fb) into a 128x64 PNG
  ts1c.py heat {off,rtip,otg,pulse}  iron app: heating off, tip resistance, SC8815 reverse 12 V, one 100 ms heater pulse (in otg only)
  ts1c.py heat reg TEMP              iron app: hold the tip at TEMP deg C (1..400) from the reverse 12 V; heat off stops it
  ts1c.py input KEY                  station app: feed the user interface a control, KEY enc+N or enc-N (N encoder steps), a or b (a short press),
                                     a-holdN or b-holdN (held down N ms);
                                     dock-out, dock-in or dock-auto forces the dock sensor out, in, or back to the real one;
                                     iron app: button-down holds the handle's button, button-up gives it back to its pin,
                                     tap or tapN is one or N short presses (TAP_S down, TAP_S up)
  ts1c.py flash FILE.hex             flash the application, restart it, check it runs
  ts1c.py log [-f]                   print the application log; -f keeps following it
  ts1c.py fault [--clear]            print the recorded fault; --clear forgets it

The vendor protocol is described in fw/common/ts1c.h. The board may run the
loader or the application; `flash` switches to the loader by itself and, when
the application hangs, grabs the loader in the window after the watchdog reset.
"""

import argparse
import codecs
import struct
import sys
import time
import zlib
from pathlib import Path

import usb.core
import usb.util

VID = 0x1209
PIDS = {"station": 0x0001, "iron": 0x0002}     # USB_PID in fw/common/ts1c.h
board = "station"                                 # set by --board

REQ_INFO = 0x00
REQ_READ = 0x01
REQ_ERASE = 0x02
REQ_WRITE = 0x03
REQ_POKE = 0x04
REQ_RESET = 0x06
REQ_HEAT = 0x07
HEAT_MODES = {"off": 0, "rtip": 1, "otg": 2, "pulse": 3, "reg": 4}
HEAT_REG_MAX = 400
REQ_INPUT = 0x08
INPUT_KEYS = {"a": 1, "b": 2}
INPUT_ENC = 0
INPUT_DOCK = 3
INPUT_DOCK_KEYS = {"dock-out": 0, "dock-in": 1, "dock-auto": 2}
INPUT_BUTTON = 4
INPUT_BUTTON_KEYS = {"button-up": 0, "button-down": 1}
TAP_S = 0.1     # a tap: down this long, and up this long before the next one (a series needs gaps under 200 ms)
BMREQ_VENDOR_IN = 0xC0
BMREQ_VENDOR_OUT = 0x40
CHUNK = 64

MODE_LOADER = 1
MODE_APP = 2
MODE_NAMES = {MODE_LOADER: "loader", MODE_APP: "app"}
RESET_FLAGS = {0: "software", 1: "power-on", 2: "watchdog", 3: "reset pin", 5: "wake from shutdown"}

OLED_WIDTH = 128
OLED_HEIGHT = 64
OLED_FB_SIZE = OLED_WIDTH * OLED_HEIGHT // 8       # oled_fb in fw/app/oled.h

APP_BASE = 0x6000
IMAGE_ID_ADDR = APP_BASE + 0x1C
VERSION_PTR_ADDR = APP_BASE + 0x20            # reserved vector slot 8: the address of the version string
WRITE_END = 0x3F000
PAGE = 0x200

WAIT_S = 10.0

# struct noinit in fw/common/ts1c.h
NOINIT_BASE = 0x20007000
FAULT_ADDR = NOINIT_BASE + 0x04
FAULT_FORMAT = "<12I"                       # magic, image_id, ipsr, sp, r0-r3, r12, lr, pc, xpsr
FAULT_FIELDS = ("magic", "image_id", "ipsr", "sp", "r0", "r1", "r2", "r3", "r12", "lr", "pc", "xpsr")
FAULT_MAGIC = 0x464C5421
LOG_ADDR = NOINIT_BASE + 0x34               # magic, head, then the buffer
LOG_BUF_ADDR = LOG_ADDR + 8
LOG_SIZE = 1024
LOG_MAGIC = 0x4C4F4731
EXCEPTION_NAMES = {2: "NMI", 3: "HardFault"}
LOG_POLL_S = 0.2
# After a watchdog reset any vendor request within the loader's 2 s window keeps the board in the loader.
WDT_WINDOW_S = 2.5
APP_PRODUCT = "ts1c app"                    # product string of the application, fw/common/usb.c


def find_device():
    return usb.core.find(idVendor=VID, idProduct=PIDS[board])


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


def poke_word(dev, address, value):
    dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_POKE, address & 0xFFFF, address >> 16, struct.pack("<I", value))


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
    """Return (device, info) once the board reports the given mode; None on timeout."""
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
    """Get the board into the loader whatever it runs now, or has run before the next watchdog reset."""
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
        sys.exit("the app did not appear: the board is still in the loader or hung")
    info = found[1]
    if info["image_id"] != image_id:
        sys.exit(f"the app reports image id {info['image_id']}, expected {image_id}")
    print(f"ok: {describe(info)}")


def not_found_message():
    return f"{board} {VID:04x}:{PIDS[board]:04x} not found"


def require_device():
    dev = find_device()
    if dev is None:
        sys.exit(not_found_message())
    return dev


def read_version(dev):
    """The version string of the app, read through the pointer at VERSION_PTR_ADDR."""
    pointer = struct.unpack("<I", read_memory(dev, VERSION_PTR_ADDR, 4))[0]
    if not APP_BASE <= pointer < WRITE_END:
        return "none"                       # an app built before the version string: slot 8 holds a handler
    text = bytearray()
    while len(text) < 64:
        chunk = read_memory(dev, pointer + len(text), 16)
        end = chunk.find(b"\0")
        text += chunk if end < 0 else chunk[:end]
        if end >= 0:
            break
    if not text or any(c < 0x20 or c > 0x7E for c in text):
        return "none"
    return text.decode("ascii")


def cmd_info(_args):
    dev = require_device()
    info = get_info(dev)
    print(describe(info))
    if info["mode"] == MODE_APP:
        print(f"version {read_version(dev)}")


def cmd_read(args):
    dev = require_device()
    data = read_memory(dev, args.addr, args.len)
    if args.output:
        Path(args.output).write_bytes(data)
        print(f"{len(data)} bytes from 0x{args.addr:X} written to {args.output}")
        return
    for offset in range(0, len(data), 16):
        row = data[offset:offset + 16]
        text = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
        print(f"{args.addr + offset:08X}  {row.hex(' '):<47}  {text}")


def framebuffer_png(fb):
    """A 128x64 1-bit grayscale PNG of the SSD1306 framebuffer: 8 pages of 128 bytes, a byte is 8 pixels of a column, top one in bit 0."""
    rows = bytearray()
    for y in range(OLED_HEIGHT):
        row = [(fb[(y >> 3) * OLED_WIDTH + x] >> (y & 7)) & 1 for x in range(OLED_WIDTH)]
        rows.append(0)                              # filter type: none
        for x in range(0, OLED_WIDTH, 8):
            rows.append(int("".join(map(str, row[x:x + 8])), 2))    # lit pixel = 1 = white

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", OLED_WIDTH, OLED_HEIGHT, 1, 0, 0, 0, 0)    # 1 bit, grayscale, no interlace
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows)))
            + chunk(b"IEND", b""))


def cmd_screen(args):
    Path(args.output).write_bytes(framebuffer_png(read_memory(require_device(), args.addr, OLED_FB_SIZE)))
    print(f"display framebuffer from 0x{args.addr:X} written to {args.output}")


def cmd_heat(args):
    if args.mode == "reg":
        if args.temp is None or not 1 <= args.temp <= HEAT_REG_MAX:
            sys.exit(f"heat reg needs TEMP, 1..{HEAT_REG_MAX} deg C")
    elif args.temp is not None:
        sys.exit(f"heat {args.mode} takes no TEMP")
    dev = require_device()
    dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_HEAT, HEAT_MODES[args.mode], args.temp or 0, None)
    print(f"heat: {args.mode}" + (f" {args.temp} C" if args.mode == "reg" else ""))


def cmd_input(args):
    steps = None
    taps = None
    hold_ms = None
    if args.key.startswith("enc"):
        try:
            steps = int(args.key[3:])
        except ValueError:
            pass
        if steps is None or args.key[3:4] not in ("+", "-") or not -32768 <= steps <= 32767:
            sys.exit("input enc needs a signed step count: enc+N or enc-N")
    elif args.key.startswith("tap"):
        taps = 1 if args.key == "tap" else int(args.key[3:]) if args.key[3:].isdigit() else 0
        if taps < 1:
            sys.exit("input tap needs a count of 1 or more: tap or tapN")
    elif args.key[:6] in ("a-hold", "b-hold"):
        hold_ms = int(args.key[6:]) if args.key[6:].isdigit() else 0
        if not 1 <= hold_ms <= 65535:
            sys.exit("input a-hold and b-hold need a time of 1..65535 ms: a-holdN or b-holdN")
    elif args.key not in INPUT_KEYS and args.key not in INPUT_DOCK_KEYS and args.key not in INPUT_BUTTON_KEYS:
        sys.exit("input KEY is enc+N, enc-N, a, b, a-holdN, b-holdN, dock-out, dock-in, dock-auto (station), "
                 "button-down, button-up, tap or tapN (iron)")
    dev = require_device()
    if args.key in INPUT_DOCK_KEYS:
        dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_INPUT, INPUT_DOCK, INPUT_DOCK_KEYS[args.key], None)
    elif args.key in INPUT_BUTTON_KEYS:
        dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_INPUT, INPUT_BUTTON, INPUT_BUTTON_KEYS[args.key], None)
    elif taps is not None:
        # one process: separate runs are a second apart, and a series of presses needs gaps under 200 ms
        for i in range(taps):
            if i:
                time.sleep(TAP_S)
            dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_INPUT, INPUT_BUTTON, INPUT_BUTTON_KEYS["button-down"], None)
            time.sleep(TAP_S)
            dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_INPUT, INPUT_BUTTON, INPUT_BUTTON_KEYS["button-up"], None)
    elif hold_ms is not None:
        dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_INPUT, INPUT_KEYS[args.key[0]], hold_ms, None)
    elif steps is None:
        dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_INPUT, INPUT_KEYS[args.key], 0, None)
    else:
        dev.ctrl_transfer(BMREQ_VENDOR_OUT, REQ_INPUT, INPUT_ENC, steps & 0xFFFF, None)
    print(f"input: {args.key}")


def cmd_reset(args):
    dev = require_device()
    send_reset(dev, to_loader=args.loader)
    usb.util.dispose_resources(dev)
    mode = MODE_LOADER if args.loader else MODE_APP
    found = wait_for(mode, WAIT_S)
    if found is None:
        sys.exit(f"the {MODE_NAMES[mode]} did not appear within {WAIT_S:.0f} s")
    print(describe(found[1]))


def read_log_head(dev):
    """Total bytes written to the log ring, None while the application has not set it up since power-on."""
    magic, head = struct.unpack("<II", read_memory(dev, LOG_ADDR, 8))
    return head if magic == LOG_MAGIC else None


def read_log_bytes(dev, start, end):
    """The log bytes numbered [start, end) since the ring was emptied; end - start <= LOG_SIZE."""
    data = b""
    while start != end:
        offset = start % LOG_SIZE
        length = min(end - start, LOG_SIZE - offset)
        data += read_memory(dev, LOG_BUF_ADDR + offset, length)
        start += length
    return data


def cmd_log(args):
    decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")

    def show(data):
        sys.stdout.write(decoder.decode(data))
        sys.stdout.flush()

    if not args.follow:
        dev = require_device()
        head = read_log_head(dev)
        if head is None:
            sys.exit("no log in the board RAM: the application has not started since power-on")
        show(read_log_bytes(dev, max(head - LOG_SIZE, 0), head))
        return
    # The board may be hung or resetting right now: every read, the first one too, is in the retry loop.
    # The product string is a standard request and does not count as one for the loader's window, so the
    # application is read at once and the loader only once it has been on the bus for WDT_WINDOW_S.
    dev, dev_key, since = None, None, 0.0
    seen = None                             # None: nothing shown yet, start with the last LOG_SIZE bytes
    try:
        while True:
            try:
                found = find_device()
                key = None if found is None else (found.bus, found.address)
                if key != dev_key:          # appeared, vanished or enumerated anew after a reset
                    if dev is not None:
                        usb.util.dispose_resources(dev)
                    dev, dev_key, since = found, key, time.monotonic()
                if dev is not None and (dev.product == APP_PRODUCT
                                        or time.monotonic() - since >= WDT_WINDOW_S):
                    head = read_log_head(dev)
                    if head is not None:
                        if seen is None or head < seen:     # first read, or a power cycle emptied the ring
                            seen = 0
                        seen = max(seen, head - LOG_SIZE)
                        show(read_log_bytes(dev, seen, head))
                        seen = head
            # Hung or resetting: start over when it is on the bus again. pyusb turns a failed request for
            # the product string into ValueError (no langid), not USBError.
            except (usb.core.USBError, ValueError):
                if dev is not None:
                    usb.util.dispose_resources(dev)
                dev, dev_key = None, None
            time.sleep(LOG_POLL_S)
    except KeyboardInterrupt:
        pass


def cmd_fault(args):
    dev = require_device()
    raw = read_memory(dev, FAULT_ADDR, struct.calcsize(FAULT_FORMAT))
    record = dict(zip(FAULT_FIELDS, struct.unpack(FAULT_FORMAT, raw)))
    if record["magic"] != FAULT_MAGIC:
        print("no fault recorded")
        return
    name = EXCEPTION_NAMES.get(record["ipsr"], f"exception {record['ipsr']}")
    flashed = struct.unpack("<I", read_memory(dev, IMAGE_ID_ADDR, 4))[0]
    age = "the image in flash now" if record["image_id"] == flashed else f"not the image in flash now ({flashed})"
    print(f"fault: {name} in image {record['image_id']}, {age}")
    for field in FAULT_FIELDS[3:]:
        print(f"  {field:<4} 0x{record[field]:08X}")
    if args.clear:
        poke_word(dev, FAULT_ADDR, 0)
        print("cleared")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--board", choices=sorted(PIDS), default="station", help="which board to talk to (default station)")
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("info").set_defaults(func=cmd_info)
    read = sub.add_parser("read")
    read.add_argument("addr", type=lambda s: int(s, 0))
    read.add_argument("len", type=lambda s: int(s, 0))
    read.add_argument("-o", "--output")
    read.set_defaults(func=cmd_read)
    screen = sub.add_parser("screen")
    screen.add_argument("addr", type=lambda s: int(s, 0))
    screen.add_argument("output")
    screen.set_defaults(func=cmd_screen)
    reset = sub.add_parser("reset")
    reset.add_argument("--loader", action="store_true", help="stay in the loader")
    reset.set_defaults(func=cmd_reset)
    heat = sub.add_parser("heat")
    heat.add_argument("mode", choices=sorted(HEAT_MODES, key=HEAT_MODES.get))
    heat.add_argument("temp", nargs="?", type=int, help="setpoint in deg C, for reg only")
    heat.set_defaults(func=cmd_heat)
    inp = sub.add_parser("input")
    inp.add_argument("key", help="station: enc+N, enc-N, a, b, a-holdN, b-holdN, dock-out, dock-in or dock-auto; "
                                 "iron: button-down, button-up, tap or tapN")
    inp.set_defaults(func=cmd_input)
    flash = sub.add_parser("flash")
    flash.add_argument("file")
    flash.set_defaults(func=cmd_flash)
    log = sub.add_parser("log")
    log.add_argument("-f", "--follow", action="store_true", help="keep polling for new text")
    log.set_defaults(func=cmd_log)
    fault = sub.add_parser("fault")
    fault.add_argument("--clear", action="store_true", help="forget the record")
    fault.set_defaults(func=cmd_fault)
    args = parser.parse_args()
    global board
    board = args.board
    try:
        args.func(args)
    except usb.core.USBError as error:
        sys.exit(f"USB error: {error}")


if __name__ == "__main__":
    main()
