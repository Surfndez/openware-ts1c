/*
 * The station's display, see oled.h: SPI0 and pins, the SSD1306 init, the framebuffer and the drawing.
 *
 * The pixel, line and rectangle routines are ported from GyverOLED, https://github.com/GyverLibs/GyverOLED
 * (src/GyverOLED.h, the buffered mode of dot, fastLineH, fastLineV and rect), under its licence:
 *
 *   MIT License
 *
 *   Copyright (c) 2021 AlexGyver
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy
 *   of this software and associated documentation files (the "Software"), to deal
 *   in the Software without restriction, including without limitation the rights
 *   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 *   copies of the Software, and to permit persons to whom the Software is
 *   furnished to do so, subject to the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included in all
 *   copies or substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 *   SOFTWARE.
 *
 * The panel side follows the stock firmware (docs/station.md 3.2): SPI0 master at 8 MHz, mode 0, MOSI only,
 * the byte sent as SPI0_MasterSendByte 0xFF58 does, and the same pins and commands.
 */

#if defined(BOARD_STATION)

#include "oled.h"
#include "../common/board.h"

#define PIN_RES         (1u << 12)      /* PA12: reset, low resets the panel */
#define PIN_SCK         (1u << 13)      /* PA13: SPI0 SCK */
#define PIN_MOSI        (1u << 14)      /* PA14: SPI0 MOSI */
#define PIN_DC          (1u << 17)      /* PB17: 0 = command, 1 = data */
#define PIN_CS          (1u << 18)      /* PB18: chip select, low = selected */
/*
 * DC and CS are set through byte 2 of port B (PB16..PB23): a read-modify-write of all of R32_PB_OUT could write back
 * PB9 that the station's over-current interrupt has just cleared (dock_station.c).
 */
#define PB_BYTE2(pins)  ((uint8_t)((pins) >> 16))

#define SPI_DIV         4u              /* 32 MHz / 4 = 8 MHz */
#define RES_LOW_MS      2u
#define CS_HOLD_SPINS   7u              /* about 3 us at 32 MHz (14 cycles an iteration), as the stock firmware waits after a byte */

#define PAGES           (OLED_HEIGHT / 8)

uint8_t oled_fb[OLED_WIDTH * PAGES];

/* The init sequence of the stock firmware (oled_init_ssd1306 0xE354), the display on is separate. */
static const uint8_t init_cmds[] = {
    0xAE, 0x00, 0x10, 0x40, 0x81, 0xFF, 0xA1, 0xC8, 0xA6, 0xA8, 0x3F, 0xD3, 0x00, 0xD5, 0x80,
    0xD9, 0xF1, 0xDA, 0x12, 0xDB, 0x40, 0x20, 0x00, 0x8D, 0x14, 0xA4, 0xA6,
};

static void spin_cs(void)
{
    for (volatile unsigned n = CS_HOLD_SPINS; n != 0; n--) {
    }
}

static void spi_byte(uint8_t b)
{
    R8_SPI0_BUFFER = b;
    while (!(R8_SPI0_INT_FLAG & RB_SPI_FREE)) {
    }
}

static void command(uint8_t c)
{
    R32_PB_CLR = PIN_DC | PIN_CS;
    spi_byte(c);
    spin_cs();
    R8_PB_OUT_2 |= PB_BYTE2(PIN_CS);
}

void oled_flush(void)
{
    static const uint8_t window[] = { 0x21, 0x00, 0x7F, 0x22, 0x00, 0x07 };    /* columns 0-127, pages 0-7 */

    for (unsigned i = 0; i < sizeof(window); i++) {
        command(window[i]);
    }
    R8_PB_OUT_2 |= PB_BYTE2(PIN_DC);
    R32_PB_CLR = PIN_CS;
    for (unsigned i = 0; i < sizeof(oled_fb); i++) {
        spi_byte(oled_fb[i]);
    }
    spin_cs();
    R8_PB_OUT_2 |= PB_BYTE2(PIN_CS);
}

