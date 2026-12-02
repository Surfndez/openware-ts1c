/*
 * Steps 1 to 4 of heating, see heat.h. PA3, PA6 and PB1 are held at 0; only a pulse request in otg and the
 * reg mode drive PA3, from TMR0, and only reg's pulses from the node of an HV dock with a budget or of an HV USB-C charge
 * drive PB1, the heater's current limiter, from PWM7 (node_pulse_ok()).
 *   - off: the reverse mode stopped (PSTOP = 1 through charge_otg(false), if it runs) and PB0 = 0,
 *     written by the USB handler or the Bluetooth callback itself; charging goes on as usual.
 *   - rtip: once a second the current source PB0 is switched on (tick 7), PA15 measured with it on
 *     (tick 8), PB0 off and PA15 measured again (tick 9); the tip resistance is the difference, as the
 *     stock's tip_MeasureStep 0x9774 computes it: R = dV x 1000 / 91 / 0.45 x 0.818 Ohm. sense.c reads PA15
 *     on tick 1 only, so it never sees PB0 high.
 *   - otg: the SC8815 as a 12 V source (charge.c), its values logged once a second from the first tick
 *     with a reading taken in it (2 ticks after it started), so that the first line already holds a reading taken in reverse mode.
 *   - pulse (a request in otg, not a mode): one 100 ms heater pulse out of the 12 V node, PA3 driven by TMR0 at
 *     100 kHz, 50 %, as the stock's heat_TMR0_On50 0x585C (timers_Init 0xFDC0, TMR0_PWMInit 0xFD08); PB1
 *     and PA6 stay 0. The node must read at least OTG_VBUS_MIN_MV right before it. The tip, the SC8815
 *     voltages and currents are read before, during and after it; the main loop waits for the pulse and
 *     the 50 ms after it, and the tip is then read 0.1 .. 1.0 s after the pulse.
 *   - reg (heat reg TEMP, or :TEMP over Bluetooth, 1..400 deg C): the SC8815 as in otg (the power source
 *     "cap", see below); once a reading taken in reverse mode exists, heat_poll() cycles without blocking: tip and SC8815 are measured, the controller
 *     (reg_controller(), all in 0.1 deg C) gives a pulse length in 50 us units, up to REG_OUT_MAX (4000, 200 ms), the pulse is PA3 driven by TMR0 as
 *     in a pulse request, and the next measurement comes 45 ms after the pulse (70 ms after a measurement
 *     with no pulse). TMR1 ends every pulse in its interrupt, so it ends even if the main loop stalls. The
 *     mode stops (off) on: no SC8815 answer, no reading in reverse mode REG_SWITCH_MAX_MS after a switch to cap
 *     asked for it, from the source cap only, VBAT < 2600 mV, VBUS < OTG_VBUS_MIN_MV, and from cap and the HV wire
 *     (below) no 5 deg C rise in 2 s of full pulses (on the wire counted at its share of the supercapacitor's power; full
 *     pulses within REG_I_BAND of the setpoint out of the rush do not count). No pulse starts while the tip reads
 *     REG_NO_PULSE_DC (410 deg C, 10 above the highest setpoint) or more; the tip can overshoot past it after the
 *     last pulse. A second after the reset (or, if the tip was not cold then, before the first cycle with nothing
 *     heated since the reset) the thermocouple's zero is moved to the cold junction, as IronOS does: if the tip
 *     reads at most 2 deg C above and 12 deg C below the handle, every tip reading of sense.c is shifted by the
 *     difference until the next reset. While it runs
 *     the tip values of sense.c are the ones measured here. A setpoint for reg while reg is already the mode (or
 *     pending) changes only the setpoint, in place: on cap no restart of the reverse mode, the controller keeps its
 *     state; it does not touch the rest (below).
 *   - reg's power source, reg.src: "cap" (reverse mode at 12 V from the supercapacitor, the setpoint is the user's, or
 *     the boost one while boost_held(), see the setpoint in force below)
 *     or "usb" (charge mode, the pulses come out of the USB node, ~4.4-4.9 V, ~4.8 W per pulse: enough to hold
 *     about 150 deg C and no more; the setpoint is the rest one, the user's but at most REG_IDLE_DC). reg starts in
 *     cap, or in usb when usb is wanted from the start (below).
 *   - the rest: out of the dock on a 5 V source the iron may be held at the rest setpoint on usb, charging the
 *     supercapacitor; `rest` says so. Nothing in the tip's behaviour decides it, only the user: a start over Bluetooth
 *     (:TEMP starting reg) from a phone sets it, one from the station (a dock word in this link:
 *     charge_dock_word_valid()), by :HEAT:MODE REG, by the button or by :HEAT ON clears it, a short press
 *     of the handle's button with reg running and no station linked toggles it (rest to work: the user's setpoint from the supercapacitor),
 *     :HEAT:REST sets it as such a press would, and leaving the dock clears it. A setpoint written while reg runs leaves it as it is.
 *   - one source decision, reg_tick(): usb is wanted while the iron is docked (charge_docked(): the station's word
 *     over Bluetooth, else the contacts' voltage), with a USB-C source that can give 9-12 V by the rule by power
 *     (pd_source_power_hv()), or in the rest; else cap. cap -> usb: wanted, no pulse runs (docked: a running one is cut), and
 *     out of the dock the input could start (charge_input_can_start(): the dock or a source on CC, the NTC in range, not hot
 *     or failed; if it could not, the rest is cleared and reg stays on cap); charge_otg(false), and once charge_input_on()
 *     the cycling resumes from usb; if the input is not on REG_SWITCH_MAX_MS after, back to cap (docked: reg stops), the rest
 *     cleared. usb -> cap: usb is no longer wanted (the button, leaving the dock), or the input is gone (charge_input_on()
 *     false: source gone, hot, fail; docked: back to usb; out of the dock the rest is cleared); a running pulse is cut,
 *     charge_otg(true), and once a reading taken in reverse mode after that exists the cycling resumes from cap at the user's
 *     setpoint (the boost one while boost_held()); with none REG_SWITCH_MAX_MS after, reg stops. Every
 *     resume resets the controller, closes the no-rise window and restarts the timing, and takes no new
 *     cold-junction zero. Each switch is logged. off from any of these states just stops: charge_otg(false) is
 *     harmless when the converter is not in reverse mode.
 *   - reg in the dock or at a source above 5 V: no reverse mode there (charge.c stops it and holds a request for it until
 *     the iron is out). There, and in the rest with a charge running or able to start, reg asks for no reverse mode at its start (only
 *     a first cycle on cap does, reg_otg_asked): the first cycle comes 300 ms after the mode was applied and goes to usb
 *     at once, and so does cap in the dock; usb is whichever input charges, USB-C or the dock. The input going
 *     off on usb (a running pulse cut) and the dock coming back while switching to cap lead to the switch to usb. The
 *     station pauses the dock power now and then (2.5 s after docking, 2 s after an over-current): the word does not follow
 *     it, so while the link holds the iron stays docked through the pause. A station reset drops the link (~1 s supervision
 *     timeout): the word is forgotten, the contacts decide, and its ~4 s power pause is a lift.
 *   - the off timer: TS1C_SET_OFF_S (not 0) seconds after the start of reg, the lift out of the dock or the last press of
 *     the handle's button, whichever is latest, the heat is turned off (on_ticks, 100 ms ticks); the time in the dock with
 *     the station linked does not count, the station's sleep turns the heat off there; a press with no station linked
 *     starts reg again.
 *   - the button (PA0, or held down by :SYST:KEY BTN, button.forced; button_poll(); held past a tap by
 *     :HEAT:BOOST ON, button.commanded, which is no press): held out of the dock
 *     past BUTTON_TAP_TICKS, the setpoint is TS1C_SET_BOOST_C (a tap
 *     gives no boost pulse; nor does a hold while the charge is low); out of the dock three
 *     short presses in a row turn the heat off. With the station linked (charge_dock_word_valid()) a single press and
 *     the three do nothing: the station controls the heat; the hold and the off timer's restart stay. A single tap (shorter than BUTTON_TAP_TICKS; with the heat off any short press), acted on once
 *     BUTTON_GAP_TICKS pass after its release with no next press: heat off with a setpoint known (reg.sp_dc, the last one
 *     written) starts reg at it and clears the rest; reg running, out of the dock and with no source above 5 V, toggles
 *     the rest; otherwise nothing. Held past BUTTON_TAP_TICKS in the rest it clears the rest, so the boost holds from the
 *     supercapacitor (the user's setpoint while the charge is low), and a longer hold for the boost never toggles the
 *     rest on its release.
 *   - the low charge, as the stock's "battery low": a cycle on cap that reads the supercapacitor below REG_LOW_MV (2.98 V)
 *     sets low_charge, and with it set a hold of the button gives no boost, the setpoint stays the user's; it is cleared
 *     once a charge runs from any input, 5 V too (heat_tick()), and set again by the next cycle on cap below REG_LOW_MV.
 *   - the setpoint in force, reg_sp(): the user's, or the boost one while the button is held past BUTTON_TAP_TICKS out of the dock and
 *     the charge is not low (boost_held()); docked at most the preheat
 *     setting; on USB at most REG_IDLE_DC, but not in an HV dock with a budget (charge_dock_hv()) nor in an HV USB-C charge (charge_usb_hv()). The
 *     settings (enum ts1c_set) live in RAM, factory values after a reset; the station writes them over Bluetooth (`:SETT:...`, cmd_iron.c).
 *   - an HV dock with a budget (9 or 12 V): while reg is on usb there (to-usb included) charge.c leaves the heater's PB1
 *     floor out of IBUS_LIM (charge_dock_share()); before every pulse from the node that IBUS_LIM must be read back, the
 *     heater gets the rest of the budget, H = budget - IBUS_LIM: PB1's PWM7 duty is the least whose measured share of the
 *     heater's current k (pb1_curve) keeps k x V / R within H (k 1: PB1 stays 0; H below HEATER_K_MIN_PERMILLE of V / R:
 *     no pulse), k x V / R plus IBUS_LIM must be within the budget, and the node not above the word's voltage + 10 %;
 *     PWM7 runs only during the pulse, its end (TMR1_IRQHandler) and every stop put PB1 back to 0, as the stock's
 *     heat_Stop 0x5F88. From a dock at 7 V or more without such a word no pulse at all (node_pulse_ok()), nor in the
 *     first 5 s of a charge from a PD station's 5 V dock, which may go to 12 V under a pulse (charge_dock_may_rise()). On
 *     the supercapacitor (reverse mode) PB1 stays 0.
 *   - a USB-C source that can give 9-12 V (pd_source_power_hv()): the iron "on the wire". There is no reverse mode
 *     under its contract (charge.c), so usb is the only source, as in the dock (reg_tick(), reason "USB-C above 5 V"), and once the charge
 *     runs from USB-C under a 9 or 12 V contract with 1 A or more after the 200 mA (charge_usb_hv()) reg heats from the node at the user's
 *     setpoint, with no REG_IDLE_DC ceiling and the supercapacitor's rules: the controller's rush and the no-rise stop as on
 *     cap; the stops by VBAT and VBUS stay with cap. The converter stands for each pulse (reg_pulse() gate: charge_heat_pulse(true), PSTOP = 1, before
 *     PB1 and PA3; the pulse's end in TMR1_IRQHandler, reg_pulse_cut() and pulse_abort() let it go with
 *     charge_heat_pulse(false)), so the heater gets the whole budget of the contract (its current less 200 mA): PB1's PWM7
 *     duty is the least whose k keeps k x V / R within it (node_pulse_ok()), the node at most 10 % above the contract's
 *     voltage; the supercapacitor charges in the gaps between pulses.
 *   - telemetry (heat_telemetry()): the mode, source, setpoint, last pulse, duty of the last full second and
 *     estimated power (duty x V^2 / HEATER_MOHM x the last pulse's k, V of the SC8815 node) for :MEAS? over Bluetooth, and the
 *     last tip resistance rtip measured.
 *   - commands over Bluetooth or USB (step 4, heat_cmd_setpoint()): :TEMP 1..400 deg C is a setpoint for reg, as above;
 *     0 is off; a value above 400 is refused. :HEAT ON is a single press with the heat off (heat_cmd_on()), :HEAT:REST
 *     the rest or work as a single press with reg running sets it (heat_cmd_rest()), :HEAT:BOOST the button held
 *     (heat_cmd_boost()); each restarts the off timer, as a press does. A start by :TEMP over Bluetooth rests out of
 *     the station's dock word, as a phone's; over USB it is work. The heat stops when the Bluetooth link is lost
 *     (heat_ble_link_lost()) if its last command, a start or a setpoint, came over Bluetooth, and a boost held by a
 *     :HEAT:BOOST ON or a button held down by :SYST:KEY BTN over Bluetooth is let go; after a command over USB the
 *     link's loss does not stop the heat. :HEAT:MODE but PULSE (heat_mode_request()) follows the same rule.
 * A new mode turns the previous one off first and is applied on the next tick.
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH57xBLE_LIB.H"
#include "CH579SFR.h"
#include "charge.h"
#include "heat.h"
#include "protocol.h"
#include "pd.h"
#include "sense.h"
#include "../common/board.h"
#include "../common/log.h"
#include "../common/ts1c.h"

#define PIN_ISRC        (1u << 0)   /* PB0: the tip resistance current source */
#define PIN_HEAT_B      (1u << 1)   /* PB1: the heater's current limiter (PWM7), 0 = the whole current */
#define PIN_HEAT_A      ((1u << 3) | (1u << 6))     /* PA3, PA6: heater outputs, held at 0 */
#define PIN_BUTTON      (1u << 0)   /* PA0: the handle's BOOST button, pressed = 0 */

