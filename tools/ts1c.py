#!/usr/bin/env python3
"""Talk to the TS1C station or iron over USB: its resident loader and application.

  ts1c.py [--board {station,iron}] COMMAND   the board defaults to the station

  ts1c.py info                       what the board reports, for the app also its version string and MAC
  ts1c.py read ADDR LEN [-o FILE]    read memory (hex dump, or a file)
  ts1c.py reset [--loader]           reset; --loader stays in the loader
  ts1c.py screen ADDR OUT.png        station: read the 1024-byte display framebuffer at ADDR (oled_fb) into a 128x64 PNG
  ts1c.py heat {off,rtip,otg,pulse}  iron app: heating off, tip resistance, SC8815 reverse 12 V, one 100 ms heater pulse (in otg only)
  ts1c.py heat reg TEMP              iron app: hold the tip at TEMP deg C (1..400) from the reverse 12 V; heat off stops it
  ts1c.py input KEY                  station app: feed the user interface a control, KEY enc+N or enc-N (N encoder steps), a or b (a short press),
                                     a-holdN or b-holdN (held down N ms);
                                     dock-out, dock-in or dock-auto forces the dock sensor out, in, or back to the real one;
                                     iron app: button-down holds the handle's button, button-up gives it back to its pin,
                                     tap or tapN is one or N short presses (TAP_S down, TAP_S up)
  ts1c.py scpi LINE                  app: run a line of text commands, print its reply and, on stderr, the errors it queued
  ts1c.py flash FILE.hex             flash the application, restart it, check it runs
  ts1c.py log [-f]                   print the application log; -f keeps following it
  ts1c.py fault [--clear]            print the recorded fault; --clear forgets it

The application serves the text commands of docs/development.md on a USB serial port (CDC-ACM, found by VID:PID, pyserial);
the loader serves the vendor protocol of fw/common/ts1c.h (pyusb). The board may run either; every command but heat,
input and scpi works with both, and `flash` switches to the loader by itself and, when the application hangs, grabs the
loader in the window after the watchdog reset.
"""

import argparse
import codecs
import errno
import struct
import sys
import time
import zlib
from pathlib import Path

import serial
import serial.tools.list_ports
import usb.core
import usb.util

try:
    import termios
    # POSIX: pyserial's tcsetattr() raises termios.error, not SerialException, on a port that went away as it opened
    PORT_ERRORS = (serial.SerialException, termios.error)
except ImportError:                 # Windows: no termios
    PORT_ERRORS = (serial.SerialException,)

VID = 0x1209
PIDS = {"station": 0x0001, "iron": 0x0002}     # USB_PID in fw/common/ts1c.h
board = "station"                                 # set by --board

REQ_INFO = 0x00
REQ_READ = 0x01
REQ_ERASE = 0x02
REQ_WRITE = 0x03
REQ_POKE = 0x04
REQ_RESET = 0x06
HEAT_MODES = ("off", "rtip", "otg", "pulse", "reg")    # :HEAT:MODE, enum heat_mode in fw/app/heat.h
HEAT_REG_MAX = 400
INPUT_DOCK_KEYS = {"dock-out": "OUT", "dock-in": "IN", "dock-auto": "AUTO"}     # :SYST:DOCK
INPUT_BUTTON_KEYS = {"button-up": "UP", "button-down": "DOWN"}                 # :SYST:KEY BTN,...
TAP_S = 0.1     # a tap: down this long (the iron's :SYST:KEY BTN), and up this long before the next one (a series needs gaps under 200 ms)
BMREQ_VENDOR_IN = 0xC0
BMREQ_VENDOR_OUT = 0x40
BMREQ_STANDARD_IN = 0x80
USB_GET_STATUS = 0x00
CHUNK = 64

MODE_LOADER = 1
RESET_FLAGS = {0: "software", 1: "power-on", 2: "watchdog", 3: "reset pin", 5: "wake from shutdown"}
APP_RESETS = {"power": "power-on", "pin": "reset pin", "wake": "wake from shutdown"}    # :SYST:INFO?'s RESET as RESET_FLAGS

