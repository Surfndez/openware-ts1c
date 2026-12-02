/*
 * The iron charges its supercapacitor from the USB-C input or the dock (charge.c), with the SC8815 set up as the
 * stock firmware sets it up for charging (sc_Init 0xEC98, sc_SetMode 0xED0C: 1S at 4.1 V, IBAT_LIM
 * 3.05 A) except CTRL1, the end of charge judged by IBUS, and VINREG at 40x (100x from a 12 V dock), kept 0.3 V above the
 * supercapacitor within 3.72-4.48 V (charge.c). From any
 * 5 V source: the input current limit is the PD contract's current less 200 mA (pd.c), without a contract what the
 * source advertises on CC (BC_LVL 1, 2, 3 -> 2, 1.5, 3 A); when that changes the charge stops and starts again with the
 * new limit, and while the PD sink waits for the source's caps or negotiates the USB-C charge does not start. When USB-C
 * VBUS reads below 3.5 V in two readings in a row the sink's search for the CC starts over (pd_vbus_lost()). USB-C comes before the
 * dock: the dock (its contacts at 4 V or more, and the station's dock word, while valid, not saying out) is the input only
 * while USB-C has no source, through its switch (TMR3
 * PWM on PA2, PB8 pulled low) with PB4 off, at 1 A; otherwise the dock switch stays off (PB8 an output at 1), and the
 * contacts read the station's own voltage. When a source appears on USB-C or goes the charge moves to the other
 * input in the same tick. An "HV dock with a budget" (charge_dock_hv(): the station's dock word says 7 V or more with a
 * budget of 1 A or more, the contacts within 15 % of its voltage) sets the dock's IBUS_LIM to what reaches IBAT_LIM at
 * 4.1 V (9 V: 1546 mA, 12 V: 1171 mA) within the budget, and while heat.c pulses from the node (charge_dock_share())
 * within the budget less HEATER_K_MIN_PERMILLE of the heater's current. Charging writes
 * CTRL0 0x14, without EN_OTG; the converter runs the other way (EN_OTG, 12 V out of VBUS) only when heat.c asks for it with
 * charge_otg(), out of the dock (charge_docked() false and the contacts below 4 V; a running reverse mode is stopped when
 * either becomes true), with the input switch PB4 and the dock switch off, and not within 300 ms after the dock
 * switch was let go. While the input runs the heater node is the input itself
 * (~4.4-4.9 V), which heat.c's reg mode uses to hold a low setpoint (charge_input_on()); the two directions exclude
 * each other and a change waits for the dock switch to let go (300 ms) and for a reading taken in reverse mode (heat.c, 200 ms). Under a PD contract above 5 V there is no reverse mode (charge_otg() waits), and
 * while the dock switch may conduct, the reverse mode runs or its 12 V has not come down, PD is held at 5 V
 * (pd_hv_hold()), and
 * a charge from USB-C at 9 V or more with a limit of 1 A or more (charge_usb_hv()) lets heat.c heat from the node, with
 * the converter stopped for each pulse (charge_heat_pulse()); VINREG is at 100x from a 12 V contract. The heater pins are not touched here. The state, VINREG and the
 * IBUS limit are also read out for the telemetry, :MEAS? (cmd_iron.c). The station builds none of it.
 */

#ifndef CHARGE_H
#define CHARGE_H

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#define HEATER_MOHM     4190u       /* the hot heater, measured on the bench (docs/iron.md 1.7) */
/* PB1 (PWM7) at 100 % lets the heater take this much of V / HEATER_MOHM, 1/1000 (bench, 12 V node: 653 of 2302 mA) */
#define HEATER_K_MIN_PERMILLE 280u

/*
 * Once, after sense_init() (which leaves PSTOP = 1): the input switch PB4 and the dock switch's PA2 outputs at 0, PB8
 * an output at 1 (the dock switch off).
 */
void charge_init(void);

/*
 * Call on every main loop tick after sense_tick(): on every tick, after that tick's measurements, start or stop the charge
 * or move it to the other input, and log every change of state; once a second (tick % 10 == 6) keep the running charge up:
 * STATUS and the end of charge, VINREG after VBAT, the dock's IBUS_LIM.
 */
void charge_tick(uint32_t ticks);

/*
 * Reverse mode (heat.c): true asks for the SC8815 as a 12 V source on VBUS with PB4 = 0 and the dock switch off, taken
 * up on the next charge_tick() with the iron not docked (charge_docked() false and the contacts below 4 V) and the PD
 * contract at most PD_SAFE_MV (a running reverse mode is stopped in the tick any of them turns false), no charge running from the dock and 300 ms gone since the dock
 * switch was let go (until then the request waits); false stops the converter
 * (PSTOP = 1) at once if it runs in that mode, or drops a request still waiting, and
 * charging starts again by itself once the node is down below 5 V, unless it was hot or fail before
 * (those stay). Charging itself is not stopped.
 */
void charge_otg(bool on);

/* True while the converter runs in reverse mode. */
bool charge_otg_active(void);

