#!/usr/bin/env python3
"""Rewrite an objcopy Intel HEX file the way the stock Miniware hex is written.

objcopy uses segment records (type 02/03) for images below 1 MB; the stock
TS1C_APP_Ctrl_User_H180_V160.hex uses linear ones (type 04 for the upper
address bits, type 05 for the start address), CRLF line ends and 16 data
bytes per record. The stock updater is only known to accept that form.

Several inputs are merged into one file (the loader and the application for the
one-time install). Usage: mkhex.py OUTPUT.hex INPUT.hex...
"""

import sys

RECORD_BYTES = 16


def record(rtype, address, data):
    body = bytes([len(data), address >> 8, address & 0xFF, rtype]) + bytes(data)
    checksum = (-sum(body)) & 0xFF
    return ":" + (body + bytes([checksum])).hex().upper() + "\r\n"


def parse(path):
    """Return ({address: byte}, entry address or None) from an Intel HEX file."""
    memory = {}
    entry = None
    base = 0
    with open(path) as f:
        for line in f:
            raw = bytes.fromhex(line.strip()[1:])
            length, address, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
            data = raw[4:4 + length]
            if rtype == 0x00:
                for i, byte in enumerate(data):
                    memory[base + address + i] = byte
            elif rtype == 0x02:                         # extended segment address
                base = int.from_bytes(data, "big") << 4
            elif rtype == 0x04:                         # extended linear address
                base = int.from_bytes(data, "big") << 16
            elif rtype == 0x03:                         # start segment address (CS:IP)
                entry = ((int.from_bytes(data[:2], "big") << 4) + int.from_bytes(data[2:], "big"))
            elif rtype == 0x05:                         # start linear address
                entry = int.from_bytes(data, "big")
    return memory, entry


def main():
    memory = {}
    entry = None
    for path in sys.argv[2:]:
        part, part_entry = parse(path)
        overlap = memory.keys() & part.keys()
        if overlap:
            sys.exit(f"{path} overlaps an earlier input at 0x{min(overlap):X}")
        memory.update(part)
        entry = part_entry if entry is None else entry
    out = []
    upper = None
    address = min(memory)
    end = max(memory) + 1
    while address < end:
        if address not in memory:
            address += 1
            continue
        # One record covers a run of bytes that stays inside one 16-byte-aligned row.
        row_end = min((address // RECORD_BYTES + 1) * RECORD_BYTES, end)
        run = []
        while address < row_end and address in memory:
            run.append(memory[address])
            address += 1
        start = address - len(run)
        if start >> 16 != upper:
            upper = start >> 16
            out.append(record(0x04, 0, upper.to_bytes(2, "big")))
        out.append(record(0x00, start & 0xFFFF, run))
    if entry is not None:
        out.append(record(0x05, 0, entry.to_bytes(4, "big")))
    out.append(record(0x01, 0, b""))
    with open(sys.argv[1], "w", newline="") as f:
        f.writelines(out)


if __name__ == "__main__":
    main()