void oled_contrast(uint8_t value)
{
    command(0x81);
    command(value);
}

void oled_display(bool on)
{
    command(on ? 0xAFu : 0xAEu);
}

void oled_init(void)
{
    /* Idle levels first, then outputs at 20 mA as the stock firmware drives them. */
    R32_PA_OUT |= PIN_RES | PIN_SCK | PIN_MOSI;
    R8_PB_OUT_2 |= PB_BYTE2(PIN_DC | PIN_CS);
    R32_PA_DIR |= PIN_RES | PIN_SCK | PIN_MOSI;
    R32_PB_DIR |= PIN_DC | PIN_CS;
    R32_PA_PD_DRV |= PIN_RES | PIN_SCK | PIN_MOSI;
    R32_PB_PD_DRV |= PIN_DC | PIN_CS;

    /* SPI0_MasterDefInit 0xFF34: master, mode 0, MSB first, no DMA, SCK and MOSI driven. */
    R8_SPI0_CLOCK_DIV = SPI_DIV;
    R8_SPI0_CTRL_MOD = RB_SPI_ALL_CLEAR;
    R8_SPI0_CTRL_MOD = RB_SPI_MOSI_OE | RB_SPI_SCK_OE;
    R8_SPI0_CTRL_CFG |= RB_SPI_AUTO_IF;
    R8_SPI0_CTRL_CFG &= ~RB_SPI_DMA_ENABLE;

    R32_PA_CLR = PIN_RES;
    spin_ms(RES_LOW_MS);
    R32_PA_OUT |= PIN_RES;

    for (unsigned i = 0; i < sizeof(init_cmds); i++) {
        command(init_cmds[i]);
    }
    oled_flush();                   /* the panel's own RAM is random until now */
    command(0x8D);
    command(0x14);
    command(0xAF);
}

void oled_clear(void)
{
    for (unsigned i = 0; i < sizeof(oled_fb); i++) {
        oled_fb[i] = 0;
    }
}

bool oled_dotted;

void oled_dot(int x, int y, uint8_t colour)
{
    if (x < 0 || x >= OLED_WIDTH || y < 0 || y >= OLED_HEIGHT) {
        return;
    }
    uint8_t *byte = &oled_fb[(y >> 3) * OLED_WIDTH + x];
    uint8_t bit = (uint8_t)(1u << (y & 7));

    if (colour == OLED_CLEAR) {
        *byte &= (uint8_t)~bit;
    } else if (colour == OLED_XOR) {
        *byte ^= bit;
    } else if (!oled_dotted || ((x + y) & 1) == 0) {
        *byte |= bit;
    }
}

static void swap(int *a, int *b)
{
    int t = *a;

    *a = *b;
    *b = t;
}

void oled_line_h(int y, int x0, int x1, uint8_t colour)
{
    if (x0 > x1) {
        swap(&x0, &x1);
    }
    for (int x = x0; x <= x1; x++) {
        oled_dot(x, y, colour);
    }
}

void oled_line_v(int x, int y0, int y1, uint8_t colour)
{
    if (y0 > y1) {
        swap(&y0, &y1);
    }
    for (int y = y0; y <= y1; y++) {
        oled_dot(x, y, colour);
    }
}

void oled_line_h_dashed(int y, int x0, int x1, int dash)
{
    if (x0 > x1) {
        swap(&x0, &x1);
    }
    for (int x = x0; x <= x1; x++) {
        if ((x / dash) % 2 == 0) {
            oled_dot(x, y, OLED_FILL);
        }
    }
}

void oled_line_v_dashed(int x, int y0, int y1, int dash)
{
    if (y0 > y1) {
        swap(&y0, &y1);
    }
    for (int y = y0; y <= y1; y++) {
        if ((y / dash) % 2 == 0) {
            oled_dot(x, y, OLED_FILL);
        }
    }
}

