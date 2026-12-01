#!/usr/bin/env python3
"""Generate fw/app/logo.c, whole frames of the station (fw/app/ui_station.c): the start screen, the OpenWare logo, and the
screen of a station without an iron of its own, asking to put the iron in the dock.

  python3 tools/mklogo.py          (make fonts runs it too)

The logo: on the left a ring open at the top with a dot in its gap; on the right OpenWare in Terminus Bold 24 drawn
twice one pixel apart, bolder on the panel, and a line under it. All of it is below row 16, in the panel's blue part.
The dock screen: NO PAIRED IRON in Terminus Bold 16 in the yellow band; below it the station from the side, filled with
a checkerboard and with its lightning line, the iron lifted out of its slot and an arrow down the slot, and "Put the iron
in the dock" in Terminus Bold 12 on two lines.
The frames are in the layout of oled_fb (fw/app/oled.h): 8 pages of 128 bytes, each byte 8 pixels of a column, the top
one in bit 0. They are drawn with Pillow, as tools/screens.py needs it too.
"""

import math
import os
import sys

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from mkfont import load_bdf  # noqa: E402

FONT = os.path.join(ROOT, 'vendor', 'fonts', 'ter-u24b.bdf')
BAND_FONT = os.path.join(ROOT, 'vendor', 'fonts', 'ter-u16b.bdf')
SMALL_FONT = os.path.join(ROOT, 'vendor', 'fonts', 'ter-u12b.bdf')
OUT = os.path.join(ROOT, 'fw', 'app', 'logo.c')

W, H = 128, 64
WORD = 'OpenWare'
BASE = 47                               # the word's baseline
LINE_Y = 52                             # the line under it
RING_CX, RING_CY, RING_R, RING_W = 13, 40, 11, 3
GAP = (230, 310)                        # Pillow's degrees, clockwise from 3 o'clock: the ring is open at the top

# The dock screen. The station is drawn from the side as on the cover of the stock manual, in that drawing's coordinates:
# pixels of the box (315, 90, 540, 355) of https://dfimg.dfrobot.com/enshop/image/cache3/data/FIT0960/FIT0960-detail-002.jpg
# (900 x 600, the manual on the right), scaled 3 times to 675 x 795. The whole picture is scaled into the rows below.
DOCK_TITLE = 'NO PAIRED IRON'
DOCK_TEXT_X = 54
SLOT_ANGLE = math.radians(59)           # the slot along the station's front face and the iron in it, against the table
SLOT_TOP = (345, 402)                   # the top of the front face
STATION = [(130, 690), (118, 560), (250, 412), SLOT_TOP]   # the side: its back and top; then down the front face
PLATE = [(118, 692), (560, 750)]        # the flat base, its corners rounded
BOLT = [(200, 470), (247, 585), (266, 556), (300, 688)]    # the lightning line on the side
IRON_W = 78                             # the handle's width
IRON_TOP = -180                         # the handle's end, along the axis from SLOT_TOP (shorter than the real one)
IRON_LIFT = 45                          # the iron out of the slot, along the axis
ARROW_N = 120                           # the arrow beside the iron, across the axis
PICTURE_X, PICTURE_Y0, PICTURE_Y1 = 3, 18, 62               # the picture's left edge and its rows on the panel


def text(img, font, x, s, base=BASE):
    for ch in s:
        g = font[ord(ch)]
        top = base - (g.yoff + g.h)
        for r, row in enumerate(g.rows):
            for c, v in enumerate(row):
                if v == '#' and 0 <= x + g.xoff + c < W:
                    img.putpixel((x + g.xoff + c, top + r), 1)
        x += g.adv


def width(font, s):
    return sum(font[ord(c)].adv for c in s)


def logo():
    font = load_bdf(FONT)
    img = Image.new('1', (W, H), 0)
    d = ImageDraw.Draw(img)
    x, y, r = RING_CX, RING_CY, RING_R
    d.arc([x - r, y - r, x + r, y + r], GAP[1], GAP[0], fill=1, width=RING_W)
    d.ellipse([x - 2, y - r - 1, x + 2, y - r + 3], fill=1)            # the dot in the gap
    tx = W - width(font, WORD) - 3
    text(img, font, tx, WORD)
    text(img, font, tx + 1, WORD)
    d.line([tx, LINE_Y, W - 3, LINE_Y], fill=1)
    return img


