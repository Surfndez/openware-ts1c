/*
 * Heating the iron (heat.c): a vendor USB request (REQ_HEAT) switches the iron between off, a measurement
 * of the tip resistance and the SC8815 in reverse mode at 6 V; in the reverse mode it also fires one 100 ms
 * heater pulse out of the 6 V node and logs the tip and the SC8815 around it; the reg mode holds the tip at a
 * setpoint up to 150 deg C with the stock's controller and four protections. Nothing of it runs until
 * commanded; off stops the reverse mode, a pending pulse, the reg mode and the readings after a pulse at
 * once; a pulse of the pulse request already running ends by itself first (charging goes on). The
 * station builds none of it.
 */

#ifndef HEAT_H
#define HEAT_H

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "../common/usb.h"

/* usb_config.extra_out: REQ_HEAT with no data and wValue HEAT_OFF, HEAT_RTIP, HEAT_OTG, HEAT_PULSE or HEAT_REG;
 * HEAT_PULSE is accepted only while the mode is otg, HEAT_REG only with wIndex 1..150 (deg C); anything else STALLs. */
bool heat_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len);

/* Call on every main loop tick right after charge_tick(): applies a new mode, then the work of the mode. */
void heat_tick(uint32_t ticks);

/* Call on every main loop iteration: the cycle of the reg mode, timed by SysTick; nothing to do in any other mode. */
void heat_poll(void);

#endif

#endif
