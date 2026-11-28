#!/usr/bin/env python3
"""Generate fw/app/fonts.c and fw/app/fonts.h, the station screens' fonts, from the sources in vendor/fonts/.

  python3 tools/mkfont.py          (make fonts)

The BDF fonts are taken as they are; Inconsolata Bold (an OTF) is rendered by FreeType through Pillow in mono mode,
no anti-aliasing, at its pixel size, as u8g2's otf2bdf makes its fonts. Every glyph becomes a 1-bit bitmap cropped to
its ink, with its offset from the pen and the baseline and its advance. Only the characters listed in STRINGS below
are kept: the ones the screens draw (fw/app/home_station.c, the menu in fw/app/ui_station.c). A font's digit height is
the top of '0' above the baseline, its capital height the top of 'X' (of '0' in the OTF, rendered without 'X'): the
screens place text by either (oled_text(), OLED_TOP_DIGIT and OLED_TOP_CAP).

Needs Pillow with FreeType (the result depends on the FreeType version: commit the generated files).
"""

import os
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'vendor', 'fonts')
OUT_C = os.path.join(ROOT, 'fw', 'app', 'fonts.c')
OUT_H = os.path.join(ROOT, 'fw', 'app', 'fonts.h')

DIGITS = '0123456789'

# The characters each font must have: every string the screens draw in it, numbers as their digits and signs.
STRINGS = {
    'inb': [DIGITS, '-'],                                       # the tip temperature, '---' with no link
    'ter16b': [DIGITS, '-.W', 'OFF', 'CF'],                     # temperatures, watts, OFF, the unit letter
    'ter12b': [DIGITS, ':/W', 'CF',
               'NO LINK', 'OFF  HOT', 'DOCK ', 'SLEEP ', 'IDLE ', 'HEATING', 'COOLING', 'READY', 'waiting for data',
               'SETTINGS', 'Work Temp', 'Boost Temp', 'Preheat Temp', 'Sleep Temp', 'Sleep Time', 'Idle Time', 'Temp Unit',
               'Temp Step', 'Back Light', 'Screen', 'Versions', 'A A2 B2 D C1 C1b C2',
               'HW / FW', 'S: 1.80', 'P: --'],                 # the Versions rows; the loader's version is "1.80"
    'x5x7': [DIGITS, '.:+-mVW', '---',
             'A: on', 'search', 'searching', 'DOCK ', 'SLEEP ', 'IDLE ', 'COOLING', 'COLD', 'HEATING', 'READY',
             'NO LINK',
             'SC', 'CHG', 'FULL', 'HEAT', 'OFF', 'ERR', 'EMPTY', 'TIP ', 'LEFT ', 'FULL ', 'USB ', 'CAP ONLY',
             'NO INPUT', 'CAP FULL', 'CAP +', 'SET', 'saved', 'max = Preheat Temp', 'max = Work Temp'],
}


def charset(key):
    return ''.join(sorted(set(''.join(STRINGS[key]))))


# name, kind, file, pixel size (OTF only), character set, source and licence for the header comment
FONTS = [
    ('inb40', 'otf', 'inb.otf', 40, charset('inb'), 'Inconsolata LGC Bold, 40 px', 'SIL OFL 1.1, vendor/fonts/Inconsolata-OFL.txt'),
    ('inb32', 'otf', 'inb.otf', 32, charset('inb'), 'Inconsolata LGC Bold, 32 px', 'SIL OFL 1.1, vendor/fonts/Inconsolata-OFL.txt'),
    ('inb20', 'otf', 'inb.otf', 20, charset('inb'), 'Inconsolata LGC Bold, 20 px', 'SIL OFL 1.1, vendor/fonts/Inconsolata-OFL.txt'),
    ('ter16b', 'bdf', 'ter-u16b.bdf', None, charset('ter16b'), 'Terminus Bold 8x16', 'SIL OFL 1.1, vendor/fonts/Terminus-OFL.TXT'),
    ('ter12b', 'bdf', 'ter-u12b.bdf', None, charset('ter12b'), 'Terminus Bold 6x12', 'SIL OFL 1.1, vendor/fonts/Terminus-OFL.TXT'),
    ('x5x7', 'bdf', 'x11-5x7.bdf', None, charset('x5x7'), 'X11 misc-fixed 5x7', 'public domain, vendor/fonts/misc-misc-COPYING'),
]