APP_DEVICE_CLASS = 0xEF     # the application's device descriptor (fw/common/cdc.c): an interface association, CDC-ACM
READ_MAX = 1024             # the longest :MEM:READ?, CMD_READ_MAX in fw/app/cmd_sys.h
READ_BATCH = 4              # :MEM:READ? lines written before their replies are read
SCPI_LINE_MAX = 256         # fw/common/scpi.h: a longer line is dropped whole
ERR_QUERY = ";:SYST:ERR?"   # every line ends with it, so that every line has a reply and its errors are known
SERIAL_TIMEOUT_S = 3.0      # a reply's longest wait
LOCK_WAIT_S = 5.0           # another ts1c.py holds the port (flock) at most this long, say log -f between its reads

OLED_WIDTH = 128
OLED_HEIGHT = 64
OLED_FB_SIZE = OLED_WIDTH * OLED_HEIGHT // 8       # oled_fb in fw/app/oled.h

APP_BASE = 0x6000
IMAGE_ID_ADDR = APP_BASE + 0x1C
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
LOG_READ_ADDR = NOINIT_BASE + 0x440         # noinit.log_read: where :LOG? goes on from
EXCEPTION_NAMES = {2: "NMI", 3: "HardFault"}
LOG_POLL_S = 0.2
# After a watchdog reset any vendor request within the loader's 2 s window keeps the board in the loader.
WDT_WINDOW_S = 2.5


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
    mode = "loader" if info["mode"] == MODE_LOADER else f"mode {info['mode']}"
    return (f"{mode}, protocol {info['protocol']}, "
            f"app base 0x{info['app_base']:X}, image id {info['image_id']}, last reset: {flag}")


# ---- The application: text commands on its USB serial port ------------------------

class CommandError(Exception):
    """The application queued errors for a line (their :SYST:ERR? answers), or its reply is not what was asked for."""


def line_end(data):
    """The index after the LF that ends the first reply line of data, its blocks taken whole; None until it is all there."""
    i = 0
    while i < len(data):
        c = data[i]
        i += 1
        if c == 0x0A:
            return i
        if c == 0x23 and i < len(data) and 0x31 <= data[i] <= 0x39:     # '#' and the count of the length's digits
            digits = data[i] - 0x30
            length = bytes(data[i + 1:i + 1 + digits])
            if len(length) < digits:
                return None
            if length.isdigit():
                i += 1 + digits + int(length)
    return None


def block_data(reply):
    """The bytes of the definite block #<n><len><bytes> that is all of a reply."""
    digits = reply[1] - 0x30 if reply[:1] == b"#" and len(reply) > 1 else 0
    if not 1 <= digits <= 9 or not reply[2:2 + digits].isdigit() or len(reply) != 2 + digits + int(reply[2:2 + digits]):
        raise CommandError([f"not a block: {reply[:24]!r}"])
    return reply[2 + digits:]


def fields(reply):
    """A reply of NAME=value fields, ',' between them: {NAME: value}."""
    return dict(part.split("=", 1) for part in reply.decode().split(",") if part)


def describe_app(info):
    """The application's :SYST:INFO? fields as describe() puts the loader's INFO."""
    return f"app, image id {info['IMAGE_ID']}, last reset: {APP_RESETS.get(info['RESET'], info['RESET'])}"


