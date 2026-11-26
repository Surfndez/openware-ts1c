/*
 * The iron charges its supercapacitor from the USB-C input (charge.c), with the SC8815 set up as the
 * stock firmware sets it up for charging (sc_Init 0xEC98, sc_SetMode 0xED0C: 1S at 4.1 V, IBAT_LIM
 * 3.05 A) except CTRL1: the end of charge is judged by IBUS (charge.c). From any 5 V source: the input
 * current limit is what the source advertises on CC (FUSB302 BC_LVL 1, 2, 3 -> 0.5, 1.5, 3 A); when
 * that changes the charge stops and starts again with the new limit. The converter only ever charges: CTRL0 is written 0x04,
 * never with EN_OTG, and the heater pins are not touched. The station builds none of it.
 */

#ifndef CHARGE_H
#define CHARGE_H

#if defined(BOARD_IRON)

#include <stdint.h>

/* Once, after sense_init() (which leaves PSTOP = 1): the input switch PB4 an output at 0. */
void charge_init(void);

/*
 * Call on every main loop tick after sense_tick(): once a second, after that second's measurements,
 * start, keep or stop the charge, and log every change.
 */
void charge_tick(uint32_t ticks);

/* The state for the sense log line: "off", "on", "eoc", "hot" or "fail". */
const char *charge_state(void);

#endif

#endif