class Glyph:
    def __init__(self, w, h, xoff, yoff, adv, rows):
        self.w, self.h, self.xoff, self.yoff, self.adv, self.rows = w, h, xoff, yoff, adv, rows


def trim(rows):
    """Crops blank rows and columns; returns (rows, dx, dy) of the cropped box in the uncropped one."""
    h = len(rows)
    w = len(rows[0]) if rows else 0
    ys = [y for y in range(h) if '#' in rows[y]]
    if not ys:
        return [], 0, 0
    xs = [x for x in range(w) if any(rows[y][x] == '#' for y in range(h))]
    y0, y1, x0, x1 = ys[0], ys[-1], xs[0], xs[-1]
    return [rows[y][x0:x1 + 1] for y in range(y0, y1 + 1)], x0, y0


def load_bdf(path):
    """All glyphs of a BDF font by code point, cropped to their ink."""
    glyphs = {}
    with open(path, encoding='latin-1') as f:
        lines = f.read().splitlines()
    i = 0
    while i < len(lines):
        if lines[i].startswith('STARTCHAR'):
            enc = adv = bbx = None
            rows = []
            i += 1
            while not lines[i].startswith('ENDCHAR'):
                t = lines[i]
                if t.startswith('ENCODING'):
                    enc = int(t.split()[1])
                elif t.startswith('DWIDTH'):
                    adv = int(t.split()[1])
                elif t.startswith('BBX'):
                    bbx = tuple(int(v) for v in t.split()[1:5])
                elif t.startswith('BITMAP'):
                    i += 1
                    while not lines[i].startswith('ENDCHAR'):
                        hexrow = lines[i].strip()
                        nbits = len(hexrow) * 4
                        v = int(hexrow, 16)
                        rows.append(''.join('#' if (v >> (nbits - 1 - b)) & 1 else '.' for b in range(nbits)))
                        i += 1
                    break
                i += 1
            if enc is not None and enc >= 0 and bbx:
                w, h, xo, yo = bbx
                cropped, dx, dy = trim([r[:w] for r in rows])
                if cropped:
                    tw, th = len(cropped[0]), len(cropped)
                    glyphs[enc] = Glyph(tw, th, xo + dx, yo + (h - dy - th), adv, cropped)
                else:
                    glyphs[enc] = Glyph(0, 0, 0, 0, adv, [])
        i += 1
    return glyphs