#define PULSE_MS        100u
#define AFTER_MS        50u         /* the stock measures ~45 ms after a pulse */
#define AFTER_N         10u         /* tip readings, one per tick, after that */
#define OTG_VBUS_MIN_MV 10800       /* 90 % of 12 V: the node must hold at least this for a pulse and in reg */
#define STR_(x)         #x
#define STR(x)          STR_(x)
#define TMR0_PERIOD     320u        /* 100 kHz at 32 MHz */
#define TMR0_DUTY       160u        /* 50 % */
#define PWM7_CLOCK_DIV  12u         /* Fsys / 12, 128 clocks a cycle: 20.83 kHz, as the stock (docs/iron.md 7) */
#define PWM7_7BIT       0x04u       /* RB_PWM_CYC_MOD 01: 7 bit data; RB_PWM_CYCLE_SEL 0: 128 clocks a cycle */
#define PWM7_FULL       128u        /* data of the whole cycle: PB1 driven 1 as a GPIO instead */

#define REG_VBAT_MIN_MV     2600        /* the supercapacitor below this: stop */
/* the stock's "battery low" (SoC 30 % of (VBAT - 2500) / 16): read below this on cap, no boost until a charge
 * (low_charge) */
#define REG_LOW_MV          2980
#define REG_MAX_DC          (HEAT_REG_MAX_C * 10)   /* 0.1 deg C units: the stock's ceiling of the setpoint */
/* No pulse from here: 10 C above the highest setpoint, since the reading 45 ms after a ~165 ms pulse is 404-408 C every
 * 3-5 s while the boost holds 400 C under a load, and a no-pulse rule at 400 C kept the tip near 396 C (docs/iron.md 4.8) */
#define REG_NO_PULSE_DC     (REG_MAX_DC + 100)
#define REG_OUT_MAX         4000u       /* the stock's longest pulse (200 ms), 50 us units */
#define REG_OUT_STEP_CLK    (F_SYS_HZ / 20000u)     /* one 50 us unit in TMR1 clocks */
#define REG_AFTER_MS        45u         /* the stock: 5 ms + 4 x 10 ms after a pulse; the bench kept it (docs/iron.md 4.7) */
#define REG_IDLE_MS         70u         /* the next measurement after one with no pulse */
/* full pulses of this total, at the supercapacitor's power (a weaker wire's count their share), must warm the tip by ... */
#define REG_WINDOW_MS       2000u
#define REG_RISE_DC         50          /* ... this much, 0.1 deg C */
#define REG_IDLE_DC         1500        /* the setpoint ceiling on USB, 0.1 deg C */
#define SET_PREHEAT_C       250         /* factory settings, deg C and s */
#define SET_OFF_S           2400
#define SET_BOOST_C         400
#define BUTTON_SAMPLE_TICKS 32u         /* TMOS_GetSystemClock() ticks of 625 us: the stock samples the button every 20 ms */
#define BUTTON_LONG_TICKS   4000u       /* 2.5 s: a press this long or longer is not a short one */
#define BUTTON_GAP_TICKS    320u        /* 200 ms: the longest gap between presses of a series */
#define BUTTON_TAP_TICKS    800u        /* 0.5 s: a single press this short toggles the rest; longer is a hold */
#define BUTTON_SERIES       3u          /* short presses of a series that turn the heat off */
#define REG_SWITCH_MAX_MS   5000u       /* a source switch that has not come through by then failed */
/*
 * The tip taken as cold for the zero: at most ZERO_WARM_DC above the handle and ZERO_COLD_DC below it, in 0.1 deg C. A
 * cold tip on the bench reads ~9.7 deg C below the handle, so a tip more than ~12 deg C warmer than the handle fails
 * this; a smaller warmth left from before the reset passes and reads low by itself until the next reset.
 */
#define ZERO_COLD_DC        120
#define ZERO_WARM_DC        20
#define NVIC_ISER           (*(volatile uint32_t *)0xE000E100u)
#define NVIC_ICPR           (*(volatile uint32_t *)0xE000E280u)

enum mode { MODE_OFF = HEAT_OFF, MODE_RTIP = HEAT_RTIP, MODE_OTG = HEAT_OTG, MODE_REG = HEAT_REG };

static enum mode mode;
static enum mode requested;
static bool pending;
static bool ble_owns;               /* the heat was started by Bluetooth: its link loss stops it */
static bool pins_ready;
static bool isrc_on;                /* PB0 set by this cycle's tick 7 */
static bool on_taken;
static int32_t on_uv;
static uint32_t tip_mohm;           /* the last tip resistance rtip measured since the reset, mOhm; 0 = none */
static bool otg_seen;               /* charge.c reported the reverse mode running ... */
static uint32_t otg_since;          /* ... since this tick */
static bool pulse_req;
static unsigned after_left;         /* tip readings still to take after a pulse; 0 = none running */
static bool after_late;             /* the first tick after a pulse comes right after it: skipped */
static int32_t tip_after50;
static int32_t tip_after[AFTER_N];
static bool heated;                 /* a pulse or a reg cycle ran since the reset: the tip may be warm */
static int32_t zero_dc;             /* the cold-junction zero handed to sense.c, 0.1 deg C */
static bool zero_set;               /* zero_dc taken since the reset */

