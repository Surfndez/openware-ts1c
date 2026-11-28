/*
 * The station's display: an SSD1306 128x64 on SPI0 (oled.c), drawn into a 1 KB framebuffer in RAM and sent
 * to the panel whole by oled_flush(). Station only.
 *
 * The drawing routines are ported to C from GyverOLED (https://github.com/GyverLibs/GyverOLED), the
 * buffered mode of its dot, line, rect, text and drawBitmap, with its 5x7 character map; the licence is
 * in oled.c.
 */

#ifndef OLED_H
#define OLED_H

#if defined(BOARD_STATION)

#include <stdint.h>

#define OLED_WIDTH      128
#define OLED_HEIGHT     64

/* Fill modes of oled_dot() and oled_rect(); oled_rect() also takes OLED_STROKE, the outline. */
#define OLED_CLEAR      0
#define OLED_FILL       1
#define OLED_STROKE     2

/* The frame as the panel takes it: 8 pages of 128 bytes, each byte 8 pixels of a column, the top one in bit 0. */
extern uint8_t oled_fb[OLED_WIDTH * OLED_HEIGHT / 8];

/* Reset the panel, send its init sequence, show the (empty) framebuffer and switch the display on. */
void oled_init(void);

/* Send the whole framebuffer to the panel; blocks about 1.5 ms. */
void oled_flush(void);

/* 0..255. */
void oled_contrast(uint8_t value);

/* The drawing below changes the framebuffer only; coordinates outside the screen are clipped. */
void oled_clear(void);
void oled_dot(int x, int y, uint8_t fill);
void oled_line_h(int y, int x0, int x1, uint8_t fill);
void oled_line_v(int x, int y0, int y1, uint8_t fill);

/* Corners (x0, y0) and (x1, y1) are both inside the rectangle. fill: OLED_FILL, OLED_CLEAR or OLED_STROKE. */
void oled_rect(int x0, int y0, int x1, int y1, uint8_t fill);

/*
 * Text with its top left corner at (x, y), lit pixels on the existing picture: the 5x7 characters of GyverOLED
 * from space to '~' (anything else is '?'), each on a 6 pixel cell, scale 1..4 enlarges the cell by that
 * factor each way. Returns the x just past the text.
 */
int oled_text(int x, int y, const char *s, unsigned scale);

/* The same, inverted: the character pixels are cleared, for dark text on a filled box. */
int oled_text_inv(int x, int y, const char *s, unsigned scale);

/* An 8x8 bitmap at (x, y), lit pixels on the existing picture: 8 column bytes, the top pixel in bit 0 (the icons_8x8 layout). */
void oled_icon(int x, int y, const uint8_t icon[8]);

#endif

#endif