def load_otf(path, size, chars):
    """The glyphs of chars rendered by FreeType in mono mode at size pixels, cropped to their ink."""
    font = ImageFont.truetype(path, size)
    glyphs = {}
    for ch in chars:
        im = Image.new('1', (size * 3, size * 3), 0)
        d = ImageDraw.Draw(im)
        d.fontmode = '1'
        base = size * 2
        d.text((size // 2, base), ch, font=font, fill=1, anchor='ls')
        px = im.load()
        rows = [''.join('#' if px[x, y] else '.' for x in range(im.width)) for y in range(im.height)]
        cropped, dx, dy = trim(rows)
        adv = int(round(font.getlength(ch)))
        if cropped:
            th = len(cropped)
            glyphs[ord(ch)] = Glyph(len(cropped[0]), th, dx - size // 2, base - (dy + th), adv, cropped)
        else:
            glyphs[ord(ch)] = Glyph(0, 0, 0, 0, adv, [])
    return glyphs


def heights(glyphs, kind):
    """The top of the digits and of the capitals above the baseline, by '0' and 'X'; the OTF glyphs are rendered
    without 'X', so its capitals are as tall as its digits there."""
    z = glyphs[ord('0')]
    digit_h = z.yoff + z.h
    x = glyphs.get(ord('X')) if kind == 'bdf' else None
    return digit_h, (x.yoff + x.h) if x else digit_h


def pack(rows, w, h):
    """Row-major bits, the first pixel in bit 0 of the first byte."""
    bits = [1 if rows[y][x] == '#' else 0 for y in range(h) for x in range(w)]
    out = []
    for k in range(0, len(bits), 8):
        out.append(sum(b << j for j, b in enumerate(bits[k:k + 8])))
    return out


def main():
    c = []
    h = []
    total = 0
    for name, kind, file, size, chars, desc, lic in FONTS:
        path = os.path.join(SRC, file)
        if kind == 'otf':
            glyphs = load_otf(path, size, sorted(set(chars + '0')))
        else:
            glyphs = load_bdf(path)
        digit_h, cap_h = heights(glyphs, kind)
        missing = [ch for ch in chars if ord(ch) not in glyphs]
        if missing:
            sys.exit('%s has no glyph for %r' % (file, ''.join(missing)))
        bitmap = []
        entries = []
        for ch in chars:
            g = glyphs[ord(ch)]
            if not -128 <= g.xoff <= 127 or not -128 <= g.yoff <= 127 or g.w > 255 or g.h > 255 or g.adv > 255:
                sys.exit('%s %r: metrics out of range' % (name, ch))
            entries.append((ch, g.w, g.h, g.xoff, g.yoff, g.adv, len(bitmap)))
            bitmap += pack(g.rows, g.w, g.h)
        size_b = len(bitmap) + len(entries) * 8
        total += size_b
        c.append('/* %s (%s): %d glyphs, %d bytes of bitmap */' % (desc, lic, len(entries), len(bitmap)))
        c.append('static const uint8_t %s_bits[] = {' % name)
        for k in range(0, len(bitmap), 16):
            c.append('    ' + ', '.join('0x%02x' % b for b in bitmap[k:k + 16]) + ',')
        c.append('};')
        c.append('')
        c.append('static const struct font_glyph %s_glyphs[] = {' % name)
        for ch, w, gh, xo, yo, adv, off in entries:
            c.append("    { %-6s %2d, %2d, %3d, %3d, %2d, %4d },"
                     % ("'\\''," if ch == "'" else ("'\\\\'," if ch == '\\' else "'%s'," % ch), w, gh, xo, yo, adv, off))
        c.append('};')
        c.append('')
        c.append('const struct font font_%s = { %s_glyphs, %s_bits, %d, %d, %d };'
                 % (name, name, name, len(entries), digit_h, cap_h))
        c.append('')
        h.append('extern const struct font font_%s;%s/* %s */' % (name, ' ' * (8 - len(name)), desc))

    header = '/* Generated by tools/mkfont.py from vendor/fonts/ (make fonts): do not edit. */\n'
    with open(OUT_H, 'w') as f:
        f.write(header + '''
/*
 * The station screens' fonts: 1-bit glyphs cropped to their ink, only the characters the screens draw. A glyph's
 * bitmap is its w x h box row by row, the first pixel in bit 0 of its first byte; its top left pixel is xoff right of
 * the pen and its bottom row yoff above the baseline (the BDF convention). Station only.
 */

#ifndef FONTS_H
#define FONTS_H

#if defined(BOARD_STATION)

#include <stdint.h>

struct font_glyph {
    char ch;
    uint8_t w, h;
    int8_t xoff, yoff;
    uint8_t adv;                /* the pen moves this far after the glyph */
    uint16_t offset;            /* of the glyph's first byte in the font's bitmap */
};

struct font {
    const struct font_glyph *glyphs;
    const uint8_t *bitmap;
    uint8_t count;
    uint8_t digit_h;            /* the top of '0' above the baseline */
    uint8_t cap_h;              /* the top of 'X' above the baseline (digit_h for the Inconsolata sizes) */
};

''' + '\n'.join(h) + '''

#endif

#endif
''')
    with open(OUT_C, 'w') as f:
        f.write(header + '''
/*
 * Sources and licences: vendor/fonts/. Inconsolata LGC Bold and Terminus Bold are under the SIL Open Font License 1.1
 * (the glyphs below are bitmaps of the Font Software, and the licence texts are kept with it); X11 misc-fixed is in the
 * public domain.
 */

#if defined(BOARD_STATION)

#include "fonts.h"

''' + '\n'.join(c) + '''
#endif
''')
    print('%s, %s: %d bytes of glyph data' % (os.path.relpath(OUT_C, ROOT), os.path.relpath(OUT_H, ROOT), total))


if __name__ == '__main__':
    main()