class App:
    """A session of the application's text commands on its serial port; opening it raises DTR, which starts it anew."""

    def __init__(self, device):
        deadline = time.monotonic() + LOCK_WAIT_S
        while True:
            try:
                # exclusive (flock): two ts1c.py on the port take turns instead of reading each other's replies
                self.ser = serial.Serial(device, timeout=SERIAL_TIMEOUT_S, write_timeout=SERIAL_TIMEOUT_S,
                                         exclusive=True)
                break
            except serial.SerialException as error:
                if error.errno not in (errno.EAGAIN, errno.EWOULDBLOCK) or time.monotonic() > deadline:
                    raise
                time.sleep(0.02)
        self.rx = bytearray()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.ser.close()

    def reply(self):
        """The next reply line, without its LF."""
        deadline = time.monotonic() + SERIAL_TIMEOUT_S
        while True:
            end = line_end(self.rx)
            if end is not None:
                line = bytes(self.rx[:end - 1])
                del self.rx[:end]
                return line
            if time.monotonic() > deadline:
                raise serial.SerialException(f"no reply in {SERIAL_TIMEOUT_S:.0f} s")
            self.rx += self.ser.read(self.ser.in_waiting or 1)

    def run(self, lines):
        """Runs the lines, written at once: the reply of each one's queries (None for none) and the errors they queued."""
        for line in lines:
            if "\n" in line or len(line.encode()) + len(ERR_QUERY) > SCPI_LINE_MAX:
                raise CommandError([f"not one line of at most {SCPI_LINE_MAX - len(ERR_QUERY)} bytes: {line[:40]!r}"])
        self.ser.write(b"".join(line.encode() + ERR_QUERY.encode() + b"\n" for line in lines))
        replies, errors = [], []
        for _ in lines:
            # the error comes last and holds no ';': whatever is before the last ';' is the line's own reply
            head, sep, error = self.reply().rpartition(b";")
            replies.append(head if sep else None)
            if not error.startswith(b"0,"):
                errors.append(error.decode(errors="replace"))
        while errors:                   # the queue may hold more than each line's first error
            self.ser.write(b":SYST:ERR?\n")
            error = self.reply()
            if error.startswith(b"0,"):
                break
            errors.append(error.decode(errors="replace"))
        return replies, errors

    def query(self, line):
        """Runs one line: the reply of its queries, None if it has none; CommandError if it queued errors."""
        replies, errors = self.run([line])
        if errors:
            raise CommandError(errors)
        return replies[0]

    def read(self, start, size, progress=None):
        """size bytes from the address start, :MEM:READ? of READ_MAX bytes, READ_BATCH lines at a time."""
        data = bytearray()
        offsets = range(0, size, READ_MAX)
        for i in range(0, len(offsets), READ_BATCH):
            lines = [f":MEM:READ? 0x{start + o:X},{min(READ_MAX, size - o)}" for o in offsets[i:i + READ_BATCH]]
            replies, errors = self.run(lines)
            if errors:
                raise CommandError(errors)
            for reply in replies:
                data += block_data(reply)
                if progress:
                    progress(len(data), size)
        return bytes(data)


class Loader:
    """The loader on its vendor requests, as App for the commands that work with both."""

    def __init__(self, dev):
        self.dev = dev

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        usb.util.dispose_resources(self.dev)

    def read(self, start, size, progress=None):
        return read_memory(self.dev, start, size, progress)


# ---- Finding the board and waiting for it ------------------------------------------

def find_port():
    """The application's serial port, None while there is none."""
    for port in serial.tools.list_ports.comports():
        if port.vid == VID and port.pid == PIDS[board]:
            return port.device
    return None


def find_board():
    """("app", its port) or ("loader", its pyusb device) as the board is on the bus now; None for neither (yet)."""
    port = find_port()
    if port is not None:
        return "app", port
    dev = usb.core.find(idVendor=VID, idProduct=PIDS[board])
    if dev is None or dev.bDeviceClass == APP_DEVICE_CLASS:
        return None                     # gone, or the application before its port is made
    return "loader", dev


def not_found_message():
    return f"{board} {VID:04x}:{PIDS[board]:04x} not found"


def connect():
    """App or Loader, whichever the board runs, for a command that works with both."""
    found = find_board()
    if found is None:
        sys.exit(not_found_message())
    return App(found[1]) if found[0] == "app" else Loader(found[1])


def require_app():
    found = find_board()
    if found is None:
        sys.exit(not_found_message())
    if found[0] != "app":
        sys.exit(f"the {board} runs the loader: this command needs the application")
    return App(found[1])