static uint32_t tick_s;             /* seconds of the last heat_tick(), for the log lines of the reg switches */
static uint32_t applied;            /* the tick the mode was last applied on */

/* The reg mode. */
static struct {
    int32_t sp_dc;                  /* the user's setpoint, 0.1 deg C, whatever the source */
    enum heat_src src;
    bool on;                        /* begun: the cold-junction zero is taken, it cycles unless in a TO_ state */
    bool pulsing;
    uint32_t clk;                   /* SysTick cycles not yet counted into ms */
    uint32_t last;                  /* SYST_CVR at the last count */
    uint32_t begin_s;               /* tick_s at reg_begin() */
    uint32_t ms;                    /* since cycling started or last resumed */
    uint32_t switch_ms;             /* reg.ms when the current switch (a TO_ state) started */
    uint32_t next_ms;               /* the next measurement */
    uint32_t out;                   /* the last pulse length, 50 us units */
    uint32_t duty_us;               /* pulse time since the last log line */
    uint32_t duty_last_us;          /* pulse time of the last full second, kept by reg_log() */
    int32_t pv_dc;                  /* the last measurement */
    int32_t sc[4];                  /* the SC8815 values of the last measurement */
    uint32_t window_ms;             /* full pulse time since the window started, at the supercapacitor's power */
    uint32_t pulse_permille;        /* the last pulse's power against the supercapacitor's (12 V, PB1 0), 1/1000 */
    int32_t window_dc;              /* tip at its start */
    bool window_open;
    bool dock_prev;                 /* charge_docked() at the last tick: leaving the dock clears the rest */
} reg;

/*
 * The controller, 0.1 deg C and 50 us units: out = REG_KP x e + REG_KI x I + REG_BIAS within 0..REG_OUT_MAX, e = sp - pv.
 * Tuned with heat steps on the bench (docs/iron.md 4.8).
 */
#define REG_KP              6
#define REG_KI              1
#define REG_BIAS            110
#define REG_I_BAND          200         /* I sums only while e is below this */
#define REG_I_RESET         50          /* the tip above sp by more than this: I = 0 */
#define REG_I_MAX           800         /* REG_KI x I kept within +-this up to REG_I_HI_FROM_DC ... */
#define REG_I_HI_FROM_DC    3000        /* ... and above it the limit grows linearly to REG_I_MAX_TOP at REG_MAX_DC: */
/* At REG_MAX_DC up to the longest pulse: the boost under a load sat below 400 C at every lower limit (800, 1600, 2400),
 * and there the no-pulse rule (REG_NO_PULSE_DC) bounds the overshoot; the button's release clears I when the user's
 * setpoint is more than REG_I_RESET below the tip, at a Work Temp near 400 C the I unwinds by itself */
#define REG_I_MAX_TOP       ((int32_t)REG_OUT_MAX)
#define REG_RUSH_DC         200         /* a new setpoint this far above the tip starts the rush: full output */
#define REG_RUSH_END_DC     (-50)       /* the rush ends once the tip reaches sp + this, on the supercapacitor */
#define REG_RUSH_END_USB_DC 0           /* ... on USB: the bench reached +-2 C 3.5 s sooner (docs/iron.md 4.8) */

/* The controller's state; reg_resume() resets it at the start and at every source switch. */
static struct {
    int32_t integral;
    int32_t sp_prev;                /* the setpoint of the last cycle; 0 after a resume */
    uint32_t out_prev;              /* the output of the last cycle */
    bool rush;
} ctl;

/* The settings, in RAM only: factory values after a reset, written by the station and the phone. */
static uint16_t setting[TS1C_SET_COUNT] = {
    [TS1C_SET_PREHEAT_C] = SET_PREHEAT_C,
    [TS1C_SET_OFF_S] = SET_OFF_S,
    [TS1C_SET_BOOST_C] = SET_BOOST_C,
};

/* The handle button, sampled by button_poll(). */
static struct {
    bool forced;                    /* :SYST:KEY BTN: pressed whatever PA0 reads, for forced_ms (0: until :SYST:KEY BTN,UP or a reset) */
    bool forced_ble;                /* forced over Bluetooth: the link's loss gives the button back to its pin */
    uint16_t forced_ms;
    uint32_t forced_at;             /* TMOS_GetSystemClock() of the command */
    bool commanded;                 /* :HEAT:BOOST ON: held past a tap, no press, until :HEAT:BOOST OFF, a reset or, */
    bool commanded_ble;             /* if its ON came over Bluetooth, the link's loss */
    bool raw;                       /* the last sample, true = pressed */
    bool held;                      /* the debounced state: two equal samples in a row */
    bool boosting;                  /* held with reg running out of the dock at the last sample: the boost is on */
    uint32_t next;                  /* the time of the next sample, TMOS_GetSystemClock() ticks */
    uint32_t down_at;               /* the last debounced press and release */
    uint32_t up_at;
    unsigned series;                /* short presses of the series so far */
    bool tap;                       /* the last press was shorter than BUTTON_TAP_TICKS */
    bool hold;                      /* held for BUTTON_TAP_TICKS or more, or commanded: the boost; a tap gives none */
} button;
static bool reg_otg_asked;          /* reg's first cycle has asked charge.c for the reverse mode */
/* a cycle on cap read the supercapacitor below REG_LOW_MV: no boost until a charge from any input runs (heat_tick()) */
static bool low_charge;
static uint32_t on_ticks;           /* 100 ms ticks since the start of reg, the lift or the last press of the button, not in the dock with the station linked */
static bool rest;                   /* out of the dock the iron is wanted on USB at the rest setpoint, charging */
static const char *cap_why = "";    /* why the rest was cleared since reg_to_usb(): the reason of the way back to cap */

static volatile bool tmr1_done;     /* TMR1_IRQHandler: the pulse has ended */
static volatile bool pulse_gated;   /* the running pulse holds the converter stopped (charge_heat_pulse()) */
static bool dock_refused_logged;    /* node_pulse_ok() refused a pulse in this reg run */
static bool rise_refused_logged;    /* ... for charge_dock_may_rise() */
static int32_t pb1_logged;          /* the PWM7 data node_pulse_ok() last logged in this reg run, -1 none */
static uint32_t pulse_k = 1000u;    /* the heater's share of V / R in the last pulse, 1/1000 (PB1) */

/*
 * PB1's PWM7 data (of PWM7_FULL) and the heater's average current in a pulse at it, 1/1000 of V / R with PB1 = 0: the
 * bench, 12 V node from the supercapacitor, 100 ms pulses, SC8815 ADC (2302, 2280, 1872, 1372, 851, 653 mA); the tip
 * heats in the same proportion. Falling with the data.
 */
static const struct {
    uint8_t data;
    uint16_t k;
} pb1_curve[] = {
    { 0, 1000 }, { 17, 990 }, { 40, 810 }, { 70, 600 }, { 110, 370 }, { PWM7_FULL, HEATER_K_MIN_PERMILLE },
};
#define PB1_POINTS      (sizeof(pb1_curve) / sizeof(pb1_curve[0]))

/* The power source reg is on or switching to. */
static bool reg_usb_side(void)
{
    return reg.src == HEAT_SRC_USB || reg.src == HEAT_SRC_TO_USB;
}

/* reg pulses from the node of an HV USB-C charge: the supply is the wire, held like the supercapacitor's. */
static bool reg_usb_hv(void)
{
    return reg.src == HEAT_SRC_USB && charge_usb_hv();
}

/* The boost asked for: the button held past BUTTON_TAP_TICKS out of the dock, and the charge not low (low_charge). */
static bool boost_held(void)
{
    return button.hold && !charge_docked() && !low_charge;
}

/* The setpoint the controller works to, 0.1 deg C: the user's, or the boost one while boost_held(); docked at most the
 * preheat one, on USB at most the rest one. */
static int32_t reg_sp(void)
{
    int32_t sp = boost_held() ? setting[TS1C_SET_BOOST_C] * 10 : reg.sp_dc;

    if (charge_docked() && setting[TS1C_SET_PREHEAT_C] * 10 < sp) {
        sp = setting[TS1C_SET_PREHEAT_C] * 10;
    }
    /* an HV dock with a budget, or an HV USB-C charge, holds the setpoint in force, not only what 5 V gives */
    return reg_usb_side() && !charge_dock_hv() && !charge_usb_hv() && sp > REG_IDLE_DC ? REG_IDLE_DC : sp;
}

/* The tip of the last measurement and the tenths of it. */
#define TIP_FMT         "%ld.%ldC"
#define TIP_ARGS(pv)    (pv) / 10, ((pv) < 0 ? -(pv) : (pv)) % 10

/* cap -> usb: no new pulse (the caller checked that none runs), the reverse mode stopped, the input comes back. */
static void reg_to_usb(const char *why)
{
    cap_why = "";                   /* only a rest cleared during this stay on usb names the way back */
    reg.src = HEAT_SRC_TO_USB;
    reg.switch_ms = reg.ms;
    charge_otg(false);
    log_printf("heat: reg idle from usb at %lus: tip " TIP_FMT ", sp %ldC, why %s\n", tick_s, TIP_ARGS(reg.pv_dc),
               reg_sp() / 10, why);
}

