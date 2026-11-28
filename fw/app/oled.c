/*
 * The station's display, see oled.h: SPI0 and pins, the SSD1306 init, the framebuffer and the drawing.
 *
 * The drawing is ported from GyverOLED, https://github.com/GyverLibs/GyverOLED (src/GyverOLED.h, the
 * buffered mode of dot, fastLineH, fastLineV, rect, print and drawBitmap; src/charMap.h, the 5x7 character
 * map), under its licence:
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

/* The 5x7 characters of GyverOLED from space (0x20) to '~' (0x7E): 5 column bytes each, the top pixel in bit 0. */
static const uint8_t font[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, //   0x20 32
    {0x00, 0x00, 0x6f, 0x00, 0x00}, // ! 0x21 33
    {0x00, 0x07, 0x00, 0x07, 0x00}, // " 0x22 34
    {0x14, 0x7f, 0x14, 0x7f, 0x14}, // # 0x23 35
    {0x8C, 0x92, 0xFF, 0x92, 0x62}, // $ 0x24 36
    {0x23, 0x13, 0x08, 0x64, 0x62}, // % 0x25 37
    {0x36, 0x49, 0x56, 0x20, 0x50}, // & 0x26 38
    {0x00, 0x00, 0x07, 0x00, 0x00}, // ' 0x27 39
    {0x00, 0x1c, 0x22, 0x41, 0x00}, // ( 0x28 40
    {0x00, 0x41, 0x22, 0x1c, 0x00}, // ) 0x29 41
    {0x14, 0x08, 0x3e, 0x08, 0x14}, // * 0x2a 42
    {0x08, 0x08, 0x3e, 0x08, 0x08}, // + 0x2b 43
    {0x00, 0x50, 0x30, 0x00, 0x00}, // , 0x2c 44
    {0x08, 0x08, 0x08, 0x08, 0x08}, // - 0x2d 45
    {0x00, 0x60, 0x60, 0x00, 0x00}, // . 0x2e 46
    {0x20, 0x10, 0x08, 0x04, 0x02}, // / 0x2f 47
    {0x3e, 0x51, 0x49, 0x45, 0x3e}, // 0 0x30 48
    {0x00, 0x42, 0x7f, 0x40, 0x00}, // 1 0x31 49
    {0x42, 0x61, 0x51, 0x49, 0x46}, // 2 0x32 50
    {0x21, 0x41, 0x45, 0x4b, 0x31}, // 3 0x33 51
    {0x18, 0x14, 0x12, 0x7f, 0x10}, // 4 0x34 52
    {0x27, 0x45, 0x45, 0x45, 0x39}, // 5 0x35 53
    {0x3c, 0x4a, 0x49, 0x49, 0x30}, // 6 0x36 54
    {0x01, 0x71, 0x09, 0x05, 0x03}, // 7 0x37 55
    {0x36, 0x49, 0x49, 0x49, 0x36}, // 8 0x38 56
    {0x06, 0x49, 0x49, 0x29, 0x1e}, // 9 0x39 57
    {0x00, 0x36, 0x36, 0x00, 0x00}, // : 0x3a 58
    {0x00, 0x56, 0x36, 0x00, 0x00}, // ; 0x3b 59
    {0x08, 0x14, 0x22, 0x41, 0x00}, // < 0x3c 60
    {0x14, 0x14, 0x14, 0x14, 0x14}, // = 0x3d 61
    {0x00, 0x41, 0x22, 0x14, 0x08}, // > 0x3e 62
    {0x02, 0x01, 0x51, 0x09, 0x06}, // ? 0x3f 63
    {0x3e, 0x41, 0x5d, 0x49, 0x4e}, // @ 0x40 64
    {0x7e, 0x09, 0x09, 0x09, 0x7e}, // A 0x41 65
    {0x7f, 0x49, 0x49, 0x49, 0x36}, // B 0x42 66
    {0x3e, 0x41, 0x41, 0x41, 0x22}, // C 0x43 67
    {0x7f, 0x41, 0x41, 0x41, 0x3e}, // D 0x44 68
    {0x7f, 0x49, 0x49, 0x49, 0x41}, // E 0x45 69
    {0x7f, 0x09, 0x09, 0x09, 0x01}, // F 0x46 70
    {0x3e, 0x41, 0x49, 0x49, 0x7a}, // G 0x47 71
    {0x7f, 0x08, 0x08, 0x08, 0x7f}, // H 0x48 72
    {0x00, 0x41, 0x7f, 0x41, 0x00}, // I 0x49 73
    {0x20, 0x40, 0x41, 0x3f, 0x01}, // J 0x4a 74
    {0x7f, 0x08, 0x14, 0x22, 0x41}, // K 0x4b 75
    {0x7f, 0x40, 0x40, 0x40, 0x40}, // L 0x4c 76
    {0x7f, 0x02, 0x0c, 0x02, 0x7f}, // M 0x4d 77
    {0x7f, 0x04, 0x08, 0x10, 0x7f}, // N 0x4e 78
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, // O 0x4f 79
    {0x7f, 0x09, 0x09, 0x09, 0x06}, // P 0x50 80
    {0x3e, 0x41, 0x51, 0x21, 0x5e}, // Q 0x51 81
    {0x7f, 0x09, 0x19, 0x29, 0x46}, // R 0x52 82
    {0x46, 0x49, 0x49, 0x49, 0x31}, // S 0x53 83
    {0x01, 0x01, 0x7f, 0x01, 0x01}, // T 0x54 84
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, // U 0x55 85
    {0x0f, 0x30, 0x40, 0x30, 0x0f}, // V 0x56 86
    {0x3f, 0x40, 0x30, 0x40, 0x3f}, // W 0x57 87
    {0x63, 0x14, 0x08, 0x14, 0x63}, // X 0x58 88
    {0x07, 0x08, 0x70, 0x08, 0x07}, // Y 0x59 89
    {0x61, 0x51, 0x49, 0x45, 0x43}, // Z 0x5a 90
    {0x00, 0x00, 0x7f, 0x41, 0x00}, // [ 0x5b 91
    {0x02, 0x04, 0x08, 0x10, 0x20}, // \ 0x5c 92
    {0x00, 0x41, 0x7f, 0x00, 0x00}, // ] 0x5d 93
    {0x04, 0x02, 0x01, 0x02, 0x04}, // ^ 0x5e 94
    {0x40, 0x40, 0x40, 0x40, 0x40}, // _ 0x5f 95
    {0x00, 0x00, 0x03, 0x04, 0x00}, // ` 0x60 96
    {0x20, 0x54, 0x54, 0x54, 0x78}, // a 0x61 97
    {0x7f, 0x48, 0x44, 0x44, 0x38}, // b 0x62 98
    {0x38, 0x44, 0x44, 0x44, 0x20}, // c 0x63 99
    {0x38, 0x44, 0x44, 0x48, 0x7f}, // d 0x64 100
    {0x38, 0x54, 0x54, 0x54, 0x18}, // e 0x65 101
    {0x08, 0x7e, 0x09, 0x01, 0x02}, // f 0x66 102
    {0x0c, 0x52, 0x52, 0x52, 0x3e}, // g 0x67 103
    {0x7f, 0x08, 0x04, 0x04, 0x78}, // h 0x68 104
    {0x00, 0x44, 0x7d, 0x40, 0x00}, // i 0x69 105
    {0x20, 0x40, 0x44, 0x3d, 0x00}, // j 0x6a 106
    {0x00, 0x7f, 0x10, 0x28, 0x44}, // k 0x6b 107
    {0x00, 0x41, 0x7f, 0x40, 0x00}, // l 0x6c 108
    {0x7c, 0x04, 0x18, 0x04, 0x78}, // m 0x6d 109
    {0x7c, 0x08, 0x04, 0x04, 0x78}, // n 0x6e 110
    {0x38, 0x44, 0x44, 0x44, 0x38}, // o 0x6f 111
    {0x7c, 0x14, 0x14, 0x14, 0x08}, // p 0x70 112
    {0x08, 0x14, 0x14, 0x18, 0x7c}, // q 0x71 113
    {0x7c, 0x08, 0x04, 0x04, 0x08}, // r 0x72 114
    {0x48, 0x54, 0x54, 0x54, 0x20}, // s 0x73 115
    {0x04, 0x3f, 0x44, 0x40, 0x20}, // t 0x74 116
    {0x3c, 0x40, 0x40, 0x20, 0x7c}, // u 0x75 117
    {0x1c, 0x20, 0x40, 0x20, 0x1c}, // v 0x76 118
    {0x3c, 0x40, 0x30, 0x40, 0x3c}, // w 0x77 119
    {0x44, 0x28, 0x10, 0x28, 0x44}, // x 0x78 120
    {0x0c, 0x50, 0x50, 0x50, 0x3c}, // y 0x79 121
    {0x44, 0x64, 0x54, 0x4c, 0x44}, // z 0x7a 122
    {0x00, 0x08, 0x36, 0x41, 0x41}, // { 0x7b 123
    {0x00, 0x00, 0x7f, 0x00, 0x00}, // | 0x7c 124
    {0x41, 0x41, 0x36, 0x08, 0x00}, // } 0x7d 125
    {0x04, 0x02, 0x04, 0x08, 0x04}, // ~ 0x7e 126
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

/* One byte of a column, page 0-7, column 0-127; a byte outside the screen is dropped. */
static void write_data(int x, int page, uint8_t data, bool clear)
{
    if (x < 0 || x >= OLED_WIDTH || page < 0 || page >= PAGES) {
        return;
    }
    if (clear) {
        oled_fb[page * OLED_WIDTH + x] &= (uint8_t)~data;
    } else {
        oled_fb[page * OLED_WIDTH + x] |= data;
    }
}

void oled_clear(void)
{
    for (unsigned i = 0; i < sizeof(oled_fb); i++) {
        oled_fb[i] = 0;
    }
}

void oled_dot(int x, int y, uint8_t fill)
{
    if (x < 0 || x >= OLED_WIDTH || y < 0 || y >= OLED_HEIGHT) {
        return;
    }
    if (fill) {
        oled_fb[(y >> 3) * OLED_WIDTH + x] |= (uint8_t)(1u << (y & 7));
    } else {
        oled_fb[(y >> 3) * OLED_WIDTH + x] &= (uint8_t)~(1u << (y & 7));
    }
}

static void swap(int *a, int *b)
{
    int t = *a;

    *a = *b;
    *b = t;
}

void oled_line_h(int y, int x0, int x1, uint8_t fill)
{
    if (x0 > x1) {
        swap(&x0, &x1);
    }
    for (int x = x0; x <= x1; x++) {
        oled_dot(x, y, fill);
    }
}

void oled_line_v(int x, int y0, int y1, uint8_t fill)
{
    if (y0 > y1) {
        swap(&y0, &y1);
    }
    for (int y = y0; y <= y1; y++) {
        oled_dot(x, y, fill);
    }
}

void oled_rect(int x0, int y0, int x1, int y1, uint8_t fill)
{
    if (x0 > x1) {
        swap(&x0, &x1);
    }
    if (y0 > y1) {
        swap(&y0, &y1);
    }
    if (fill == OLED_STROKE) {
        oled_line_h(y0, x0 + 1, x1 - 1, 1);
        oled_line_h(y1, x0 + 1, x1 - 1, 1);
        oled_line_v(x0, y0, y1, 1);
        oled_line_v(x1, y0, y1, 1);
        return;
    }
    if (y1 < 0 || y0 >= OLED_HEIGHT) {
        return;
    }
    y0 = y0 < 0 ? 0 : y0;
    y1 = y1 >= OLED_HEIGHT ? OLED_HEIGHT - 1 : y1;
    /* Whole bytes of each column at once: in the first and last page only the rows of the rectangle. */
    for (int x = x0; x <= x1; x++) {
        for (int page = y0 >> 3; page <= y1 >> 3; page++) {
            unsigned top = page == (y0 >> 3) ? (unsigned)(y0 & 7) : 0u;
            unsigned bottom = page == (y1 >> 3) ? (unsigned)(y1 & 7) : 7u;

            write_data(x, page, (uint8_t)((0xFFu << top) & (0xFFu >> (7u - bottom))), fill == OLED_CLEAR);
        }
    }
}

/* nbytes bytes (the first lowest) of one column starting at row y, which need not be on a page boundary; lit, or cleared. */
static void put_column(int x, int y, uint32_t bits, unsigned nbytes, bool clear)
{
    unsigned shift = (unsigned)y & 7u;
    int page = y >> 3;
    uint8_t prev = 0;

    for (unsigned j = 0; j < nbytes; j++) {
        uint8_t data = (uint8_t)(bits >> (8u * j));

        write_data(x, page + (int)j, (uint8_t)((prev >> (8u - shift)) | (data << shift)), clear);
        prev = data;
    }
    if (shift != 0) {
        write_data(x, page + (int)nbytes, (uint8_t)(prev >> (8u - shift)), clear);
    }
}

static int draw_text(int x, int y, const char *s, unsigned scale, bool clear)
{
    for (; *s != '\0'; s++) {
        unsigned c = (uint8_t)*s;
        const uint8_t *glyph = font[(c < 0x20 || c > 0x7E ? '?' : c) - 0x20];

        for (unsigned col = 0; col < 6; col++) {        /* 5 columns of the character and one blank */
            uint8_t bits = col < 5 ? glyph[col] : 0;
            uint32_t big = 0;

            for (unsigned i = 0; i < 8; i++) {          /* every pixel of the column becomes scale pixels */
                for (unsigned j = 0; j < scale; j++) {
                    if (bits & (1u << i)) {
                        big |= 1u << (i * scale + j);
                    }
                }
            }
            for (unsigned k = 0; k < scale; k++) {
                put_column(x++, y, big, scale, clear);
            }
        }
    }
    return x;
}

int oled_text(int x, int y, const char *s, unsigned scale)
{
    return draw_text(x, y, s, scale, false);
}

int oled_text_inv(int x, int y, const char *s, unsigned scale)
{
    return draw_text(x, y, s, scale, true);
}

void oled_icon(int x, int y, const uint8_t icon[8])
{
    for (unsigned col = 0; col < 8; col++) {
        put_column(x + (int)col, y, icon[col], 1, false);
    }
}

#endif
