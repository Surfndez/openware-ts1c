/*
 * Heating the iron (heat.c): a vendor USB request (REQ_HEAT) switches the iron between off, a measurement
 * of the tip resistance and the SC8815 in reverse mode at 6 V; in the reverse mode it also fires one 100 ms
 * heater pulse out of the 6 V node and logs the tip and the SC8815 around it. Nothing of it runs until
 * commanded; off stops the reverse mode, a pending pulse and the readings after one at once; a pulse
 * already running ends by itself first (charging goes on). The station builds none of it.
 */

#ifndef HEAT_H
#define HEAT_H

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "../common/usb.h"

/* usb_config.extra_out: REQ_HEAT with no data and wValue HEAT_OFF, HEAT_RTIP, HEAT_OTG or HEAT_PULSE;
 * HEAT_PULSE is accepted only while the mode is otg; anything else STALLs. */
bool heat_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len);

/* Call on every main loop tick right after charge_tick(): applies a new mode, then the work of the mode. */
void heat_tick(uint32_t ticks);

#endif

#endif