/* PB1 back to 0 after the heater: PWM7's output off, the pin at its GPIO level 0 (heat_Stop 0x5F88). */
static void pb1_off(void)
{
    R8_PWM_OUT_EN &= ~RB_PWM7_OUT_EN;
    R32_PB_CLR = PIN_HEAT_B;
}

/* The pulse is over, PA3 and PB1 are off: the converter may run again (called from TMR1_IRQHandler too). */
static void pulse_ungate(void)
{
    if (pulse_gated) {
        pulse_gated = false;
        charge_heat_pulse(false);
    }
}

/* A running pulse cut (a new setpoint or the input's stop can come in the middle of one): both timers cleared. */
static void reg_pulse_cut(void)
{
    R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR;
    R8_TMR1_CTRL_MOD = RB_TMR_ALL_CLEAR;
    pb1_off();
    pulse_ungate();
    reg.pulsing = false;
}

/*
 * usb -> cap: a running pulse cut, no new one, the reverse mode asked for; heat_tick() resumes once it holds a reading
 * taken after this request.
 */
static void reg_to_cap(const char *why)
{
    reg_pulse_cut();
    reg.src = HEAT_SRC_TO_CAP;
    reg.switch_ms = reg.ms;
    otg_seen = false;
    charge_otg(true);
    log_printf("heat: reg work from cap at %lus: tip " TIP_FMT ", why %s\n", tick_s, TIP_ARGS(reg.pv_dc), why);
}

/*
 * Push-pull 20 mA at 0: the stock's idle heater state (GPIOA_ModeCfg(PA3, 4), GPIOA_ModeCfg(PA6, 4),
 * GPIOB_ModeCfg(PB1, 4); heat_Stop 0x5F88 drives them 0) and PB0 as adcpins_Init 0x10702 sets it. PWM7 set up as the
 * stock's (Fsys / 12, 128 clocks, active high), its output off.
 */
static void pins_init(void)
{
    R32_PA_CLR = PIN_HEAT_A;
    R32_PA_DIR |= PIN_HEAT_A;
    R32_PA_PD_DRV |= PIN_HEAT_A;
    R32_PB_CLR = PIN_HEAT_B | PIN_ISRC;
    R32_PB_DIR |= PIN_HEAT_B | PIN_ISRC;
    R32_PB_PD_DRV |= PIN_HEAT_B | PIN_ISRC;
    R8_PWM_OUT_EN &= ~RB_PWM7_OUT_EN;
    R8_PWM_CLOCK_DIV = PWM7_CLOCK_DIV;
    R8_PWM_CONFIG = (R8_PWM_CONFIG & 0xF0u) | PWM7_7BIT;
    R8_PWM_POLAR &= ~RB_PWM7_POLAR;
    pins_ready = true;
}

/* PA0 as an input with the pull-up, as the station's buttons: the stock leaves it as it is after a reset. */
void heat_init(void)
{
    R32_PA_DIR &= ~PIN_BUTTON;
    R32_PA_PD_DRV &= ~PIN_BUTTON;       /* on an input it is the pull-down */
    R32_PA_PU |= PIN_BUTTON;
}

/*
 * TMR0 back to its reset value RB_TMR_ALL_CLEAR: output and count off, the duty FIFO (8 deep) emptied, PA3
 * back to its GPIO level 0. Also ends a pulse request and the series after one.
 */
static void pulse_abort(void)
{
    R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR;
    pb1_off();
    pulse_ungate();
    pulse_req = false;
    after_left = 0;
    after_late = false;
}

/* The reg mode ended or never ran: TMR1 cleared, the tip values back to sense.c. */
static void reg_abort(void)
{
    R8_TMR1_CTRL_MOD = RB_TMR_ALL_CLEAR;
    reg.on = false;
    reg.src = HEAT_SRC_CAP;
    reg.pulsing = false;
    sense_tip_release();
}

static void heat_off(void)
{
    pulse_abort();
    reg_abort();
    charge_otg(false);
    R32_PB_CLR = PIN_ISRC;
    isrc_on = false;
    on_taken = false;
    otg_seen = false;
    mode = MODE_OFF;
    pending = false;
    ble_owns = false;
}

/* reg is the mode after the pending request, if there is one. */
static bool reg_is_next(void)
{
    return (pending ? requested : mode) == MODE_REG;
}

/*
 * A reg setpoint, deg C. While reg is already the mode (or pending) only the setpoint changes: the stock reads
 * it every cycle, so the reverse mode and the controller are left alone. Otherwise reg is requested.
 */
static void reg_setpoint(uint16_t c)
{
    reg.sp_dc = (int32_t)c * 10;
    if (reg_is_next()) {
        log_printf("heat: reg sp %ldC\n", reg.sp_dc / 10);
        return;
    }
    requested = MODE_REG;
    pending = true;
}

/* The transport of a command, for the log. */
static const char *via(bool ble)
{
    return ble ? "ble" : "usb";
}

void heat_button_force(bool down, uint16_t ms, bool ble)
{
    button.forced = down;
    button.forced_ms = ms;
    button.forced_at = TMOS_GetSystemClock();
    button.forced_ble = down && ble;
    if (!down) {
        log_printf("heat: button real (%s)\n", via(ble));
    } else if (ms == 0) {
        log_printf("heat: button forced down (%s)\n", via(ble));
    } else {
        log_printf("heat: button forced down for %ums (%s)\n", (unsigned)ms, via(ble));
    }
}

bool heat_mode_request(enum heat_mode m, uint16_t c, bool ble)
{
    if (m == HEAT_OFF) {
        heat_off();
        log_printf("heat: mode off (%s)\n", via(ble));
    } else if (m == HEAT_PULSE) {
        if (mode != MODE_OTG) {
            return false;
        }
        pulse_req = true;
    } else {
        if (m == HEAT_REG) {
            if (!reg_is_next()) {
                rest = false;
            }
            reg_setpoint(c);
        } else {
            requested = (enum mode)m;
            pending = true;
        }
        ble_owns = ble;
    }
    return true;
}

/* A mode is on or pending. */
bool heat_on(void)
{
    return mode != MODE_OFF || pending;
}

/* The start of a single short press with the heat off: reg at the last setpoint known, in work; false without one. */
static bool start_last(void)
{
    if (reg.sp_dc == 0) {
        return false;
    }
    rest = false;
    requested = MODE_REG;
    pending = true;
    return true;
}

/* A single short press may switch the rest and work: reg running, out of the dock, no source above 5 V. */
static bool rest_may_switch(void)
{
    return mode == MODE_REG && !charge_docked() && !pd_source_power_hv();
}

/* The rest on or off; why is the reason of the way back to cap when it goes off. */
static void rest_set(bool on, const char *why)
{
    rest = on;
    if (!on) {
        cap_why = why;
    }
}

bool heat_cmd_setpoint(uint16_t c, bool ble)
{
    if (c > HEAT_REG_MAX_C) {
        return false;
    }
    if (c == 0) {
        heat_off();
        log_printf("heat: mode off (%s)\n", via(ble));
        return true;
    }
    /* a phone's start rests; the station's (button A, the lift from the dock) and one over USB are work, as a lift has
     * always been */
    if (!reg_is_next()) {
        rest = ble && !charge_dock_word_valid();
    }
    reg_setpoint(c);
    ble_owns = ble;
    return true;
}

bool heat_cmd_on(bool ble)
{
    on_ticks = 0;
    if (heat_on()) {
        return true;
    }
    if (!start_last()) {
        log_printf("heat: on (%s): no setpoint to start with\n", via(ble));
        return false;
    }
    ble_owns = ble;
    log_printf("heat: on (%s), sp %ldC\n", via(ble), reg.sp_dc / 10);
    return true;
}

bool heat_cmd_rest(bool on, bool ble)
{
    on_ticks = 0;
    if (!rest_may_switch()) {
        log_printf("heat: rest %s (%s) refused: reg off, docked or USB-C above 5 V\n", on ? "on" : "off", via(ble));
        return false;
    }
    if (rest != on) {
        rest_set(on, ble ? "Bluetooth" : "USB");
        log_printf(on ? "heat: rest (%s)\n" : "heat: work (%s)\n", via(ble));
    }
    return true;
}

void heat_cmd_boost(bool on, bool ble)
{
    on_ticks = 0;
    if (button.commanded != on) {
        button.commanded = on;          /* button_poll() takes it as a hold at its next sample, within 20 ms */
        log_printf(on ? "heat: boost held (%s)\n" : "heat: boost let go (%s)\n", via(ble));
    }
    button.commanded_ble = on && ble;   /* the last ON's transport: the link's loss lets go only of Bluetooth's */
}

void heat_ble_link_lost(void)
{
    if (button.forced && button.forced_ble) {
        button.forced = false;          /* held down by the client that is gone: the pin again */
        button.forced_ble = false;
        log_printf("heat: button real, Bluetooth link lost\n");
    }
    if (button.commanded && button.commanded_ble) {
        button.commanded = false;       /* the boost was held by the client that is gone */
        button.commanded_ble = false;
        log_printf("heat: boost let go, Bluetooth link lost\n");
    }
    if (ble_owns && (mode != MODE_OFF || pending)) {
        heat_off();
        log_printf("heat: off, Bluetooth link lost\n");
    }
}

