/*
 * The station's display: an SSD1306 128x64 on SPI0 (oled.c), drawn into a 1 KB framebuffer in RAM and sent
 * to the panel whole by oled_flush(). Station only.
 *
 * The drawing: pixels, lines, rectangles, fills, dithers, small bitmaps and text in the fonts of fonts.h. The pixel,
 * line and rectangle routines are ported to C from GyverOLED (https://github.com/GyverLibs/GyverOLED), the buffered
 * mode of its dot, fastLineH, fastLineV and rect; the licence is in oled.c.
 */

#ifndef OLED_H
#define OLED_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "fonts.h"

#define OLED_WIDTH      128
#define OLED_HEIGHT     64

/* Colours of the drawing: cleared, lit, inverted; oled_rect() also takes OLED_STROKE, the outline. */
#define OLED_CLEAR      0
#define OLED_FILL       1
#define OLED_XOR        2
#define OLED_STROKE     3

/* Text: where x is (the left edge, the right edge of the ink, its middle) and what sits at y (the top of the digits or of the capitals). */
enum oled_align { OLED_LEFT, OLED_RIGHT, OLED_MID };
enum oled_top { OLED_TOP_DIGIT, OLED_TOP_CAP };

/* A small bitmap: h rows of w <= 16 pixels, bit i of a row is its column i. */
struct oled_icon {
    uint8_t w, h;
    const uint16_t *rows;
};

/* The frame as the panel takes it: 8 pages of 128 bytes, each byte 8 pixels of a column, the top one in bit 0. */
extern uint8_t oled_fb[OLED_WIDTH * OLED_HEIGHT / 8];

/* While true, lit pixels are drawn only where x + y is even: a shape drawn dotted. Clearing is not affected. */
extern bool oled_dotted;

/* Reset the panel, send its init sequence, show the (empty) framebuffer and switch the display on. */
void oled_init(void);

/* Send the whole framebuffer to the panel; blocks about 1.5 ms. */
void oled_flush(void);

/* 0..255. */
void oled_contrast(uint8_t value);

/* The panel on or off (the framebuffer and the contrast stay); a flush while it is off still writes the frame. */
void oled_display(bool on);

/* The drawing below changes the framebuffer only; coordinates outside the screen are clipped. */
void oled_clear(void);
void oled_dot(int x, int y, uint8_t colour);
void oled_line_h(int y, int x0, int x1, uint8_t colour);
void oled_line_v(int x, int y0, int y1, uint8_t colour);

/* Dashed: runs of dash pixels drawn and left out by turns, counted from x (or y) 0, the first run drawn. */
void oled_line_h_dashed(int y, int x0, int x1, int dash);
void oled_line_v_dashed(int x, int y0, int y1, int dash);

/* Every step-th pixel of the row y from x0 to x1, those with x a multiple of step. */
void oled_dots_h(int x0, int x1, int y, int step);

/* Any direction, both ends included (Bresenham). */
void oled_line(int x0, int y0, int x1, int y1, uint8_t colour);

/* Corners (x0, y0) and (x1, y1) are both inside the rectangle. colour: OLED_FILL, OLED_CLEAR, OLED_XOR or OLED_STROKE. */
void oled_rect(int x0, int y0, int x1, int y1, uint8_t colour);

/* The outline without its four corner pixels. */
void oled_rrect(int x0, int y0, int x1, int y1);

/* Lights the pixels with x + y even: a 50 % dither. */
void oled_checker(int x0, int y0, int x1, int y1);

/* Clears the pixels with x + y odd: whatever is drawn there looks dim. */
void oled_dither(int x0, int y0, int x1, int y1);

/* The bitmap's lit pixels with its top left at (x, y), in colour (OLED_FILL or OLED_CLEAR). */
void oled_bitmap(int x, int y, const struct oled_icon *icon, uint8_t colour);

/* Ink width of s: from the pen start to the right edge of the last glyph's ink. */
int oled_text_width(const struct font *font, const char *s);

/*
 * s in font, lit, placed by align and top (see above). Returns the pen position after the text. A character the font
 * does not have is skipped.
 */
int oled_text(const struct font *font, int x, int y, const char *s, enum oled_align align, enum oled_top top);

/*
 * s as oled_text() draws it, turned 90 degrees counter-clockwise: it reads from the bottom up, the top of the letters
 * (by top) at column x, the ink to the right of it. align places it along the column at row y: OLED_LEFT starts it at y
 * going up, OLED_RIGHT ends it at y, OLED_MID centres it on y.
 */
void oled_text_up(const struct font *font, int x, int y, const char *s, enum oled_align align, enum oled_top top);

/*
 * Clears the pixels within 2 px of the ink of s placed as oled_text() places it (the text itself too), so that the text
 * drawn there next stands clear of what is under it. Up to 60 px of text is taken; the rest is left alone.
 */
void oled_text_clear_around(const struct font *font, int x, int y, const char *s, enum oled_align align, enum oled_top top);

#endif

#endif
