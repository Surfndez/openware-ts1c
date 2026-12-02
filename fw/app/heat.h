/*
 * Heating the iron (heat.c): a text command (:HEAT:MODE, cmd_iron.c) switches the iron between off, a measurement
 * of the tip resistance and the SC8815 in reverse mode at 12 V; in the reverse mode it also fires one 100 ms
 * heater pulse out of the 12 V node and logs the tip and the SC8815 around it; the reg mode holds the tip at a
 * setpoint up to 400 deg C with its controller and four protections. The reg mode has two power sources:
 * the supercapacitor through the reverse mode at 12 V (the user's setpoint, or the boost one while the handle's button
 * is held out of the dock and the charge is not low: read below 2.98 V on the supercapacitor, no boost until a charge),
 * and the USB input through the charge
 * mode (pulses of ~4.8 W, enough for about 150 deg C: the setpoint is then at most 150 deg C). It starts on the
 * supercapacitor and decides the source in one place: USB while the iron is docked (charge_docked(): the station's word
 * over Bluetooth, else the dock contacts' voltage), with a USB-C source that can give 9-12 V, or in the rest, the
 * supercapacitor otherwise. The rest is the user's: a phone's start over Bluetooth sets it, a start by the station, over
 * USB or by the button clears it, a short press of the handle's button with reg running toggles it (out of the dock, on a 5 V source,
 * with no station linked), and
 * leaving the dock clears it; nothing in the tip's temperature or the time decides it. A switch that has not
 * come through in 5 s goes back to the supercapacitor (the input did not start, the rest is cleared) or stops reg (the
 * reverse mode did not start, or the dock's input did not start). Only the source cap has the VBAT, VBUS and no-rise
 * protections. In the dock reg runs only from the input that charges (USB-C or the dock), at most 150 deg C: it goes
 * there at once, and an input going off or the dock coming back during a switch to the supercapacitor takes it back to
 * the input; lifted out, it goes to the supercapacitor at the user's setpoint (the boost one while the button is held
 * and the charge is not low),
 * also while USB-C still charges. Out of the dock three short presses of the button turn the heat off, a single one
 * with the heat off starts reg at the last setpoint; with the station linked (charge_dock_word_valid()) a single press and
 * the three do nothing; heat_init() sets the button's pin up. TS1C_SET_OFF_S after the start of reg, the lift
 * or the last press of the button, not counting the time in the dock with the station linked, the heat is turned off; the setpoint in the dock is at most the preheat
 * setting. The setpoint also comes over
 * Bluetooth (:TEMP, cmd_iron.c): it starts or changes the reg mode in place and, at 0, turns the heat
 * off; the loss of the link stops the heat whose last command came over Bluetooth. :HEAT ON, :HEAT:REST and
 * :HEAT:BOOST do over Bluetooth what the button does. Nothing of it runs until
 * commanded; off stops the reverse mode, a pending pulse, the reg mode and the readings after a pulse at
 * once; a pulse of the pulse request already running ends by itself first (charging goes on). Its mode,
 * source, pulse, duty, power and tip resistance are also read out for the telemetry, :MEAS? (heat_telemetry(),
 * cmd_iron.c). The station builds none of it.
 */

#ifndef HEAT_H
#define HEAT_H

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

/* What :HEAT:MODE asks for; the telemetry's HEAT_MODE is the mode on, never HEAT_PULSE (a pulse in otg). */
enum heat_mode {
    HEAT_OFF,                       /* reverse mode stopped, current source off; charging goes on */
    HEAT_RTIP,                      /* measure the tip resistance once a second */
    HEAT_OTG,                       /* SC8815 in reverse mode, 12 V out of VBUS */
    HEAT_PULSE,                     /* one 100 ms heater pulse from the 12 V of the reverse mode; only in it */
    HEAT_REG,                       /* hold the tip at a setpoint, 1..HEAT_REG_MAX_C deg C */
};
#define HEAT_REG_MAX_C      400     /* the ceiling of the reg setpoint, deg C (heat.c gives no pulse from 10 above it) */

/*
 * :HEAT:MODE: the mode m (reg at c deg C, 1..HEAT_REG_MAX_C), applied at the next tick, off at once; false, nothing
 * changed, for HEAT_PULSE while the mode is not otg. ble as for heat_cmd_*() below: but PULSE, a mode over Bluetooth
 * stops at its link's loss, one over USB does not.
 */
bool heat_mode_request(enum heat_mode m, uint16_t c, bool ble);