uint16_t heat_setting(enum ts1c_set which)
{
    return setting[which];
}

void heat_setting_set(enum ts1c_set which, uint16_t value)
{
    setting[which] = value;
}

uint16_t heat_setpoint_c(void)
{
    return reg_is_next() ? (uint16_t)(reg.sp_dc / 10) : 0u;
}

void heat_telemetry(struct heat_tel *t)
{
    uint32_t vbus_mv = (uint32_t)sense_values()->sc_vbus_mv;
    bool on = reg.on;

    t->mode = (uint8_t)mode;
    t->src = on ? (uint8_t)reg.src : 0u;
    t->reg_sp_c = on ? (uint16_t)(reg_sp() / 10) : 0u;
    t->pulse_us = on ? reg.out * 50u : 0u;
    t->duty_permille = on ? reg.duty_last_us / 1000u : 0u;
    /* The heater sits on the SC8815 node; V^2 / R in mW, divided before the duty so that nothing overflows 32 bits. */
    t->power_dw = t->duty_permille * (vbus_mv * vbus_mv / HEATER_MOHM) / 100000u * pulse_k / 1000u;
    t->tip_mohm = tip_mohm;
    t->heater_on = (R8_TMR0_CTRL_MOD & RB_TMR_OUT_EN) != 0;
}

static void apply(void)
{
    pending = false;
    pulse_abort();
    reg_abort();
    if (mode == MODE_OTG || mode == MODE_REG) {
        charge_otg(false);
    }
    R32_PB_CLR = PIN_ISRC;
    isrc_on = false;
    on_taken = false;
    otg_seen = false;
    if (!pins_ready) {
        pins_init();
    }
    mode = requested;
    if (mode == MODE_REG) {
        NVIC_ICPR = 1u << TMR1_IRQn;
        NVIC_ISER = 1u << TMR1_IRQn;
    }
    if (mode == MODE_OTG) {
        charge_otg(true);
    }
    reg_otg_asked = false;
    if (mode == MODE_REG) {
        log_printf("heat: mode reg, sp %ldC\n", reg.sp_dc / 10);
    } else {
        log_printf("heat: mode %s\n", mode == MODE_RTIP ? "rtip" : "otg");
    }
}

static void rtip_tick(uint32_t phase)
{
    int32_t off_uv;

    if (phase == 7u) {
        R32_PB_OUT |= PIN_ISRC;
        isrc_on = true;
    } else if (phase == 8u && isrc_on) {
        on_uv = sense_tc_uv();
        on_taken = true;
        R32_PB_CLR = PIN_ISRC;
        isrc_on = false;
    } else if (phase == 9u && on_taken) {
        off_uv = sense_tc_uv();
        on_taken = false;
        /* dV x 818 / 40950, reduced by 2 so that 3.3 V of dV does not overflow 32 bits */
        int32_t r = (on_uv - off_uv) * 409 / 20475;

        tip_mohm = r > 0 ? (uint32_t)r : 0u;
        log_printf("heat: rtip on %lduV off %lduV R %ldmOhm\n", on_uv, off_uv, r);
    }
}

/* Waits ms by SysTick; SYST_CSR is not read, its COUNTFLAG belongs to the main loop. */
static void wait_ms(uint32_t ms)
{
    uint32_t last = SYST_CVR, elapsed = 0;

    while (elapsed < ms * (F_SYS_HZ / 1000u)) {
        wdog_feed();
        elapsed += systick_elapsed(&last);
    }
}

static int32_t mean(int32_t sum, unsigned n)
{
    return n != 0 ? sum / (int32_t)n : 0;
}

/* PA3 driven by TMR0, 100 kHz, 50 %; the datasheet's PWM steps from the cleared state pulse_abort() or the reset leaves. */
static void pwm_start(void)
{
    R32_TMR0_CNT_END = TMR0_PERIOD;
    R8_TMR0_CTRL_MOD = 0;
    R32_TMR0_FIFO = TMR0_DUTY;
    R8_TMR0_CTRL_MOD = RB_TMR_OUT_EN | RB_TMR_COUNT_EN;
}

/* The pulse: the tip and the SC8815 before, the SC8815 as often as it answers while PA3 is driven, the tip after. */
static void pulse(uint32_t s_now)
{
    int32_t tip_before = sense_tc_uv();
    int32_t before[4], now[4], lo[4], hi[4], sum[4];
    uint32_t last, elapsed = 0;
    unsigned n = 0;

    for (unsigned i = 0; i < 4; i++) {
        before[i] = lo[i] = hi[i] = sum[i] = 0;
    }
    /* The node checked on a reading taken now, not on the last one of sense.c (every 200 ms). */
    if (!sense_sc_sample(before) || before[0] < OTG_VBUS_MIN_MV) {
        log_printf("heat: pulse refused at %lus: vbus %ldmV right before it, needs %dmV (0: SC8815 NACK)\n",
                   s_now, before[0], OTG_VBUS_MIN_MV);
        return;
    }
    heated = true;
    pwm_start();
    last = SYST_CVR;
    while (elapsed < PULSE_MS * (F_SYS_HZ / 1000u)) {
        wdog_feed();
        if (sense_sc_sample(now)) {
            for (unsigned i = 0; i < 4; i++) {
                if (n == 0 || now[i] < lo[i]) {
                    lo[i] = now[i];
                }
                if (n == 0 || now[i] > hi[i]) {
                    hi[i] = now[i];
                }
                sum[i] = n == 0 ? now[i] : sum[i] + now[i];
            }
            n++;
        }
        elapsed += systick_elapsed(&last);
    }
    pulse_abort();
    log_printf("heat: pulse %luus at %lus: before tip %lduV vbus %ldmV vbat %ldmV ibus %ldmA ibat %ldmA;"
               " during n %u vbus %ld/%ld/%ld vbat %ld/%ld/%ld ibus %ld/%ld/%ld ibat %ld/%ld/%ld (min/avg/max)\n",
               elapsed / (F_SYS_HZ / 1000000u), s_now, tip_before, before[0], before[1], before[2], before[3], n,
               lo[0], mean(sum[0], n), hi[0], lo[1], mean(sum[1], n), hi[1],
               lo[2], mean(sum[2], n), hi[2], lo[3], mean(sum[3], n), hi[3]);
    wait_ms(AFTER_MS);
    tip_after50 = sense_tc_uv();
    after_left = AFTER_N;
    after_late = true;
}

static void after_tick(void)
{
    tip_after[AFTER_N - after_left] = sense_tc_uv();
    if (--after_left == 0) {
        log_printf("heat: pulse after: tip 50ms %lduV, 0.1..1.0s %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld uV\n",
                   tip_after50, tip_after[0], tip_after[1], tip_after[2], tip_after[3], tip_after[4],
                   tip_after[5], tip_after[6], tip_after[7], tip_after[8], tip_after[9]);
    }
}

/*
 * The pulse's end: TMR1 counted REG_OUT_STEP_CLK x out clocks. Both timers are put back to the cleared state, which
 * drops PA3 to its GPIO level 0, then PB1 to 0 and the converter's gate is let go, whatever the main loop is doing.
 */
void TMR1_IRQHandler(void)
{
    R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR;
    R8_TMR1_CTRL_MOD = RB_TMR_ALL_CLEAR;
    pb1_off();
    pulse_ungate();
    R8_TMR1_INT_FLAG = RB_TMR_IF_CYC_END;
    tmr1_done = true;
}

/*
 * A pulse of out x 50 us: TMR1, PB1 and TMR0 started with interrupts off, so that no interrupt between them can
 * let TMR1 end the pulse before PA3 is driven and leave PA3 or PB1 driven with no end armed. PB1 (pb1: PWM7 data, 0
 * leaves it at 0, PWM7_FULL drives it 1) comes before PA3, so the heater never starts without its limit, as the stock
 * (PWM7 0xD8FC, then heat_TMR0_On50 0x585C). gate: the converter is stopped for the pulse (charge_heat_pulse(), an HV USB-C
 * charge), before PB1 and PA3 so that the heater never takes the node with the charger running; the pulse's end lets it go.
 */
static void reg_pulse(uint32_t out, uint32_t pb1, bool gate)
{
    uint32_t primask = irq_save();

    tmr1_done = false;
    R8_TMR1_CTRL_MOD = RB_TMR_ALL_CLEAR;
    R32_TMR1_CNT_END = out * REG_OUT_STEP_CLK;
    R8_TMR1_INT_FLAG = RB_TMR_IF_CYC_END;
    R8_TMR1_INTER_EN = RB_TMR_IE_CYC_END;
    R8_TMR1_CTRL_MOD = RB_TMR_COUNT_EN;
    if (gate) {
        pulse_gated = true;
        charge_heat_pulse(true);
    }
    if (pb1 >= PWM7_FULL) {
        R32_PB_OUT |= PIN_HEAT_B;
    } else if (pb1 != 0) {
        R8_PWM7_DATA = (uint8_t)pb1;
        R8_PWM_OUT_EN |= RB_PWM7_OUT_EN;
    }
    pwm_start();
    irq_restore(primask);
}