def dock():
    """The screen of a station without a paired iron: the station from the side, the iron going into its slot. Returns
    the picture and the box of its arrow (x0, y0, x1, y1, inclusive), where the station draws its waiting sign instead."""
    band, small = load_bdf(BAND_FONT), load_bdf(SMALL_FONT)
    img = Image.new('1', (W, H), 0)
    d = ImageDraw.Draw(img)
    text(img, band, (W - width(band, DOCK_TITLE)) // 2, DOCK_TITLE, 12)
    down = (math.cos(SLOT_ANGLE), math.sin(SLOT_ANGLE))      # along the axis, towards the tip
    right = (math.sin(SLOT_ANGLE), -math.cos(SLOT_ANGLE))    # across it, to the upper right

    def ax(s, n):
        return (SLOT_TOP[0] + down[0] * s + right[0] * n, SLOT_TOP[1] + down[1] * s + right[1] * n)

    foot = (STATION[0][1] - SLOT_TOP[1]) / down[1]          # where the front face meets the base
    station = STATION + [ax(foot, 0)]
    tip = foot - 10                                          # the tip's point in the slot, before the lift
    # the iron's parts by their span along the axis and width: handle, grip, collar, shaft; then the tip's cone. Its
    # right edge lies on the front face.
    parts = [(IRON_TOP, tip - 230, IRON_W), (tip - 230, tip - 150, IRON_W * 0.8), (tip - 150, tip - 125, IRON_W * 0.55),
             (tip - 125, tip - 45, IRON_W * 0.26), (tip - 45, tip, 0)]
    c = -IRON_W / 2

    def part(s0, s1, w):
        s0, s1 = s0 - IRON_LIFT, s1 - IRON_LIFT
        if w == 0:
            return [ax(s0, c - IRON_W * 0.13), ax(s0, c + IRON_W * 0.13), ax(s1, c)]
        return [ax(s0, c - w / 2), ax(s1, c - w / 2), ax(s1, c + w / 2), ax(s0, c + w / 2)]

    every = station + PLATE + [q for pr in parts for q in part(*pr)]
    x0, y0 = min(q[0] for q in every), min(q[1] for q in every)
    k = (PICTURE_Y1 - PICTURE_Y0) / (max(q[1] for q in every) - y0)

    def px(q):
        return (round(PICTURE_X + (q[0] - x0) * k), round(PICTURE_Y0 + (q[1] - y0) * k))

    # the side: a checkerboard inside its outline (the panel's grey), the lightning line dark across it, the base solid
    mask = Image.new('1', (W, H), 0)
    ImageDraw.Draw(mask).polygon([px(q) for q in station], fill=1)
    for y in range(H):
        for x in range(W):
            if mask.getpixel((x, y)) and (x + y) % 2 == 0:
                img.putpixel((x, y), 1)
    d.polygon([px(q) for q in station], outline=1)
    d.line([px(q) for q in BOLT], fill=0, width=2)
    d.rounded_rectangle([*px(PLATE[0]), *px(PLATE[1])], radius=1, fill=1)
    # the iron: a dark rim a pixel wide, so that it stands apart from the station, then the iron itself
    for pr in parts:
        q = [px(v) for v in part(*pr)]
        for dx, dy in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)):
            d.polygon([(x + dx, y + dy) for x, y in q], fill=0)
    for pr in parts:
        d.polygon([px(v) for v in part(*pr)], fill=1)
    # the arrow beside it, down the axis; drawn alone too, for its box
    arrow = Image.new('1', (W, H), 0)
    for a in (d, ImageDraw.Draw(arrow)):
        a.line([px(ax(tip - 330 - IRON_LIFT, ARROW_N)), px(ax(tip - 150 - IRON_LIFT, ARROW_N))], fill=1)
        a.polygon([px(ax(tip - 150 - IRON_LIFT, ARROW_N - 45)), px(ax(tip - 150 - IRON_LIFT, ARROW_N + 45)),
                   px(ax(tip - 80 - IRON_LIFT, ARROW_N))], fill=1)
    x0, y0, x1, y1 = arrow.getbbox()
    text(img, small, DOCK_TEXT_X, 'Put the iron', 34)
    text(img, small, DOCK_TEXT_X, 'in the dock', 50)
    return img, (x0, y0, x1 - 1, y1 - 1)


def frame(img):
    fb = bytearray(W * H // 8)
    for page in range(H // 8):
        for x in range(W):
            fb[page * W + x] = sum(1 << b for b in range(8) if img.getpixel((x, page * 8 + b)))
    return fb


def array(name, fb):
    rows = ['    ' + ', '.join('0x%02X' % v for v in fb[i:i + 16]) + ',' for i in range(0, len(fb), 16)]
    return 'const uint8_t %s[OLED_WIDTH * OLED_HEIGHT / 8] = {\n' % name + '\n'.join(rows) + '\n};\n'


def main():
    dock_img, box = dock()
    with open(OUT, 'w') as f:
        f.write('/* Generated by tools/mklogo.py (make fonts): do not edit. The station\'s start screen, the OpenWare logo, and the\n'
                ' * screen of a station without an iron of its own. */\n\n'
                '#if defined(BOARD_STATION)\n\n#include "logo.h"\n\n'
                + array('logo_frame', frame(logo())) + '\n' + array('dock_frame', frame(dock_img)) + '\n'
                'const uint8_t dock_arrow[4] = { %d, %d, %d, %d };\n\n#endif\n' % box)
    print('%s: 2 frames' % OUT)


if __name__ == '__main__':
    main()
