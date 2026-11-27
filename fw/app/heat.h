/*
 * Heating the iron (heat.c): a vendor USB request (REQ_HEAT) switches the iron between off, a measurement
 * of the tip resistance and the SC8815 in reverse mode at 12 V; in the reverse mode it also fires one 100 ms
 * heater pulse out of the 12 V node and logs the tip and the SC8815 around it; the reg mode holds the tip at a
 * setpoint up to 400 deg C with the stock's controller and four protections. The reg mode has two power sources:
 * the supercapacitor through the reverse mode at 12 V (the user's setpoint), and the USB input through the charge
 * mode (pulses of ~4.8 W, enough for about 150 deg C: the setpoint is then at most 150 deg C). It starts on the
 * supercapacitor, goes to USB after 30 s with no work while the charge could start, and back when the tip cools 10
 * deg C below the idle setpoint (in hand), the input goes, or a different setpoint arrives. A switch that has not
 * come through in 5 s goes back to the supercapacitor (the input did not start) or stops reg (the reverse mode did
 * not start). Only the source cap has the VBAT, VBUS and no-rise protections. The setpoint also comes over
 * Bluetooth (SetTemperature, ble_iron.c): it starts or changes the reg mode in place and, at 0, turns the heat
 * off; the loss of the link stops the heat whose last command came over Bluetooth. Nothing of it runs until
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
 * HEAT_PULSE is accepted only while the mode is otg, HEAT_REG only with wIndex 1..400 (deg C); anything else STALLs. */
bool heat_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len);

/*
 * A SetTemperature from Bluetooth: 0 turns the heat off, 1..400 (deg C) is a setpoint for reg (started, or changed in
 * place if reg already runs) and makes Bluetooth the owner of the heat; above 400 returns false and changes nothing.
 */
bool heat_ble_setpoint(uint16_t c);

/* The Bluetooth link ended: stops the heat if Bluetooth owns it and a mode is on or pending. */
void heat_ble_link_lost(void);

/* The user's reg setpoint in deg C while reg is the mode or pending, else 0, whichever power source reg is on. */
uint16_t heat_setpoint_c(void);

/* Call on every main loop tick right after charge_tick(): applies a new mode, then the work of the mode. */
void heat_tick(uint32_t ticks);

/* Call on every main loop iteration: the cycle of the reg mode, timed by SysTick; nothing to do in any other mode. */
void heat_poll(void);

#endif

#endif