void oled_dots_h(int x0, int x1, int y, int step)
{
    for (int x = x0; x <= x1; x++) {
        if (x % step == 0) {
            oled_dot(x, y, OLED_FILL);
        }
    }
}

void oled_line(int x0, int y0, int x1, int y1, uint8_t colour)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        oled_dot(x0, y0, colour);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;

        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void oled_rect(int x0, int y0, int x1, int y1, uint8_t colour)
{
    if (x0 > x1) {
        swap(&x0, &x1);
    }
    if (y0 > y1) {
        swap(&y0, &y1);
    }
    if (colour == OLED_STROKE) {
        oled_line_h(y0, x0 + 1, x1 - 1, OLED_FILL);
        oled_line_h(y1, x0 + 1, x1 - 1, OLED_FILL);
        oled_line_v(x0, y0, y1, OLED_FILL);
        oled_line_v(x1, y0, y1, OLED_FILL);
        return;
    }
    for (int y = y0; y <= y1; y++) {
        oled_line_h(y, x0, x1, colour);
    }
}

void oled_rrect(int x0, int y0, int x1, int y1)
{
    oled_line_h(y0, x0 + 1, x1 - 1, OLED_FILL);
    oled_line_h(y1, x0 + 1, x1 - 1, OLED_FILL);
    oled_line_v(x0, y0 + 1, y1 - 1, OLED_FILL);
    oled_line_v(x1, y0 + 1, y1 - 1, OLED_FILL);
}

void oled_checker(int x0, int y0, int x1, int y1)
{
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            if (((x + y) & 1) == 0) {
                oled_dot(x, y, OLED_FILL);
            }
        }
    }
}

void oled_dither(int x0, int y0, int x1, int y1)
{
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            if ((x + y) & 1) {
                oled_dot(x, y, OLED_CLEAR);
            }
        }
    }
}

void oled_bitmap(int x, int y, const struct oled_icon *icon, uint8_t colour)
{
    for (unsigned j = 0; j < icon->h; j++) {
        for (unsigned i = 0; i < icon->w; i++) {
            if (icon->rows[j] & (1u << i)) {
                oled_dot(x + (int)i, y + (int)j, colour);
            }
        }
    }
}

static const struct font_glyph *glyph(const struct font *font, char ch)
{
    for (unsigned i = 0; i < font->count; i++) {
        if (font->glyphs[i].ch == ch) {
            return &font->glyphs[i];
        }
    }
    return 0;
}

int oled_text_width(const struct font *font, const char *s)
{
    int x = 0;
    int right = 0;

    for (; *s != '\0'; s++) {
        const struct font_glyph *g = glyph(font, *s);

        if (g == 0) {
            continue;
        }
        if (x + g->xoff + g->w > right) {
            right = x + g->xoff + g->w;
        }
        x += g->adv;
    }
    return right;
}

/* Where s placed by align at x starts. */
static int text_start(const struct font *font, int x, const char *s, enum oled_align align)
{
    if (align == OLED_RIGHT) {
        return x - oled_text_width(font, s) + 1;
    }
    if (align == OLED_MID) {
        return x - oled_text_width(font, s) / 2;
    }
    return x;
}

/* The baseline of text whose top, by top, is at y. */
static int text_base(const struct font *font, int y, enum oled_top top)
{
    return y + (top == OLED_TOP_CAP ? font->cap_h : font->digit_h);
}

int oled_text(const struct font *font, int x, int y, const char *s, enum oled_align align, enum oled_top top)
{
    int base = text_base(font, y, top);

    x = text_start(font, x, s, align);
    for (; *s != '\0'; s++) {
        const struct font_glyph *g = glyph(font, *s);

        if (g == 0) {
            continue;
        }
        const uint8_t *bits = font->bitmap + g->offset;
        int gy = base - g->yoff - g->h;
        unsigned n = 0;

        for (int j = 0; j < g->h; j++) {
            for (int i = 0; i < g->w; i++, n++) {
                if (bits[n >> 3] & (1u << (n & 7))) {
                    oled_dot(x + g->xoff + i, gy + j, OLED_FILL);
                }
            }
        }
        x += g->adv;
    }
    return x;
}