/*
 * The controller, its state reset in reg_resume(): the pulse length, 50 us units. The rush: a setpoint in force new
 * since the last cycle (or the first cycle after a resume) more than REG_RUSH_DC above the tip gives full output until
 * the tip reaches sp + REG_RUSH_END_DC (cap: reg is on the supercapacitor; REG_RUSH_END_USB_DC on USB; or the
 * ceiling); I is cleared when the rush starts. I sums only while e is below REG_I_BAND and not while the last output
 * was full with the tip below sp (no wind-up while the heater cannot give more); it is kept within
 * +-REG_I_MAX / REG_KI up to a setpoint of REG_I_HI_FROM_DC and within a limit growing to REG_I_MAX_TOP / REG_KI at
 * REG_MAX_DC above it, cleared once the tip is more than REG_I_RESET above a sp below REG_MAX_DC, and always counts in
 * the output.
 */
static uint32_t reg_controller(int32_t sp, int32_t pv, bool cap)
{
    int32_t e = sp - pv, i_lim, out;
    int32_t rush_end = cap ? REG_RUSH_END_DC : REG_RUSH_END_USB_DC;

    if (sp != ctl.sp_prev) {
        ctl.rush = e > REG_RUSH_DC;
        ctl.sp_prev = sp;
        if (ctl.rush) {
            ctl.integral = 0;
        }
    }
    if (ctl.rush) {
        if (pv < sp + rush_end && pv < REG_MAX_DC) {
            ctl.out_prev = REG_OUT_MAX;
            return REG_OUT_MAX;
        }
        ctl.rush = false;
    }
    if (e < REG_I_BAND && !(ctl.out_prev >= REG_OUT_MAX && e > 0)) {
        ctl.integral += e;
    }
    /* Not at the ceiling: there the no-pulse rule (REG_NO_PULSE_DC) bounds the tip, and the reading 45 ms after a 200 ms
     * pulse can be more than REG_I_RESET above it (the boost under a load lost its I every ~20 s); the button's release
     * lowers sp, and the reset follows when the user's setpoint is more than REG_I_RESET below the tip */
    if (pv - sp > REG_I_RESET && sp < REG_MAX_DC) {
        ctl.integral = 0;
    }
    i_lim = sp <= REG_I_HI_FROM_DC ? REG_I_MAX
          : REG_I_MAX + (sp - REG_I_HI_FROM_DC) * (REG_I_MAX_TOP - REG_I_MAX) / (REG_MAX_DC - REG_I_HI_FROM_DC);
    i_lim /= REG_KI;
    ctl.integral = ctl.integral > i_lim ? i_lim : ctl.integral < -i_lim ? -i_lim : ctl.integral;
    out = REG_KP * e + REG_KI * ctl.integral + REG_BIAS;
    out = out < 1 ? 0 : out > (int32_t)REG_OUT_MAX ? (int32_t)REG_OUT_MAX : out;
    ctl.out_prev = (uint32_t)out;
    return (uint32_t)out;
}

/* sc: reg.sc holds this measurement's SC8815 values (not after a NACK). */
static void reg_stop(const char *why, bool sc)
{
    if (sc) {
        log_printf("heat: reg stop after %lus of reg: %s; pv %ld sp %ld (0.1C) vbus %ld vbat %ld mV ibat %ld mA\n",
                   tick_s - reg.begin_s, why, reg.pv_dc, reg_sp(), reg.sc[0], reg.sc[1], reg.sc[3]);
    } else {
        log_printf("heat: reg stop after %lus of reg: %s; pv %ld sp %ld (0.1C)\n", tick_s - reg.begin_s, why,
                   reg.pv_dc, reg_sp());
    }
    heat_off();
}

/* pb1_curve at PWM7 data: k, 1/1000, interpolated and rounded up (the larger current). */
static uint32_t pb1_k(uint32_t data)
{
    unsigned i = 1;
    uint32_t d0, d1, k0, k1;

    while (i < PB1_POINTS - 1u && data > pb1_curve[i].data) {
        i++;
    }
    d0 = pb1_curve[i - 1u].data;
    d1 = pb1_curve[i].data;
    k0 = pb1_curve[i - 1u].k;
    k1 = pb1_curve[i].k;
    return k0 - (data - d0) * (k0 - k1) / (d1 - d0);
}

/*
 * The heater's share h_ma of its current heater_ma at the full node: the least PWM7 data whose k (pb1_curve) keeps
 * k x heater_ma within h_ma (k 1: PB1 stays 0), *k that k and *heat_ma the current at it, rounded up. Above h_ma even at
 * PWM7_FULL: *heat_ma says so, and the caller gives no pulse.
 */
static uint32_t pb1_data(uint32_t h_ma, uint32_t heater_ma, uint32_t *k, uint32_t *heat_ma)
{
    uint32_t k_max = h_ma * 1000u / heater_ma, data = 0;

    while (data < PWM7_FULL && pb1_k(data) > k_max) {
        data++;
    }
    *k = pb1_k(data);
    *heat_ma = (heater_ma * *k + 999u) / 1000u;
    return data;
}

/*
 * Before a pulse from the node (usb): *pb1 the PWM7 data for it, and whether to pulse at all. In an HV USB-C charge
 * (charge_usb_hv()) the converter stands for the pulse (charge_heat_pulse()), so the heater gets the whole budget, the
 * contract's current less 200 mA the charge started with: the heater is V / HEATER_MOHM at the contract's voltage,
 * k_max = budget / that, *pb1 the least data whose k (pb1_curve) is within k_max (k 1 or more: PB1 stays 0), the check
 * k x V / R within the budget and the node at most 10 % above the contract's voltage (else it feeds on something else);
 * no pulse when even PB1 at 100 % keeps the heater above the budget. While the charge runs from a dock at
 * TS1C_DOCK_HV_MV or more, in an HV dock with a budget (charge_dock_hv()): only with the heater's share left out of IBUS_LIM
 * read back (charge_dock_share_ready()); the heater gets H = budget - IBUS_LIM, *pb1 is the least data whose k keeps
 * k x V / R within H (k_max = H / (V / R): 1 or more PB1 stays 0, below HEATER_K_MIN_PERMILLE no pulse), the check is
 * k x V / R + IBUS_LIM within the budget and the node at most 10 % above the word's voltage. From such a dock without the
 * word never, nor, outside an HV USB-C charge, while the node itself reads TS1C_DOCK_HV_MV or more without the
 * word (the contacts are read every 100 ms: the dock may have gone up since). Else *pb1 0 and true. Refused: logged
 * once a reg run, not while only the heater's share is still being set; the data taken: logged when it changes.
 */
static bool node_pulse_ok(uint32_t *pb1)
{
    uint32_t heater, ibus = charge_ibus_lim_ma(), budget = charge_dock_word_budget_ma();
    uint32_t k = 1000u, data = 0, heat_ma;
    bool ok, share_pending = false;
    const char *from = "the dock", *where = "in the dock";

    *pb1 = 0;
    if (charge_usb_hv()) {
        from = "USB-C";
        where = "on USB-C";
        ibus = 0;                   /* the converter stands during the pulse */
        budget = charge_usb_hv_budget_ma();
        heater = charge_usb_hv_mv() * 1000u / HEATER_MOHM;
        data = pb1_data(budget, heater, &k, &heat_ma);
        ok = heat_ma <= budget && reg.sc[0] <= (int32_t)(charge_usb_hv_mv() * 11u / 10u);
    } else if (charge_dock_hv()) {
        heater = charge_dock_heater_ma();
        data = pb1_data(budget > ibus ? budget - ibus : 0u, heater, &k, &heat_ma);
        share_pending = !charge_dock_share_ready();
        ok = !share_pending && heat_ma + ibus <= budget && reg.sc[0] <= (int32_t)(charge_dock_word_mv() * 11u / 10u);
    } else if (charge_dock_may_rise()) {
        /* a PD station's 5 V dock may go to 12 V under this pulse */
        if (!rise_refused_logged) {
            rise_refused_logged = true;
            log_printf("heat: no pulse from the dock for 5 s: its station may raise it above 5 V\n");
        }
        return false;
    } else if (charge_dock_unbudgeted() || reg.sc[0] >= TS1C_DOCK_HV_MV) {
        int32_t mv = reg.sc[0] > sense_values()->dock_mv ? reg.sc[0] : sense_values()->dock_mv;

        /* a dock without a fitting word, or a node above 7 V from USB-C before its charge runs under the contract */
        from = charge_dock_unbudgeted() ? "the dock" : "the node";
        heater = heat_ma = (uint32_t)mv * 1000u / HEATER_MOHM;
        ok = false;
    } else {
        pulse_k = 1000u;
        return true;
    }
    if (!ok && !share_pending && !dock_refused_logged) {
        dock_refused_logged = true;
        log_printf("heat: no pulse from %s: PB1 %lu/128 k %lu.%03lu: heater %lumA + IBUS %lumA, budget %umA,"
                   " node %ldmV\n", from, data, k / 1000u, k % 1000u, heat_ma, ibus, (unsigned)budget, reg.sc[0]);
    }
    if (ok) {
        *pb1 = data;
        pulse_k = k;
        if ((int32_t)data != pb1_logged) {
            pb1_logged = (int32_t)data;
            log_printf("heat: PB1 %lu/128 %s, k %lu.%03lu: heater %lumA of %lumA + IBUS %lumA, budget %umA\n",
                       data, where, k / 1000u, k % 1000u, heat_ma, heater, ibus, (unsigned)budget);
        }
    }
    return ok;
}

