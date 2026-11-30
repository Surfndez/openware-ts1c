/*
 * The iron's tail LED (led_iron.c): it shows the supercapacitor's level. The station builds none of it.
 */

#ifndef LED_IRON_H
#define LED_IRON_H

/* PB12 as an output, the LED lit until the first led_poll(). */
void led_init(void);

/* From the main loop: lit or dark by the time in the period and the supercapacitor's level. */
void led_poll(void);

#endif