def wait_for(kind, timeout):
    """Once the board runs kind ("app" or "loader"): its :SYST:INFO? fields or its INFO; None on timeout."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        found = find_board()
        try:
            if found is not None and found[0] == kind:
                if kind == "app":
                    with App(found[1]) as app:
                        return fields(app.query(":SYST:INFO?"))
                with Loader(found[1]) as loader:
                    return get_info(loader.dev)
            # The other one, often one that has reset already: the host (the bench's, behind a VM's USB passthrough)
            # misses the 20 ms the loader drops the bus for before it starts the application, and notices only once a
            # request finds the device gone. A loader is asked a standard request, which its window does not count.
            if found is not None and found[0] == "loader":
                with Loader(found[1]) as loader:
                    loader.dev.ctrl_transfer(BMREQ_STANDARD_IN, USB_GET_STATUS, 0, 0, 2)
            elif found is not None:
                with App(found[1]):
                    pass                # opening sets DTR: a request
        except (*PORT_ERRORS, OSError, usb.core.USBError, CommandError):
            pass                        # enumerating or resetting: try again
        time.sleep(0.1)
    return None


def acquire_loader():
    """Get the board into the loader whatever it runs now, or has run before the next watchdog reset."""
    deadline = time.monotonic() + WAIT_S
    reset_sent = False
    waiting_said = False
    while time.monotonic() < deadline:
        found = find_board()
        if found is not None and found[0] == "loader":
            dev = found[1]
            try:
                if get_info(dev)["mode"] == MODE_LOADER:
                    return dev
            except usb.core.USBError:
                pass
            usb.util.dispose_resources(dev)
        elif found is not None and not reset_sent:
            # once: a hung application does not answer, and its watchdog reset opens the loader's window
            print("app is running: resetting into the loader")
            reset_sent = True
            deadline = time.monotonic() + WAIT_S
            try:
                with App(found[1]) as app:
                    app.query(":SYST:RES LOAD")
            except (*PORT_ERRORS, OSError, CommandError):
                pass
        elif found is not None:
            # The application's port after the reset: often the loader already, the host not having noticed the bus
            # drop (wait_for()); opening the port is a request, which makes it notice.
            try:
                with App(found[1]):
                    pass
            except (*PORT_ERRORS, OSError):
                pass
        elif found is None and not waiting_said:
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
    info = wait_for("app", WAIT_S)
    if info is None:
        sys.exit("the app did not appear: the board is still in the loader or hung")
    if int(info["IMAGE_ID"]) != image_id:
        sys.exit(f"the app reports image id {info['IMAGE_ID']}, expected {image_id}")
    print(f"ok: {describe_app(info)}")


def cmd_info(_args):
    with connect() as dev:
        if isinstance(dev, Loader):
            print(describe(get_info(dev.dev)))
            return
        idn, info = dev.query("*IDN?;:SYST:INFO?").split(b";")
    _, model, mac, version = idn.decode().split(",", 3)
    print(describe_app(fields(info)))
    print(f"version {version}, {model} MAC {mac}")


def cmd_read(args):
    with connect() as dev:
        data = dev.read(args.addr, args.len)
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
    with connect() as dev:
        Path(args.output).write_bytes(framebuffer_png(dev.read(args.addr, OLED_FB_SIZE)))
    print(f"display framebuffer from 0x{args.addr:X} written to {args.output}")


def cmd_heat(args):
    if args.mode == "reg":
        if args.temp is None or not 1 <= args.temp <= HEAT_REG_MAX:
            sys.exit(f"heat reg needs TEMP, 1..{HEAT_REG_MAX} deg C")
    elif args.temp is not None:
        sys.exit(f"heat {args.mode} takes no TEMP")
    with require_app() as app:
        app.query(f":HEAT:MODE {args.mode.upper()}" + (f",{args.temp}" if args.mode == "reg" else ""))
    print(f"heat: {args.mode}" + (f" {args.temp} C" if args.mode == "reg" else ""))


def cmd_input(args):
    key = args.key
    taps = None
    if key.startswith("enc"):
        try:
            steps = int(key[3:])
        except ValueError:
            steps = None
        if steps is None or key[3:4] not in ("+", "-") or not -32768 <= steps <= 32767:
            sys.exit("input enc needs a signed step count: enc+N or enc-N")
        line = f":SYST:ENC {steps}"
    elif key.startswith("tap"):
        taps = 1 if key == "tap" else int(key[3:]) if key[3:].isdigit() else 0
        if taps < 1:
            sys.exit("input tap needs a count of 1 or more: tap or tapN")
        line = ":SYST:KEY BTN"          # a press of TAP_S, timed by the iron
    elif key[:6] in ("a-hold", "b-hold"):
        hold_ms = int(key[6:]) if key[6:].isdigit() else 0
        if not 1 <= hold_ms <= 65535:
            sys.exit("input a-hold and b-hold need a time of 1..65535 ms: a-holdN or b-holdN")
        line = f":SYST:KEY {key[0].upper()},{hold_ms}"
    elif key in ("a", "b"):
        line = f":SYST:KEY {key.upper()}"
    elif key in INPUT_DOCK_KEYS:
        line = f":SYST:DOCK {INPUT_DOCK_KEYS[key]}"
    elif key in INPUT_BUTTON_KEYS:
        line = f":SYST:KEY BTN,{INPUT_BUTTON_KEYS[key]}"
    else:
        sys.exit("input KEY is enc+N, enc-N, a, b, a-holdN, b-holdN, dock-out, dock-in, dock-auto (station), "
                 "button-down, button-up, tap or tapN (iron)")
    with require_app() as app:
        if taps is None:
            app.query(line)
        else:
            # one process: separate runs are a second apart, and a series of presses needs gaps under 200 ms
            at = time.monotonic()
            for _ in range(taps):
                time.sleep(max(at - time.monotonic(), 0))
                at += 2 * TAP_S
                app.query(line)
    print(f"input: {key}")


def cmd_scpi(args):
    with require_app() as app:
        replies, errors = app.run([args.line])
    if replies[0] is not None:
        sys.stdout.buffer.write(replies[0] + b"\n")
        sys.stdout.flush()
    for error in errors:
        print(error, file=sys.stderr)
    if errors:
        sys.exit(1)


def cmd_reset(args):
    with connect() as dev:
        if isinstance(dev, Loader):
            send_reset(dev.dev, to_loader=args.loader)
        else:
            dev.query(":SYST:RES LOAD" if args.loader else ":SYST:RES")
    kind = "loader" if args.loader else "app"
    info = wait_for(kind, WAIT_S)
    if info is None:
        sys.exit(f"the {kind} did not appear within {WAIT_S:.0f} s")
    print(describe(info) if args.loader else describe_app(info))


def whole_lines(ring, head, start, everything):
    """cmd_sys_log() of fw/app/cmd_sys.c on a copy of the ring: the whole lines from start (all of them with everything,
    :LOG:ALL?), and the count of head they end at."""
    oldest = max(head - LOG_SIZE, 0)
    if everything or not oldest <= start <= head:
        start = oldest
        while 0 < start < head:         # past the LF of the line the oldest byte is in, which may have begun before it
            start += 1
            if ring[(start - 1) % LOG_SIZE] == 0x0A:
                break
    end = head
    while end > start and ring[(end - 1) % LOG_SIZE] != 0x0A:
        end -= 1
    return bytes(ring[i % LOG_SIZE] for i in range(start, end)), end


def loader_log(dev, everything):
    """:LOG? (everything: :LOG:ALL?) for the loader, over vendor requests: :LOG? moves the read position as the app
    does, :LOG:ALL? leaves it; None without a log in RAM."""
    magic, head = struct.unpack("<II", read_memory(dev, LOG_ADDR, 8))
    if magic != LOG_MAGIC:
        return None
    start = struct.unpack("<I", read_memory(dev, LOG_READ_ADDR, 4))[0]
    text, end = whole_lines(read_memory(dev, LOG_BUF_ADDR, LOG_SIZE), head, start, everything)
    if not everything:
        poke_word(dev, LOG_READ_ADDR, end)
    return text


def cmd_log(args):
    decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")

    def show(data):
        sys.stdout.write(decoder.decode(data))
        sys.stdout.flush()

    if not args.follow:
        with connect() as dev:
            text = loader_log(dev.dev, True) if isinstance(dev, Loader) else block_data(dev.query(":LOG:ALL?"))
        if text is None:
            sys.exit("no log in the board RAM: the application has not started since power-on")
        show(text)
        return
    # The board may be hung or resetting right now: every read, the first one too, is in the retry loop. The port is
    # opened for each read, so that other ts1c.py runs get it in between. Every read is :LOG?, the first one too: what
    # came since the last :LOG? (the whole ring if that was long ago); `log`'s :LOG:ALL? does not move the position, so
    # it takes no lines from here. The loader is read only once it has been on the bus for WDT_WINDOW_S: finding it
    # reads no descriptor from it, a vendor request in the window would keep it.
    loader_key, since = None, 0.0
    try:
        while True:
            try:
                found = find_board()
                if found is None or found[0] == "app":
                    loader_key = None
                if found is not None and found[0] == "app":
                    with App(found[1]) as app:
                        show(block_data(app.query(":LOG?")))
                elif found is not None:
                    with Loader(found[1]) as loader:
                        key = (loader.dev.bus, loader.dev.address)
                        if key != loader_key:   # appeared, or enumerated anew after a reset
                            loader_key, since = key, time.monotonic()
                        text = loader_log(loader.dev, False) if time.monotonic() - since >= WDT_WINDOW_S else None
                    if text is not None:
                        show(text)
            # Hung or resetting: start over when it is on the bus again.
            except (*PORT_ERRORS, OSError, usb.core.USBError, CommandError):
                loader_key = None
            time.sleep(LOG_POLL_S)
    except KeyboardInterrupt:
        pass


def cmd_fault(args):
    with connect() as dev:
        if isinstance(dev, Loader):
            raw = read_memory(dev.dev, FAULT_ADDR, struct.calcsize(FAULT_FORMAT))
            record = dict(zip(FAULT_FIELDS, struct.unpack(FAULT_FORMAT, raw)))
            if record["magic"] != FAULT_MAGIC:
                record = None
            flashed = struct.unpack("<I", read_memory(dev.dev, IMAGE_ID_ADDR, 4))[0]
        else:
            fault, info = dev.query(":SYST:FAUL?;:SYST:INFO?").split(b";")
            record = {name.lower(): int(value, 16) for name, value in fields(fault).items()} if fault else None
            flashed = int(fields(info)["IMAGE_ID"])
        if record is None:
            print("no fault recorded")
            return
        name = EXCEPTION_NAMES.get(record["ipsr"], f"exception {record['ipsr']}")
        age = "the image in flash now" if record["image_id"] == flashed else f"not the image in flash now ({flashed})"
        print(f"fault: {name} in image {record['image_id']}, {age}")
        for field in FAULT_FIELDS[3:]:
            print(f"  {field:<4} 0x{record[field]:08X}")
        if args.clear:
            if isinstance(dev, Loader):
                poke_word(dev.dev, FAULT_ADDR, 0)
            else:
                dev.query(":SYST:FAUL:CLE")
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
    heat.add_argument("mode", choices=HEAT_MODES)
    heat.add_argument("temp", nargs="?", type=int, help="setpoint in deg C, for reg only")
    heat.set_defaults(func=cmd_heat)
    inp = sub.add_parser("input")
    inp.add_argument("key", help="station: enc+N, enc-N, a, b, a-holdN, b-holdN, dock-out, dock-in or dock-auto; "
                                 "iron: button-down, button-up, tap or tapN")
    inp.set_defaults(func=cmd_input)
    scpi = sub.add_parser("scpi")
    scpi.add_argument("line", help="a line of commands, without its LF, e.g. '*IDN?;:SYST:INFO?'")
    scpi.set_defaults(func=cmd_scpi)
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
    except PORT_ERRORS as error:
        sys.exit(f"serial port error: {error}")
    except CommandError as error:
        sys.exit("the board answered: " + "; ".join(error.args[0]))


if __name__ == "__main__":
    main()