/* One cycle: measure, check, control, start the pulse. */
static void reg_measure(void)
{
    int32_t uv = sense_tc_uv();
    uint32_t pb1 = 0;               /* PWM7 data of this pulse: 0, PB1 at 0, unless node_pulse_ok() sets it */
    int32_t sp;
    /* a source of the heater's full power, the supercapacitor or the HV wire: its rush and no-rise stop */
    bool full = reg.src == HEAT_SRC_CAP || reg_usb_hv();

    sense_tip_set(uv);
    reg.pv_dc = sense_tip_dc(uv);
    if (!sense_sc_sample(reg.sc)) {
        reg_stop("SC8815 does not answer", false);
        return;
    }
    if (reg.src != HEAT_SRC_USB) {
        if (reg.sc[1] < REG_VBAT_MIN_MV) {
            reg_stop("VBAT below " STR(REG_VBAT_MIN_MV) " mV", true);
            return;
        }
        /* before reg_sp() below: the cycle that finds the charge low already works to the user's setpoint */
        if (reg.sc[1] < REG_LOW_MV && !low_charge) {
            low_charge = true;
            log_printf("heat: low charge at %lus: vbat %ldmV, no boost until a charge\n", tick_s, reg.sc[1]);
        }
        if (reg.sc[0] < OTG_VBUS_MIN_MV) {
            reg_stop("VBUS below " STR(OTG_VBUS_MIN_MV) " mV", true);
            return;
        }
    }
    sp = reg_sp();
    reg.out = reg_controller(sp, reg.pv_dc, full);
    if (reg.pv_dc >= REG_NO_PULSE_DC) {
        reg.out = 0;
    }
    if (full) {
        /* Full pulses within REG_I_BAND of sp out of the rush come from I under a load the heater cannot hold at sp, not
         * from a dead heater or a loose thermocouple: they do not count towards the no-rise stop */
        bool by_load = !ctl.rush && sp - reg.pv_dc < REG_I_BAND;

        if (!reg.window_open || reg.pv_dc - reg.window_dc >= REG_RISE_DC || reg.out < REG_OUT_MAX || by_load) {
            reg.window_open = true;
            reg.window_dc = reg.pv_dc;
            reg.window_ms = 0;
        } else if (reg.window_ms >= REG_WINDOW_MS) {
            reg_stop("heating, tip does not warm", true);
            return;
        }
    }
    if (reg.out == 0) {
        reg.next_ms = reg.ms + REG_IDLE_MS;
        return;
    }
    if (reg.src == HEAT_SRC_USB && !node_pulse_ok(&pb1)) {
        reg.out = 0;
        reg.next_ms = reg.ms + REG_IDLE_MS;
        return;
    }
    if (reg.src != HEAT_SRC_USB) {
        pulse_k = 1000u;
    }
    if (reg_usb_hv()) {
        uint32_t cv = charge_usb_hv_mv() / 10u;     /* 10 mV units: the square fits 32 bits with k */

        /* k x (V / 12 V)^2: 9 V at k 1 counts 563, so 5 deg C need the energy they need on the supercapacitor */
        reg.pulse_permille = pulse_k * cv * cv / (1200u * 1200u);
    } else {
        reg.pulse_permille = 1000u;
    }
    reg_pulse(reg.out, pb1, reg_usb_hv());
    reg.pulsing = true;
    reg.next_ms = reg.ms + reg.out / 20u + REG_AFTER_MS;
}

/*
 * A single short press, acted on once its series is over: with the station linked nothing, the station controls the
 * heat; with the heat off it starts reg at the last setpoint known and clears the rest (the press is the user's own
 * start, not Bluetooth's); with reg running, out of the dock and with no source above 5 V, it toggles the rest: on to
 * the rest setpoint from USB, off back to the user's from the supercapacitor.
 */
static void button_single(void)
{
    if (charge_dock_word_valid()) {
        log_printf("heat: button, the station is linked: nothing\n");
    } else if (!heat_on()) {
        if (start_last()) {
            ble_owns = false;
            log_printf("heat: on, button, sp %ldC\n", reg.sp_dc / 10);
        } else {
            log_printf("heat: button, no setpoint to start with\n");
        }
    } else if (rest_may_switch()) {
        rest_set(!rest, "button");
        log_printf(rest ? "heat: button, rest\n" : "heat: button, work\n");
    }
}

/*
 * The button, as the stock's button_Sample20ms 0xF60C and button_Task80ms 0x1A8B0 take it: sampled every 20 ms, held out
 * of the dock it sets the boost setpoint (reg_sp()), and out of the dock with no station linked a series of
 * BUTTON_SERIES short presses (under 2.5 s, each starting within 200 ms of the release of the one before) turns the
 * heat off. A series of one press is button_single(), a series of two nothing. Every press restarts the off timer
 * (on_ticks).
 */
static void button_poll(void)
{
    uint32_t now = TMOS_GetSystemClock();
    bool pressed;

    if ((int32_t)(now - button.next) < 0) {
        return;
    }
    button.next = now + BUTTON_SAMPLE_TICKS;
    if (button.forced && button.forced_ms != 0 && now - button.forced_at >= button.forced_ms * 8u / 5u) {
        button.forced = false;          /* the hold ran out: the pin again */
    }
    pressed = button.forced || (R32_PA_PIN & PIN_BUTTON) == 0u;
    if (pressed == button.raw && pressed != button.held) {
        button.held = pressed;
        if (pressed) {
            button.down_at = now;
            on_ticks = 0;
            if (now - button.up_at > BUTTON_GAP_TICKS) {
                button.series = 0;
            }
        } else {
            button.up_at = now;
            button.tap = now - button.down_at < BUTTON_TAP_TICKS;
            button.series = now - button.down_at < BUTTON_LONG_TICKS ? button.series + 1u : 0u;
            if (button.series == BUTTON_SERIES) {
                button.series = 0;
                if ((mode != MODE_OFF || pending) && !charge_docked() && !charge_dock_word_valid()) {
                    log_printf("heat: off, button\n");
                    heat_off();
                }
            }
        }
    }
    button.raw = pressed;
    button.hold = button.commanded || (button.held && now - button.down_at >= BUTTON_TAP_TICKS);
    if (!button.held && button.series != 0 && now - button.up_at > BUTTON_GAP_TICKS) {
        /* with the heat off there is no boost to tell a hold from: any short press starts it */
        if (button.series == 1u && (button.tap || (mode == MODE_OFF && !pending))) {
            button_single();
        }
        button.series = 0;
    }
    /* a hold in the rest is for the boost, which the rest's 150 deg C ceiling would hide: to work (the user's setpoint
     * while the charge is low) */
    if (button.hold && rest && reg.on && !charge_docked()) {
        rest_set(false, "button held");
        log_printf("heat: button held, work\n");
    }
    /* logged as reg_sp() applies it: a press in the dock boosts once the iron is lifted, a docked iron stops it */
    if ((boost_held() && reg.on) != button.boosting) {
        button.boosting = !button.boosting;
        log_printf(button.boosting ? "heat: button boost\n" : "heat: button boost off\n");
    }
}

void heat_poll(void)
{
    button_poll();
    if (!reg.on) {
        return;
    }
    reg.clk += systick_elapsed(&reg.last);
    for (; reg.clk >= F_SYS_HZ / 1000u; reg.clk -= F_SYS_HZ / 1000u) {
        reg.ms++;
    }
    if (reg.pulsing) {
        if (!tmr1_done) {
            return;
        }
        reg.pulsing = false;
        reg.duty_us += reg.out * 50u;
        if (reg.out == REG_OUT_MAX) {
            reg.window_ms += REG_OUT_MAX / 20u * reg.pulse_permille / 1000u;
        }
    }
    if ((reg.src == HEAT_SRC_CAP || reg.src == HEAT_SRC_USB) && (int32_t)(reg.ms - reg.next_ms) >= 0) {
        reg_measure();
    }
}

/*
 * Cycling (re)starts from the source src, at the first cycle and after each switch: the controller's state is
 * reset, the no-rise window closed, the timing restarted. A switch brings no new zero.
 */
static void reg_resume(enum heat_src src)
{
    ctl.integral = 0;
    ctl.sp_prev = 0;
    ctl.out_prev = 0;
    ctl.rush = false;
    reg.clk = 0;
    reg.last = SYST_CVR;
    reg.ms = 0;
    reg.next_ms = 0;
    reg.out = 0;
    reg.duty_us = 0;
    reg.duty_last_us = 0;
    reg.window_open = false;
    reg.pulsing = false;
    reg.src = src;
}

/*
 * The stock's cold-junction zero: with nothing heated since the reset the tip is at the handle's temperature, so
 * sense.c shifts every tip reading by the difference while the tip reads cold (ZERO_WARM_DC, ZERO_COLD_DC), until the
 * next reset. Taken at the start (heat_tick(), a second after the reset) or, if the tip was not cold then, at the
 * first reg cycle with nothing heated since the reset.
 */
