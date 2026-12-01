/*
 * The station's buzzer: PB19, driven by TMR0 remapped to that pin as the stock firmware does (docs/station.md). Beeps
 * of 100 ms with 100 ms between them, started by the user interface for the events its menu items switch (ui_station.c).
 * Station only.
 */

#ifndef BUZZER_STATION_H
#define BUZZER_STATION_H

#if defined(BOARD_STATION)

#include <stdint.h>

/* The pin and the timer, silent. */
void buzzer_init(void);

/* Count beeps from the next tick of buzzer_poll(), without waiting; a request in progress is replaced. */
void buzzer_beep(unsigned count);

/* From the main loop at every pass; now_ms is the time in milliseconds, in steps no finer than a beep. */
void buzzer_poll(uint32_t now_ms);

#endif

#endif