void oled_text_up(const struct font *font, int x, int y, const char *s, enum oled_align align, enum oled_top top)
{
    int base = text_base(font, 0, top);
    int u = text_start(font, 0, s, align);  /* the pen along the text, 0 at row y */

    for (; *s != '\0'; s++) {
        const struct font_glyph *g = glyph(font, *s);

        if (g == 0) {
            continue;
        }
        const uint8_t *bits = font->bitmap + g->offset;
        int gy = base - g->yoff - g->h;
        unsigned n = 0;

        for (int j = 0; j < g->h; j++) {
            for (int i = 0; i < g->w; i++, n++) {
                if (bits[n >> 3] & (1u << (n & 7))) {
                    oled_dot(x + gy + j, y - (u + g->xoff + i), OLED_FILL);
                }
            }
        }
        u += g->adv;
    }
}

#define AROUND_MARGIN   2               /* px cleared around the ink: 2 straight and next to it, 1 two columns away */
#define AROUND_COLS     64              /* the widest text oled_text_clear_around() takes, the margin included */

/* Column c of a mask grown by k rows up and down. */
static uint32_t grow(uint32_t c, int k)
{
    return k == 2 ? c | c << 1 | c >> 1 | c << 2 | c >> 2 : c | c << 1 | c >> 1;
}

void oled_text_clear_around(const struct font *font, int x, int y, const char *s, enum oled_align align, enum oled_top top)
{
    uint32_t ink[AROUND_COLS];          /* bit b of ink[i]: the text's pixel at (x0 + i, y0 + b) */
    int base = text_base(font, y, top);
    int x0 = text_start(font, x, s, align) - AROUND_MARGIN;
    int y0 = base;
    int pen = x0 + AROUND_MARGIN;

    for (const char *c = s; *c != '\0'; c++) {
        const struct font_glyph *g = glyph(font, *c);

        if (g != 0 && base - g->yoff - g->h - AROUND_MARGIN < y0) {
            y0 = base - g->yoff - g->h - AROUND_MARGIN;
        }
    }
    for (int i = 0; i < AROUND_COLS; i++) {
        ink[i] = 0;
    }
    for (; *s != '\0'; s++) {
        const struct font_glyph *g = glyph(font, *s);

        if (g == 0) {
            continue;
        }
        const uint8_t *bits = font->bitmap + g->offset;
        int gy = base - g->yoff - g->h - y0;
        unsigned n = 0;

        for (int j = 0; j < g->h; j++) {
            for (int i = 0; i < g->w; i++, n++) {
                int col = pen + g->xoff + i - x0;

                if ((bits[n >> 3] & (1u << (n & 7))) && col >= 0 && col < AROUND_COLS && gy + j < 32) {
                    ink[col] |= 1u << (gy + j);
                }
            }
        }
        pen += g->adv;
    }
    for (int i = 0; i < AROUND_COLS; i++) {
        int px = x0 + i;
        uint32_t m = grow(ink[i], 2);

        if (px < 0 || px >= OLED_WIDTH) {
            continue;
        }
        m |= i > 0 ? grow(ink[i - 1], 2) : 0;
        m |= i + 1 < AROUND_COLS ? grow(ink[i + 1], 2) : 0;
        m |= i > 1 ? grow(ink[i - 2], 1) : 0;
        m |= i + 2 < AROUND_COLS ? grow(ink[i + 2], 1) : 0;
        for (int page = 0; page < OLED_HEIGHT / 8; page++) {
            int shift = y0 - page * 8;      /* where bit 0 of m falls in this page's byte */
            uint32_t byte = shift >= 8 || shift <= -32 ? 0 : shift >= 0 ? m << shift : m >> -shift;

            oled_fb[page * OLED_WIDTH + px] &= (uint8_t)~byte;
        }
    }
}

#endif