static void zero_take(const char *at, uint32_t s_now, int32_t uv)
{
    int32_t tip = sense_tip_dc(uv);
    int32_t handle = sense_values()->handle_dc;

    if (tip - handle < ZERO_WARM_DC && handle - tip < ZERO_COLD_DC) {
        zero_dc = handle - tip;
        zero_set = true;
        sense_tip_zero(zero_dc);
        log_printf("heat: %s %lus zero %ld (0.1C): cold tip %ld handle %ld (0.1C)\n", at, s_now, zero_dc, tip, handle);
    } else {
        log_printf("heat: %s %lus zero 0: tip %ld and handle %ld (0.1C) differ too much for a cold tip\n", at, s_now,
                   tip, handle);
    }
}

/* The first cycle: on the supercapacitor once the reverse mode holds a reading taken in it (reg_tick(): 2 ticks after
 * the mode started), going to usb 300 ms after the mode was applied; PB0 off since the mode was applied and no pulse
 * yet. Starts on the supercapacitor; the tip read here is the first measurement. */
static void reg_begin(uint32_t s_now)
{
    int32_t uv = sense_tc_uv();

    if (heated || zero_set) {
        log_printf("heat: reg %lus zero %ld (0.1C) kept: tip %ld handle %ld (0.1C)\n", s_now, zero_dc,
                   sense_tip_dc(uv), sense_values()->handle_dc);
    } else {
        zero_take("reg", s_now, uv);
    }
    heated = true;
    dock_refused_logged = false;
    rise_refused_logged = false;
    pb1_logged = -1;
    on_ticks = 0;
    reg.dock_prev = charge_docked();
    reg_resume(HEAT_SRC_CAP);
    reg.pv_dc = sense_tip_dc(uv);
    reg.begin_s = s_now;
    reg.on = true;
}

/* In a TO_ state the tip and the SC8815 values are the last ones measured before the switch. */
static void reg_log(uint32_t s_now)
{
    static const char *const src_name[] = { "cap", "to-usb", "usb", "to-cap" };

    log_printf("heat: reg %lus src %s sp %ldC pv " TIP_FMT " out %lums duty %u%% vbus %ldmV vbat %ldmV ibat %ldmA\n",
               s_now, src_name[reg.src], reg_sp() / 10, TIP_ARGS(reg.pv_dc), reg.out / 20u,
               (unsigned)(reg.duty_us / 10000u), reg.sc[0], reg.sc[1], reg.sc[3]);
    reg.duty_last_us = reg.duty_us;
    reg.duty_us = 0;
}

/*
 * The reg mode's part of a tick: the first cycle, then the off timer, the one source decision and the switches that are
 * decided by the charge state, then the 1 Hz line. reading: the reverse mode holds a reading taken in it. Docked, or
 * with a USB-C source that can give 9-12 V by the rule by power (pd_source_power_hv(): pd.c holds its contract at 5 V
 * until the reverse mode has stopped and the node come down, and charge.c bars the reverse mode above 5 V), usb is the
 * only source: the first cycle, 300 ms after the mode was applied, goes to usb at once, so do cap and to-cap, an input
 * that goes off on usb is waited for there, and one that does not start stops reg; lifting clears the rest, so out of the
 * dock without such a source usb goes to cap. In the rest, out of the dock, usb is wanted too, but its input may fail:
 * then the rest is cleared and cap is the source.
 */
static void reg_tick(uint32_t ticks, bool reading)
{
    bool dock = charge_docked();
    bool no_rev = dock || pd_source_power_hv();         /* usb the only source: in the dock, or USB-C can give 9-12 V */
    const char *why = dock ? "dock present" : "USB-C above 5 V";
    bool want_usb;

    tick_s = ticks / 10u;
    if (!reg.on) {
        /* a charge already running counts too: the rest takes it as it is */
        bool usb_first = no_rev || (rest && (charge_input_on() || charge_input_can_start()));

        /* only a start on the supercapacitor asks for the reverse mode: one going to usb leaves the charge running */
        if (!usb_first && !reg_otg_asked) {
            charge_otg(true);
            reg_otg_asked = true;
        }
        if (usb_first ? ticks - applied >= 3u : reading) {
            reg_begin(tick_s);
            if (usb_first) {
                reg_to_usb(no_rev ? why : "rest");
            }
        }
        return;
    }
    if (reg.dock_prev && !dock) {
        rest = false;
        cap_why = "out of the dock";
        on_ticks = 0;                   /* the off timer starts again at the lift */
    }
    reg.dock_prev = dock;
    want_usb = no_rev || rest;
    if (!dock || !charge_dock_word_valid()) {   /* in the dock the station's sleep turns the heat off, if it is linked */
        on_ticks++;
        if (setting[TS1C_SET_OFF_S] != 0 && on_ticks >= setting[TS1C_SET_OFF_S] * 10u) {
            log_printf("heat: off at %lus: %lus since the start, the lift or the button\n", tick_s, on_ticks / 10u);
            heat_off();
            return;
        }
    }
    switch (reg.src) {
    case HEAT_SRC_CAP:
        if (no_rev) {
            reg_pulse_cut();        /* the reverse mode is being stopped under it */
        }
        if (want_usb && !reg.pulsing) {
            if (no_rev || charge_input_can_start()) {
                reg_to_usb(no_rev ? why : "rest");
            } else {
                rest = false;
                log_printf("heat: no rest at %lus, the input cannot start\n", tick_s);
            }
        }
        break;
    case HEAT_SRC_TO_USB:
        if (!want_usb) {
            /* the rest cleared or the dock left while switching, else the source above 5 V is gone */
            reg_to_cap(*cap_why != '\0' ? cap_why : "USB-C no longer above 5 V");
        } else if (charge_input_on()) {
            reg_resume(HEAT_SRC_USB);
        } else if (reg.ms - reg.switch_ms >= REG_SWITCH_MAX_MS) {
            if (no_rev) {
                reg_stop(dock ? "dock present, its input did not start" : "USB-C above 5 V, its input did not start",
                         false);
                return;
            }
            rest = false;
            reg_to_cap("input did not come back");
        }
        break;
    case HEAT_SRC_USB:
        if (!want_usb) {
            reg_to_cap(*cap_why != '\0' ? cap_why : "USB-C no longer above 5 V");
        } else if (!charge_input_on()) {
            if (no_rev) {
                reg_pulse_cut();
                reg_to_usb(dock ? "dock present, input off" : "USB-C above 5 V, input off");
            } else {
                rest = false;
                reg_to_cap("input off");
            }
        }
        break;
    case HEAT_SRC_TO_CAP:
        if (no_rev) {
            reg_to_usb(dock ? "dock back" : why);
            break;
        }
        if (reading) {
            reg_resume(HEAT_SRC_CAP);
        } else if (reg.ms - reg.switch_ms >= REG_SWITCH_MAX_MS) {
            reg_stop("reverse mode did not start", false);
            return;
        }
        break;
    }
    if (ticks % 10u == 7u) {
        reg_log(tick_s);
    }
}

void heat_tick(uint32_t ticks)
{
    const struct sense *s = sense_values();
    bool reading;

    /* a charge from any input, 5 V too, lets the boost in again: the next cycle on cap sets it once more if the
     * supercapacitor still reads below REG_LOW_MV, and from the wire at 9-12 V the boost does not draw on it */
    if (low_charge && charge_input_on()) {
        low_charge = false;
        log_printf("heat: charge on, boost again\n");
    }
    /* the zero at the start: the cold junction's second measurement (sense.c, tick 11, the first at tick 1), nothing on yet */
    if (ticks == 11u && !heated && mode == MODE_OFF && !pending) {
        zero_take("start", ticks / 10u, sense_tc_uv());
    }
    if (pending) {
        apply();
        applied = ticks;
    }
    /* the heater's share of the dock's IBUS_LIM: while reg is on the node of a docked HV dock with a budget */
    charge_dock_share(reg.on && reg_usb_side() && charge_docked() && charge_dock_hv());
    if (mode == MODE_RTIP) {
        rtip_tick(ticks % 10u);
        return;
    }
    if (mode != MODE_OTG && mode != MODE_REG) {
        otg_seen = false;
        return;
    }
    if (charge_otg_active()) {
        if (!otg_seen) {
            otg_seen = true;
            otg_since = ticks;
        }
    } else {
        otg_seen = false;
    }
    /* 2 ticks after the start hold an SC8815 reading (the odd ticks) taken in reverse mode: the start is in charge_tick()
     * before this one, so a step lies in the next two ticks, and it ran before this tick's heat_tick() */
    reading = otg_seen && ticks - otg_since >= 2u;
    if (mode == MODE_REG) {
        reg_tick(ticks, reading);
        return;
    }
    if (after_left != 0) {
        if (after_late) {
            after_late = false;
        } else {
            after_tick();
        }
    } else if (pulse_req) {
        pulse_req = false;
        if (reading) {
            pulse(ticks / 10u);
        } else {
            log_printf("heat: pulse refused at %lus: reverse mode %s, no reading taken in it yet\n", ticks / 10u,
                       charge_otg_active() ? "on" : "off");
        }
    }
    if (reading && ticks % 10u == 7u) {
        log_printf("heat: otg %lus vbus %ldmV vin %ldmV vbat %ldmV ibus %ldmA ibat %ldmA\n", ticks / 10u,
                   s->sc_vbus_mv, s->vin_mv, s->sc_vbat_mv, s->sc_ibus_ma, s->sc_ibat_ma);
    }
}

#endif