/*
 * True while the input runs: the state is on or eoc, so PB4 = 1 or the dock switch on and the converter is set up and
 * started. heat.c (reg mode, USB source) uses it to know that the input node is there to pulse from, and that it is
 * gone again.
 */
bool charge_input_on(void);

/*
 * True if the input would start once the reverse mode stops (or now, out of it): the dock able to charge (its contacts powered, the station's word not saying out) or a source on CC,
 * the supercapacitor NTC above 0 and at or below 50 deg C, the state not fail and not hot (or hot but the NTC already
 * below 40 deg C). heat.c checks it before it leaves the reverse mode for the input node.
 */
bool charge_input_can_start(void);

/*
 * The one answer to "is the iron in the dock": the station's word (charge_dock_word_set()) while one has arrived during
 * the current Bluetooth link, else the last reading of the dock contacts (sense.c, every 100 ms), 4 V or more. The word
 * does not drop when the station pauses the dock power; the contacts do. Every decision of heat.c rests on this; the
 * contacts' voltage alone stays in charge.c for "the dock can charge" (with the word) and as the second ban on the reverse mode.
 */
bool charge_docked(void);

/*
 * The station's dock word, written over Bluetooth (`:DOCK`, cmd_iron.c, enum ts1c_dockw): its dock sensor, its PD contract's voltage,
 * the dock's budget (0 and 0 without PD) and whether the station sleeps; forgotten by charge_dock_word_clear() at the
 * link's end.
 */
void charge_dock_word_set(bool in, uint16_t mv, uint16_t budget_ma, bool sleep);
void charge_dock_word_clear(void);

/* A station's word arrived during the current link: the link is the station's, not a phone's. */
bool charge_dock_word_valid(void);

/* The word's voltage and budget; 0 without a word. */
uint16_t charge_dock_word_mv(void);
uint16_t charge_dock_word_budget_ma(void);

/* The station sleeps (the word's sleep); false without a word. */
bool charge_dock_word_sleep(void);

/*
 * An "HV dock with a budget": the charge runs from the dock, the word has come with TS1C_DOCK_HV_MV or more and a budget
 * of 1000 mA or more, and the contacts (sense.c) read within 15 % of the word's voltage. Else the dock's 5 V rules hold.
 */
bool charge_dock_hv(void);

/* The charge runs from the dock, its contacts read TS1C_DOCK_HV_MV or more, but charge_dock_hv() is false: no pulse from the node. */
bool charge_dock_unbudgeted(void);

/*
 * The charge runs from a PD station's 5 V dock (its word says 5000 mV) and started less than 5 s ago: the station may
 * raise the voltage under it (2 s after the power came on, the power left on), and a pulse at the heater's full current
 * would then take ~2.9 A at 12 V on top of the charge and trip the dock. No pulse from the node meanwhile.
 */
bool charge_dock_may_rise(void);

/*
 * heat.c: true while it pulses from the node in a charge_dock_hv() dock. The next second's charge tick sets IBUS_LIM to
 * at most the budget less HEATER_K_MIN_PERMILLE of charge_dock_heater_ma(), so that the heater keeps at least what PB1
 * at 100 % lets through; false: at most the budget.
 */
void charge_dock_share(bool on);

/* IBUS_LIM has been read back with the heater's share left out of it. */
bool charge_dock_share_ready(void);

/* The heater's current from the node at the word's voltage, mA: the word's mV x 1000 / HEATER_MOHM. */
uint32_t charge_dock_heater_ma(void);

/*
 * An "HV USB-C" charge: it runs from USB-C, and the PD contract it started with is TS1C_DOCK_HV_MV or more with a limit
 * (the contract's current less 200 mA) of 1000 mA or more. heat.c then pulses from the node and gates the converter.
 */
bool charge_usb_hv(void);

/* The contract's voltage, mV, and the limit, mA, that charge_usb_hv() rests on: the ones the charge started with. */
uint32_t charge_usb_hv_mv(void);
uint32_t charge_usb_hv_budget_ma(void);

/*
 * heat.c, in an HV USB-C charge: true while a heater pulse runs, PSTOP = 1 so that the converter stands and the node's
 * current is the heater's; false lets PSTOP go to 0 if the charge is on. Callable from an interrupt or with interrupts
 * off; stop() and start() of the charge take PSTOP and the state together, so the interrupt never finds the state on
 * after the converter was stopped for good.
 */
void charge_heat_pulse(bool on);

/* The state for the sense log line: "off", "on", "eoc", "hot", "fail" or "otg". */
const char *charge_state(void);

/* The same state as a code: 0 off, 1 on, 2 eoc, 3 hot, 4 fail, 5 otg. */
uint8_t charge_state_code(void);

/* The input switches and the converter as the pins and TMR3 are now: TS1C_SW_USB, _DOCK, _SC8815, _REVERSE (protocol.h). */
uint32_t charge_switches(void);

/* The VINREG set now, mV; 0 unless the state is on or eoc. */
uint32_t charge_vinreg_mv(void);

/* The IBUS limit set now, mA; 0 unless the state is on or eoc. */
uint32_t charge_ibus_lim_ma(void);

#endif

#endif