/*
 * :SYST:KEY BTN: the handle's button held down, whatever its pin reads, for ms (0: until it is given back), or with down
 * false given back to its pin; button_poll() takes it as a finger on the button. Held over Bluetooth (ble), the
 * link's loss gives it back (heat_ble_link_lost()).
 */
void heat_button_force(bool down, uint16_t ms, bool ble);

/*
 * The commands for the heat (cmd_iron.c), ble true for one over Bluetooth, false over USB: the transport goes to the
 * log, and a command over Bluetooth makes it the owner of the heat (its link loss stops it, heat_ble_link_lost()),
 * one over USB takes the heat from it.
 *
 * :TEMP: 0 turns the heat off, 1..400 (deg C) is a setpoint for reg (started, or changed in place if reg already runs;
 * a start over Bluetooth with no station's dock word in the link is the rest, as a phone's, otherwise work); above 400
 * returns false and changes nothing.
 */
bool heat_cmd_setpoint(uint16_t c, bool ble);

/*
 * :HEAT ON: what a single short press of the handle's button does with the heat off, reg at the last setpoint known,
 * in work (not the rest). Nothing if a mode is on or pending; false (logged) without a setpoint known since the reset.
 * Restarts the off timer, as a press does.
 */
bool heat_cmd_on(bool ble);

/*
 * :HEAT:REST ON or OFF: the rest or work, as a single short press of the button toggles them, with reg running, out of
 * the dock and no USB-C source above 5 V; false (logged) otherwise. Restarts the off timer.
 */
bool heat_cmd_rest(bool on, bool ble);

/*
 * :HEAT:BOOST ON or OFF: the button taken as held, past a tap, while on (the boost), until OFF or, if the ON came over
 * Bluetooth, the link's loss. Restarts the off timer.
 */
void heat_cmd_boost(bool on, bool ble);

/*
 * The Bluetooth link ended: gives the button held down by :SYST:KEY BTN over it back to its pin, lets go of a boost held
 * by :HEAT:BOOST ON over it, stops the heat if Bluetooth owns it and a mode is on or pending.
 */
void heat_ble_link_lost(void);

/* A mode is on or pending: :HEAT? (heat_cmd_setpoint(0, ...) turns any off). */
bool heat_on(void);

/* A setting of enum ts1c_set, in RAM, factory values after a reset. */
uint16_t heat_setting(enum ts1c_set which);
void heat_setting_set(enum ts1c_set which, uint16_t value);

/* The user's reg setpoint in deg C while reg is the mode or pending, else 0, whichever power source reg is on. */
uint16_t heat_setpoint_c(void);

/*
 * Where the reg mode's pulses come from; the TO_ states are the few hundred ms of switching (to cap 300 ms, 500 ms out
 * of the dock; to usb until the node is down), with no measurement and no pulse
 * (a pulse running when the switch to cap begins is cut).
 */
enum heat_src { HEAT_SRC_CAP, HEAT_SRC_TO_USB, HEAT_SRC_USB, HEAT_SRC_TO_CAP };

/* What the telemetry, :MEAS?, carries of the heat (cmd_iron.c). Every field but mode and tip_mohm is 0 unless reg runs. */
struct heat_tel {
    uint8_t  mode;                  /* HEAT_OFF, HEAT_RTIP, HEAT_OTG or HEAT_REG (a pending request is not yet the mode) */
    uint8_t  src;                   /* reg's power source, enum heat_src */
    uint16_t reg_sp_c;              /* the setpoint the controller works to now, deg C (on USB at most the rest one) */
    uint32_t pulse_us;              /* the last pulse length, us */
    uint32_t duty_permille;         /* heater on-time over the last full second, per mille */
    uint32_t power_dw;              /* estimated heater power, 0.1 W */
    uint32_t tip_mohm;              /* the last tip resistance measured by rtip since the reset, mOhm; 0 if none */
    bool     heater_on;             /* a heater pulse is on now: TMR0 PWM on PA3 runs */
};

/* Fills t with the values above. */
void heat_telemetry(struct heat_tel *t);

/* Call once at start: PA0, the handle button, as an input with the pull-up; the heat pins stay untouched. */
void heat_init(void);

/* Call on every main loop tick right after charge_tick(): applies a new mode, then the work of the mode. */
void heat_tick(uint32_t ticks);

/* Call on every main loop iteration: the cycle of the reg mode, timed by SysTick; nothing to do in any other mode. */
void heat_poll(void);

#endif

#endif
