/*
 * Charging the supercapacitor from the USB-C input or the dock, see charge.h. On every tick (100 ms), after sense.c has
 * measured it (USB-C VBUS, the dock contacts and BC_LVL from the PD sink of pd.c on every tick, the SC8815 on the odd ticks,
 * the supercapacitor NTC once a second), every decision to start, stop or change the input is taken; what the running charge
 * keeps up (STATUS, VINREG, the dock's IBUS_LIM) is done once a second, on tick % 10 == 6:
 *   - off: a source on CC (BC_LVL >= 1) or the dock present (its contacts read TS1C_DOCK_MIN_MV or more and the
 *     station's dock word, while one is valid, does not say out of the dock), and the
 *     supercapacitor NTC above 0 and at or below 50 deg C start the charge, from USB-C if it has a source, else from
 *     the dock; while the PD sink waits for the source's caps or negotiates (pd.c: about 1.3 s with a compliant source; one that rejects the first Request or never sends PS_RDY keeps
 *     it waiting) the USB-C charge
 *     does not start, nor a switch from the dock to it: with PSTOP = 1 every register below is written and the block 0x00..0x0C read back, then the input's
 *     switch on and PSTOP = 0, the order of usbc_PowerTask 0xFE5C and charge_SetLimits 0x1B3E8. The USB-C switch is
 *     PB4 = 1 (the input onto the SC8815's VBUS node); the dock's is TMR3 on PA2 at 500 Hz, 1 % (dock_PowerTask
 *     0x10F3C step 0x0D) with PB8 pulled low for 10 ms while it runs (step 0x0C: a high PB8 holds the switch off),
 *     with PB4 left 0. USB-C comes first: through an open dock switch the node, fed from USB-C, keeps the contacts above
 *     4 V when the iron is lifted, so with the switch off the contacts read the station's own voltage. A NACK or a
 *     register that reads back otherwise leaves the charger stopped until reset (fail).
 *   - on / eoc: VINREG is moved to follow VBAT (vinreg_set()), at 40x, or at 100x from a dock whose contacts read
 *     VINREG_100X_MV or more, or from USB-C under a PD contract of that voltage or more (a 12 V contract; the datasheet:
 *     40x only below 12 V; the ratio is set with PSTOP = 1, so the contacts crossing it, or a change of the USB-C contract,
 *     restart the charge in the same tick; while a USB-C source on CC still negotiates, it starts from USB-C once PD
 *     settles); STATUS bit 1 (EOC) is followed and
 *     logged; the SC8815 ends the charge at EOC and starts it again below 95 % of 4.1 V by itself
 *     (DIS_TERM = 0); EOC needs both VBAT above 98 % of 4.1 V and the charging current below 1/10 of
 *     its limit. The end is held from the first EOC until VBAT reads below that 95 %: on the bench the bit came and
 *     went with the heater's pulses (charge_heat_pulse(), PSTOP 1 and back to 0) on a full supercapacitor. A change of input stops it and starts it again from the other input in the same tick: a source
 *     appearing on CC while charging from the dock, or BC_LVL 0 (the source gone) while charging from USB-C with the
 *     dock present. BC_LVL 0 out of the dock, another BC_LVL or another PD contract, voltage or current (stopped and started again in
 *     the same tick with its limit), the dock gone (its contacts below TS1C_DOCK_MIN_MV, or
 *     the station's dock word, while one is valid, saying out of the dock: the station cuts the dock's power at once when
 *     the iron is lifted) while charging from it, the NTC above 50 deg C or at 0 (open), an SC8815 that stops answering, or a NACK
 *     writing VINREG stop it: PSTOP = 1 first, then both input switches off; the dock switch's off is TMR3 cleared
 *     (no edges) and PB8 an output at 1, as the stock holds it out of the dock.
 *   - the dock's IBUS_LIM: TS1C_DOCK_MA (984 mA), as from any 5 V dock, unless the station's dock word makes it an "HV
 *     dock with a budget" (charge_dock_hv()): then what the converter takes to reach IBAT_LIM at a full supercapacitor,
 *     IBAT_LIM x 4.1 V / 90 % / the word's voltage rounded up (9 V: 65, 1546 mA; 12 V: 49, 1171 mA), at most the budget,
 *     and while heat.c pulses from the node (charge_dock_share()) at most the budget less HEATER_K_MIN_PERMILLE of the
 *     heater's current at the word's voltage, rounded down (9 V: 601 mA kept, 12 V: 801 mA), since the heater's current
 *     reaches the node past the IBUS sensor; heat.c holds the heater within the rest by PB1. Set at the start and followed once a second,
 *     written and read back. On the dock input at TS1C_DOCK_HV_MV or more without such a word the limit stays 984 mA,
 *     heat.c gives no pulse from the node, and the mismatch is logged once a charge.
 *   - an "HV USB-C" charge (charge_usb_hv()): the charge runs from USB-C under a PD contract of TS1C_DOCK_HV_MV or more
 *     (9 or 12 V) with a limit (the contract's current less 200 mA) of 1 A or more, both as the charge started with
 *     them (charge_usb_hv_mv(), charge_usb_hv_budget_ma()). heat.c then heats from the node, which follows USB-C, and
 *     gates the converter during its pulses (charge_heat_pulse()): PSTOP = 1 from just before the pulse to its end, so
 *     that the charger stands while the heater takes the node's current and the limit is the whole budget; PSTOP = 0
 *     again at the pulse's end if the state is still on. No reverse mode while the contract is above PD_SAFE_MV, nor
 *     starting while PD negotiates (12 V out of the node would go into a 9-12 V source). pd.c asks for 5 V only
 *     (pd_hv_hold()) while the node may reach where 9-12 V must not go (node_held()): the dock switch may conduct
 *     (through it the node, which follows USB-C, would reach the station's contacts), the reverse mode runs, or its 12 V
 *     has not come down; the hold is set at once in start() before the dock switch and in otg_start() before the setup,
 *     and let go at the top of the next charge_tick() once none holds. So a source plugged in meanwhile is taken at
 *     5 V first. A contract that went above 5 V before the hold leaves the node drained once it reads at most the
 *     contract's voltage + 10 %.
 *   - hot: stopped by the NTC; back to off below 40 deg C, the pair ntc2_OvertempCheck 0xCF34 meant
 *     (docs/iron.md 1.5).
 *   - otg: asked for by charge_otg(true), from any state; the request waits while the iron is docked (charge_docked())
 *     or its contacts read TS1C_DOCK_MIN_MV or more (no reverse mode in the dock: the stock heats there only above 18 V, and
 *     through an open dock switch 12 V would reach the station), or the PD contract is above PD_SAFE_MV, while the charge runs from the dock (it stops by
 *     itself once the dock goes), and for DOCK_OFF_TICKS after the dock switch was let go (it closes slowly). A
 *     running reverse mode is stopped here the tick any of the bans becomes true, and its request stays waiting.
 *     The charge stopped as above, the PB4 pin must read 0 and the TMR3 output on PA2 must be off, then with PSTOP = 1
 *     otg_table is written and read back, PSTOP = 0: 12 V out of VBUS, the stock's
 *     limits (5 A out of the node, 10 A out of the supercapacitor). Nothing else is checked while it runs. charge_otg(false) sets PSTOP = 1, then CTRL0 is
 *     written to 0x04 (EN_OTG 0) and the state before otg comes back (hot and fail stay what they were).
 *     The charge starts again through its usual setup (CTRL0 0x14 among it), but only once a reading taken after the stop shows the
 *     node below NODE_DRAINED_MV (under a contract above PD_SAFE_MV: at most the contract's voltage + 10 %).
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"
#include "charge.h"
#include "i2c.h"
#include "protocol.h"
#include "pd.h"
#include "pd_msg.h"
#include "sense.h"
#include "../common/board.h"
#include "../common/log.h"

#define PIN_VIN_SWITCH  (1u << 4)   /* PB4: USB-C VBUS onto the SC8815's VBUS node, 1 = on */
#define PIN_PSTOP       (1u << 14)  /* PB14: SC8815 PSTOP, 1 = converter stopped */
#define PIN_DOCK_SWITCH (1u << 2)   /* PA2: TMR3 PWM, the edges pump the dock input switch on; no edges = off */
#define PIN_DOCK_LATCH  (1u << 8)   /* PB8: high holds the dock switch off and stays high until pulled low */

#define DOCK_PWM_PERIOD 64000u      /* 500 Hz at 32 MHz, timers_Init 0xFDC0 */
#define DOCK_PWM_DUTY   640u        /* 1 %, tmr3_SetDuty 0xF6CC in the dock */
#define DOCK_LATCH_MS   10u         /* PB8 held low; on the bench a ~2 ms low cleared it */
/* no reverse mode this long (300 ms) after the dock switch was let go: on the bench the node was at the USB-C level in 62 ms */
#define DOCK_OFF_TICKS  3u
/* charge_dock_may_rise(): a PD station raises its 5 V dock 2 s after the power, the charge starts after the power */
#define DOCK_RISE_TICKS 50u

#define SC8815_ADDR     0x74u
#define SC_VBAT_SET     0x00u
#define SC_VBUSREF_I1   0x01u
#define SC_VBUSREF_I2   0x02u
#define SC_IBUS_LIM     0x05u
#define SC_IBAT_LIM     0x06u
#define SC_VINREG       0x07u
#define SC_RATIO        0x08u
#define SC_CTRL0        0x09u
#define SC_CTRL1        0x0Au
#define SC_CTRL3        0x0Cu
#define SC_STATUS       0x17u
#define SC_EOC          0x02u
#define SC_BLOCK        13u         /* registers 0x00..0x0C, read back in one transaction */
#define IBAT_CHARGE_SET 25u         /* IBAT_LIM while charging, 3046 mA */
#define CTRL0_100X      0x04u       /* CTRL0 of setup_table with VINREG_RATIO 0: 100x */

/*
 * The charging setup of the stock, in its order (sc_Init 0xEC98, then sc_SetMode(1, ...) 0xED0C; the
 * EN_OTG write and VBUSREF of sc_Init are for discharging and left out). Every bit marked "internal
 * use, don't overwrite" in the datasheet keeps its reset value. IBUS_LIM is set from USB-C by the PD
 * contract's current less 200 mA (pd.h), without a contract by BC_LVL, from the dock to TS1C_DOCK_MA (protocol.h). VINREG,
 * which the stock leaves at its reset value 4.5 V, follows the supercapacitor (vinreg_set()): low while
 * the supercapacitor is low, so that a sagging 5 V source keeps its current (on the bench a 5.0 V supply
 * reaches the node 0.3 V lower at 0.5 A, ~0.6 Ohm of cable, connectors and PB4, so 4.5 V would cut the
 * current at about 0.7 A), and higher further on, as the SC8815 stopped charging with the node held only
 * ~0.1 V above the supercapacitor (docs/iron.md 1.7).
 */
struct reg_value {
    uint8_t reg, value;
};

static const struct reg_value setup_table[] = {
    { SC_VBAT_SET, 0x00 },  /* no IR compensation, internal, 1S, VCELL 4.1 V */
    { SC_CTRL3, 0x23 },     /* AD_START, EOC at 1/10 of the limit, PFM (discharging only) */
    { SC_RATIO, 0x2A },     /* reserved bit 5 kept, IBAT 6x, IBUS 3x, VBAT_MON 5x, VBUS 12.5x */
    /*
     * EOC by IBUS, no trickle, auto-termination, internal FB, OVP off, reserved bit 0 kept. The stock
     * writes 0xC5, EOC by IBAT: below 1/10 of IBAT_LIM (0.3 A) the charge ends. A weak 5 V source gives the
     * supercapacitor less: on the bench port VINREG 4.5 V held IBAT at 0.1-0.2 A, so with 0xC5 the SC8815
     * reported EOC at once. By IBUS the end is 1/10 of the source's limit.
     */
    { SC_CTRL1, 0x45 },
    { SC_IBAT_LIM, IBAT_CHARGE_SET },   /* the stock's 3.1322 A through 0xEF58: (25 + 1) / 256 x 6 x 10 mV / 2 mOhm = 3.05 A */
    { SC_IBUS_LIM, 0 },     /* replaced by ibus_set() */
    { SC_VINREG, 0 },       /* replaced by vinreg_set(), at VINREG_RATIO 40x below */
    { SC_CTRL0, 0x14 },     /* EN_OTG 0 (charging), VINREG 40x (the datasheet's choice below 12 V), 300 kHz, dead time 20 ns;
                             * CTRL0_100X from a 12 V dock */
};
#define SETUP_STEPS     (sizeof(setup_table) / sizeof(setup_table[0]))

/*
 * The reverse mode of the stock: 12 V out of VBUS from the supercapacitor (sc_Init 0xEC98 and
 * sc_SetMode 0xED0C mode 0, sc_SetVbusRef_Int 0xEACC), with the stock's limits: 5 A out of the node and
 * 10 A out of the supercapacitor. The block 0x00..0x0C is written in this order and read back.
 */
static const struct reg_value otg_table[] = {
    { SC_VBAT_SET, 0x00 },      /* as for charging (sc_Init) */
    { SC_CTRL3, 0x23 },         /* as for charging: AD_START, EOC at 1/10, PFM */
    { SC_RATIO, 0x2A },         /* IBAT 6x, IBUS 3x, VBAT_MON 5x, VBUS 12.5x: sc_SetVbusRef_Int sets RATIO bit 0 only for V <= 10.24 V */
    { SC_CTRL1, 0x45 },         /* as for charging */
    { SC_IBAT_LIM, 84 },        /* 9.96 A out of the supercapacitor: (84 + 1) / 256 x 6 x 10 mV / 2 mOhm, the stock's 10 A */
    { SC_IBUS_LIM, 212 },       /* 4.99 A out of the node: (212 + 1) / 256 x 3 x 10 mV / 5 mOhm, the stock's 5 A */
    { SC_VBUSREF_I1, 0x77 },    /* 12.0 V as 0xEACC: n = 12 / 12.5 / 0.002 = 480, VBUSREF_I_SET = (n - 1) >> 2 */
    { SC_VBUSREF_I2, 0xC0 },    /* VBUSREF_I_SET2 = ((n - 1) & 3) << 6 */
    { SC_CTRL0, 0x84 },         /* EN_OTG 1 (sc_SetMode mode 0), VINREG 100x, 300 kHz, dead time 20 ns */
};
#define OTG_STEPS       (sizeof(otg_table) / sizeof(otg_table[0]))

#define NTC_STOP_DC     500         /* above 50 deg C: stop */
#define NTC_RESUME_DC   400         /* below 40 deg C: may start again */
/*
 * 0 deg C is the bottom of the NTC table, what an open sensor reads (the pin pulled up): no charge, as
 * the stock's ntc2_OvertempCheck 0xCF34 sets a4f at or below 0.005 deg C (docs/iron.md 1.5).
 */
#define NTC_OPEN_DC     0

/*
 * PB4 = 1 puts the node onto the USB-C VBUS: with the 12 V of the reverse mode still on it, the node's
 * capacitors would discharge into the USB source. With PB4 = 0 and the converter stopped the node sits
 * at 4.40-4.48 V (docs/iron.md 1.3), so below this it has come down.
 */
#define NODE_DRAINED_MV 5000

#define DOCK_HV_BUDGET_MIN_MA   1000u   /* an HV dock's budget below this is none */
#define DOCK_HV_MATCH_PERCENT   15      /* the contacts this close to the word's voltage: not a race with a voltage change */
#define CAP_FULL_MV             4100u   /* VCELL: IBAT_LIM at this takes the most from the input ... */
#define CONVERTER_PERCENT       90u     /* ... through the converter at this efficiency; more IBUS is no faster */
/* the datasheet's 95 % of VCELL, where the SC8815 starts a charge again (its table: VRECH typ 95.8 %, 94.8-96.8 %): a
 * top-up it starts above this stays eoc, unlogged; a higher threshold would show a charge for hours with none running */
#define EOC_RESTART_MV          (CAP_FULL_MV * 95u / 100u)

enum state { OFF, ON, HOT, FAIL, OTG };
enum otg_request { OTG_NONE, OTG_START, OTG_STOP };
enum input { IN_USB, IN_DOCK };

static enum state state;
static enum input input;            /* the one the charge runs from, while on */
static bool eoc;                    /* the charge has ended: from the SC8815's EOC until VBAT below EOC_RESTART_MV */
static enum otg_request otg_req;
static enum state otg_prev;         /* the state otg_stop() goes back to: off, hot or fail */
static bool draining;               /* after otg: no charge until the node has come down */
static uint32_t otg_stop_ticks;
static uint32_t tick_now;           /* the tick of the running charge_tick() */
static uint32_t dock_off_ticks;     /* the tick stop() let the dock switch go ... */
static bool dock_let_go;            /* ... and it has done so since the reset */
static bool dock_word_valid;        /* the station's word arrived during the current link ... */
static bool dock_word;              /* ... and says: in the dock */
static uint16_t dock_word_mv;       /* ... its PD contract, 0 none */
static uint16_t dock_word_budget_ma;
static bool dock_word_sleep;        /* ... and whether the station sleeps */
static bool share_wanted;           /* charge_dock_share() */
static bool share_set;              /* IBUS_LIM holds the heater's share, read back */
static bool mismatch_logged;        /* the dock word's mismatch, once a charge */
static uint32_t dock_start_ticks;   /* the tick the last charge from the dock started */
static uint32_t usb_pd_mv;          /* the PD contract's voltage the USB-C charge started with, 0 none */
static uint32_t usb_budget_ma;      /* the USB-C limit (the contract's current less 200 mA) the charge started with */
static volatile bool heat_gate;     /* charge_heat_pulse(): a heater pulse runs, PSTOP is held at 1 for it */
static bool vin_seen;               /* USB-C VBUS read at TS1C_EXT_POWER_MV or more since it was last lost ... */
static bool vin_low;                /* ... and below it at the last tick: a source is gone after two such ticks in a row */
static uint8_t ibus_lim, vinreg, status, status_before, status_after;    /* the last two: around the setup, PSTOP = 1 */
static uint32_t vinreg_ratio = 40u; /* mV a VINREG step: 40 (40x) or 100 (100x), set at the start */
static uint8_t regs[SC_BLOCK];      /* the last read-back of 0x00..0x0C, also for ts1c.py read */

/* 0xF01C at 3x with RS1 = 5 mOhm: SET = I x 128 / 3 A - 1, rounded down (0 below one step); 2, 1.5, 3, 1 A -> 84, 63, 127, 41. */
static uint8_t ibus_set(uint32_t ma)
{
    uint32_t steps = ma * 128u / 3000u;

    return (uint8_t)(steps != 0 ? steps - 1u : 0u);
}

/* The same rounded up: the smallest SET whose limit is at least ma (ma > 0). */
static uint8_t ibus_set_up(uint32_t ma)
{
    return (uint8_t)((ma * 128u + 2999u) / 3000u - 1u);
}

static uint32_t ibat_lim_ma(uint8_t set);

/* The contacts read the dock's voltage; only dock_can_charge() (with the station's word) and the second ban on 12 V rest on this alone. */
static bool dock_present(const struct sense *s)
{
    return s->dock_mv >= TS1C_DOCK_MIN_MV;
}

/* The station's word, while one is valid, says the iron is out of the dock: it cuts the dock's power at once on a lift. */
static bool dock_word_out(void)
{
    return dock_word_valid && !dock_word;
}

/* The dock can feed a charge: its contacts are powered and the station does not say the iron is out. */
static bool dock_can_charge(const struct sense *s)
{
    return dock_present(s) && !dock_word_out();
}

/*
 * The PD test build (PDTEST): with a source on USB-C no charge at all, so neither PB4 nor the dock switch is on while
 * the source steps 9, 12 and 5 V (USB-C first, as ever: through the dock switch its node would reach the contacts).
 */
static bool pdtest_hold(const struct sense *s)
{
#if defined(PDTEST)
    return s->bc_lvl != 0;
#else
    (void)s;
    return false;
#endif
}

/* The PD sink is looking for the source's caps or negotiating: USB-C's limit is not known yet. */
static bool pd_waiting(const struct pd_status *pd)
{
    return pd->state == PD_ST_WAIT_CAPS || pd->state == PD_ST_NEGOTIATING;
}

/* The USB-C input current limit (pd_usb_limit_ma(): the PD contract's current less 200 mA, without one by BC_LVL). */
static uint32_t usb_limit_ma(const struct sense *s, const struct pd_status *pd)
{
    return pd_usb_limit_ma(pd->contract_ma, s->bc_lvl);
}

/* The station's word makes the dock an HV one (9 or 12 V) with a budget, and the contacts agree with it. */
static bool dock_hv_word(const struct sense *s)
{
    int32_t mv = dock_word_mv;
    int32_t d = s->dock_mv - mv;

    return dock_word_valid && mv >= TS1C_DOCK_HV_MV && dock_word_budget_ma >= DOCK_HV_BUDGET_MIN_MA
           && (d < 0 ? -d : d) * 100 <= mv * DOCK_HV_MATCH_PERCENT;
}

/*
 * The dock's IBUS_LIM setting: TS1C_DOCK_MA, or in an HV dock with a budget the least that lets the converter reach
 * IBAT_LIM at CAP_FULL_MV (rounded up), at most the budget (rounded down), and with the heater's share asked for
 * (*share) at most the budget less HEATER_K_MIN_PERMILLE of the heater's current.
 */
static uint8_t dock_ibus(const struct sense *s, bool *share)
{
    uint32_t budget = dock_word_budget_ma;
    uint32_t floor_ma = charge_dock_heater_ma() * HEATER_K_MIN_PERMILLE / 1000u;
    uint32_t den, need_ma;
    uint8_t need, most;

    *share = false;
    if (!dock_hv_word(s)) {
        return ibus_set(TS1C_DOCK_MA);
    }
    den = CONVERTER_PERCENT * dock_word_mv;
    need_ma = (ibat_lim_ma(IBAT_CHARGE_SET) * CAP_FULL_MV * 100u + den - 1u) / den;
    if (share_wanted) {
        *share = true;
        budget = budget > floor_ma ? budget - floor_ma : 0u;
    }
    need = ibus_set_up(need_ma);
    most = ibus_set(budget);
    return need < most ? need : most;
}

/*
 * PA2 driven by TMR3, 500 Hz, 1 % (the steps from the cleared state dock_switch_off() or the reset leaves), then PB8
 * driven low for DOCK_LATCH_MS and a floating input again (dock_PowerTask 0x10F3C: PB8 = 0 at step 0x0C, the PWM and
 * PB8 released at 0x0D). On the bench PB8 read high after the reset and the PWM alone left the switch off; pulled low
 * while the PWM runs, PB8 stays low by itself and the PWM switches the dock onto the node; pulled low 10 ms with PA2
 * at 0 before the PWM, it stayed high; driven high it stays high and holds the switch off again. PD_DRV is set after
 * DIR and cleared before it, as board_init(): on an input it is the pull-down.
 */
static void dock_switch_on(void)
{
    R32_TMR3_CNT_END = DOCK_PWM_PERIOD;
    R8_TMR3_CTRL_MOD = 0;
    R32_TMR3_FIFO = DOCK_PWM_DUTY;
    R8_TMR3_CTRL_MOD = RB_TMR_OUT_EN | RB_TMR_COUNT_EN;
    R32_PB_CLR = PIN_DOCK_LATCH;    /* push-pull 20 mA at 0, as pb8_Out 0xF724 */
    R32_PB_DIR |= PIN_DOCK_LATCH;
    R32_PB_PD_DRV |= PIN_DOCK_LATCH;
    spin_ms(DOCK_LATCH_MS);
    R32_PB_PD_DRV &= ~PIN_DOCK_LATCH;   /* floating, as pb8_Arm 0xF6E8 leaves it */
    R32_PB_DIR &= ~PIN_DOCK_LATCH;
}

/*
 * TMR3 back to its reset value RB_TMR_ALL_CLEAR: no edges, PA2 at its GPIO level 0; and PB8 an output at 1, push-pull
 * 20 mA, as the stock holds it out of the dock (dock_PowerTask 0x10F3C, pb8_Out(1)): on the bench PB8 = 1 kept the
 * switch off with the PWM running.
 */
static void dock_switch_off(void)
{
    R8_TMR3_CTRL_MOD = RB_TMR_ALL_CLEAR;
    R32_PB_OUT |= PIN_DOCK_LATCH;
    R32_PB_DIR |= PIN_DOCK_LATCH;
    R32_PB_PD_DRV |= PIN_DOCK_LATCH;
}

#define VINREG_MIN_MV   3720        /* SET 92 at 40x, 37 (3.8 V) at 100x */
#define VINREG_MAX_MV   4480        /* SET 111, the datasheet's 0x6F at 40x; 44 (4.5 V, 0x2C) at 100x */
#define VINREG_ABOVE_MV 300
/* the input's voltage from this on (the dock's contacts, or the PD contract at USB-C): a 12 V contract (its VBUS can be above 12 V, +5 %), VINREG at 100x; 9 V reads below */
#define VINREG_100X_MV  10500

/*
 * VINREG at ratio mV a step (40 or 100): SET = mV / ratio - 1, rounded up, for VINREG_ABOVE_MV over the supercapacitor
 * within VINREG_MIN_MV..VINREG_MAX_MV. With the node held at a fixed 3.72 V the SC8815 stopped charging once
 * the supercapacitor reached ~3.6 V and did not start again; after a reset it stopped again within
 * seconds (docs/iron.md 1.7).
 */
static uint8_t vinreg_set(int32_t vbat_mv, uint32_t ratio)
{
    int32_t mv = vbat_mv + VINREG_ABOVE_MV;

    if (mv < VINREG_MIN_MV) {
        mv = VINREG_MIN_MV;
    } else if (mv > VINREG_MAX_MV) {
        mv = VINREG_MAX_MV;
    }
    return (uint8_t)((mv + (int32_t)ratio - 1) / (int32_t)ratio - 1);
}

/* The VINREG ratio for an input at mv (the dock's contacts, the USB-C PD contract): 100 from VINREG_100X_MV, else 40. */
static uint32_t vinreg_ratio_of(int32_t mv)
{
    return mv >= VINREG_100X_MV ? 100u : 40u;
}

/* (SET + 1) / 256 x 3 x 10 mV / 5 mOhm, in mA. */
static uint32_t ibus_lim_ma(uint8_t set)
{
    return (set + 1u) * 6000u / 256u;
}

/* (SET + 1) / 256 x 6 x 10 mV / 2 mOhm, in mA. */
static uint32_t ibat_lim_ma(uint8_t set)
{
    return (set + 1u) * 30000u / 256u;
}

static void log_values(const struct sense *s)
{
    log_printf(" vbus %ldmV vbat %ldmV ibus %ldmA ibat %ldmA ntc2 %ld.%ldC\n", s->sc_vbus_mv,
               s->sc_vbat_mv, s->sc_ibus_ma, s->sc_ibat_ma, s->ntc2_dc / 10, s->ntc2_dc % 10);
}

static void stop(enum state next, const char *why, uint32_t s_now, const struct sense *s)
{
    /* PSTOP and the state change in one go: charge_heat_pulse() in the interrupt must not find the state on after PSTOP = 1 */
    uint32_t primask = irq_save();

    R32_PB_OUT |= PIN_PSTOP;        /* the converter first, then the input */
    R32_PB_CLR = PIN_VIN_SWITCH;
    dock_switch_off();
    if (state == ON && input == IN_DOCK) {
        dock_off_ticks = tick_now;
        dock_let_go = true;
    }
    state = next;
    irq_restore(primask);
    eoc = false;
    share_set = false;
    log_printf("charge: stop at %lus, %s, VINREG %lumV;", s_now, why, (vinreg + 1u) * vinreg_ratio);
    log_values(s);
}

/* With PSTOP = 1: the table written, the block 0x00..0x0C read back; true if every register reads what was written. */
static bool setup(const struct reg_value *table, unsigned steps)
{
    if (!i2c_read(&i2c_charger, SC8815_ADDR, SC_STATUS, &status_before, 1)) {
        log_printf("charge: SC8815 NACK reading STATUS, setup failed\n");
        return false;
    }
    for (unsigned i = 0; i < steps; i++) {
        if (!i2c_write(&i2c_charger, SC8815_ADDR, table[i].reg, table[i].value)) {
            log_printf("charge: SC8815 NACK writing 0x%02x, setup failed\n", table[i].reg);
            return false;
        }
    }
    if (!i2c_read(&i2c_charger, SC8815_ADDR, 0, regs, sizeof(regs))
        || !i2c_read(&i2c_charger, SC8815_ADDR, SC_STATUS, &status_after, 1)) {
        log_printf("charge: SC8815 NACK reading back, setup failed\n");
        return false;
    }
    for (unsigned i = 0; i < steps; i++) {
        uint8_t reg = table[i].reg;

        if (regs[reg] != table[i].value) {
            log_printf("charge: SC8815 0x%02x reads 0x%02x, written 0x%02x: setup failed\n",
                       reg, regs[reg], table[i].value);
            return false;
        }
    }
    return true;
}

static void log_regs(void)
{
    log_printf(" 0x00-0x0C %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x;", regs[0],
               regs[1], regs[2], regs[3], regs[4], regs[5], regs[6], regs[7], regs[8], regs[9], regs[10],
               regs[11], regs[12]);
}

static void start(const struct sense *s, const struct pd_status *pd, uint32_t s_now)
{
    struct reg_value table[SETUP_STEPS];
    enum input from = s->bc_lvl != 0 ? IN_USB : IN_DOCK;
    bool share;
    uint8_t dock_set = dock_ibus(s, &share);
    uint8_t ibus = from == IN_DOCK ? dock_set : ibus_set(usb_limit_ma(s, pd));
    uint32_t ratio = vinreg_ratio_of(from == IN_DOCK ? s->dock_mv : (int32_t)pd->contract_mv);
    uint8_t vin = vinreg_set(s->sc_vbat_mv, ratio);
    uint32_t primask;

    for (unsigned i = 0; i < SETUP_STEPS; i++) {
        table[i].reg = setup_table[i].reg;
        table[i].value = setup_table[i].reg == SC_IBUS_LIM ? ibus
                       : setup_table[i].reg == SC_VINREG ? vin
                       : setup_table[i].reg == SC_CTRL0 && ratio == 100u ? CTRL0_100X : setup_table[i].value;
    }
    if (!setup(table, SETUP_STEPS)) {
        state = FAIL;
        log_printf("charge: not charging until reset\n");
        return;
    }
    ibus_lim = ibus;
    vinreg = vin;
    vinreg_ratio = ratio;
    input = from;
    usb_pd_mv = pd->contract_mv;
    usb_budget_ma = pd->budget_ma;
    share_set = from == IN_DOCK && share;
    mismatch_logged = false;
    /* the input once the charging mode is set, then the converter */
    if (from == IN_DOCK) {
        pd_hv_hold(true);           /* before the switch conducts: no 9-12 V asked for while it may */
        dock_start_ticks = tick_now;
        dock_switch_on();
    } else {
        R32_PB_OUT |= PIN_VIN_SWITCH;
    }
    /* a heater pulse already gating the converter keeps PSTOP at 1; its end lets it go (charge_heat_pulse()) */
    primask = irq_save();
    state = ON;
    if (!heat_gate) {
        R32_PB_CLR = PIN_PSTOP;
    }
    irq_restore(primask);
    eoc = false;
    if (from == IN_DOCK) {
        log_printf("charge: start at %lus from the dock, %ldmV, dock word %umV %umA:", s_now, s->dock_mv,
                   (unsigned)dock_word_mv, (unsigned)dock_word_budget_ma);
    } else {
        log_printf("charge: start at %lus from USB-C, BC_LVL %u, PD contract %lumV %lumA:", s_now, s->bc_lvl,
                   pd->contract_mv, pd->contract_ma);
    }
    log_printf(" IBUS_LIM %u (%lumA) IBAT_LIM %u (%lumA) VINREG %lumV at %lux VBAT 4.1V;", ibus_lim,
               ibus_lim_ma(ibus_lim), regs[SC_IBAT_LIM], ibat_lim_ma(regs[SC_IBAT_LIM]), (vinreg + 1u) * vinreg_ratio,
               vinreg_ratio);
    log_regs();
    log_printf(" STATUS 0x%02x before the setup, 0x%02x after;", status_before, status_after);
    log_values(s);
}

/*
 * From any state: the charge stopped, the input off, then the reverse mode set up and started. Not while the charge
 * runs from the dock: charge_tick() holds the request until that charge has stopped by itself.
 */
static void otg_start(const struct sense *s, uint32_t s_now)
{
    if (state != OTG) {
        otg_prev = state == HOT || state == FAIL ? state : OFF;
    }
    if (state == ON) {
        stop(OFF, "reverse mode asked for", s_now, s);
    }
    if (R32_PB_PIN & PIN_VIN_SWITCH) {
        log_printf("charge: otg refused at %lus, the input switch PB4 still reads 1\n", s_now);
        return;
    }
    if (R8_TMR3_CTRL_MOD & RB_TMR_OUT_EN) {
        log_printf("charge: otg refused at %lus, the dock switch's TMR3 output on PA2 still on\n", s_now);
        return;
    }
    R32_PB_OUT |= PIN_PSTOP;
    pd_hv_hold(true);               /* before the node goes to 12 V: no 9-12 V asked for under it */
    if (!setup(otg_table, OTG_STEPS)) {
        state = FAIL;
        log_printf("charge: otg not started, not charging until reset\n");
        return;
    }
    R32_PB_CLR = PIN_PSTOP;
    state = OTG;
    eoc = false;
    log_printf("charge: otg on at %lus, VBUS 12.0V IBUS_LIM %u (%lumA) IBAT_LIM %u (%lumA);", s_now,
               regs[SC_IBUS_LIM], ibus_lim_ma(regs[SC_IBUS_LIM]), regs[SC_IBAT_LIM],
               ibat_lim_ma(regs[SC_IBAT_LIM]));
    log_regs();
    log_values(s);
}

static void otg_stop(const struct sense *s, uint32_t ticks)
{
    R32_PB_OUT |= PIN_PSTOP;
    if (!i2c_write(&i2c_charger, SC8815_ADDR, SC_CTRL0, 0x04)) {
        log_printf("charge: SC8815 NACK writing CTRL0 0x04 at the end of otg\n");
    }
    state = otg_prev;
    draining = true;
    otg_stop_ticks = ticks;
    log_printf("charge: otg off at %lus;", ticks / 10u);
    log_values(s);
}

void charge_init(void)
{
    R32_PB_CLR = PIN_VIN_SWITCH;    /* push-pull 20 mA at 0, as GPIOB_ModeCfg(PB4, 4) of the stock */
    R32_PB_DIR |= PIN_VIN_SWITCH;
    R32_PB_PD_DRV |= PIN_VIN_SWITCH;
    R32_PA_CLR = PIN_DOCK_SWITCH;   /* the same for PA2, as tmr3_pb8_Init 0x5F98 */
    R32_PA_DIR |= PIN_DOCK_SWITCH;
    R32_PA_PD_DRV |= PIN_DOCK_SWITCH;
    dock_switch_off();
}

static bool ntc_ok(const struct sense *s)
{
    return s->ntc2_dc > NTC_OPEN_DC && s->ntc2_dc <= NTC_STOP_DC;
}

/* Charging from the dock, once a second (upkeep()): IBUS_LIM moved to dock_ibus() on the fly, written and read back. */
static void dock_ibus_follow(const struct sense *s, uint32_t s_now)
{
    bool share;
    uint8_t set = dock_ibus(s, &share);
    uint8_t back;

    if (charge_dock_unbudgeted() && !mismatch_logged) {
        mismatch_logged = true;
        log_printf("charge: dock word %umV does not match contacts %ldmV\n", (unsigned)dock_word_mv, s->dock_mv);
    }
    if (set != ibus_lim) {
        if (!i2c_write(&i2c_charger, SC8815_ADDR, SC_IBUS_LIM, set)
            || !i2c_read(&i2c_charger, SC8815_ADDR, SC_IBUS_LIM, &back, 1) || back != set) {
            stop(OFF, "SC8815 did not take IBUS_LIM", s_now, s);
            return;
        }
        ibus_lim = set;
        log_printf("charge: IBUS_LIM %u (%lumA) at %lus%s\n", set, ibus_lim_ma(set), s_now,
                   share ? ", the heater's PB1 floor left out" : "");
    }
    share_set = share;
}

/*
 * What the running charge keeps up, once a second (tick % 10 == 6, the SC8815 reading it uses is at most 200 ms old):
 * STATUS read (a failed read stops the charge) and the end of charge followed, VINREG moved after VBAT, the dock's IBUS_LIM.
 */
static void upkeep(const struct sense *s, uint32_t s_now)
{
    uint8_t vin;

    if (!i2c_read(&i2c_charger, SC8815_ADDR, SC_STATUS, &status, 1)) {
        stop(OFF, "SC8815 NACK reading STATUS", s_now, s);
        return;
    }
    vin = vinreg_set(s->sc_vbat_mv, vinreg_ratio);
    if ((status & SC_EOC) != 0 ? !eoc : eoc && s->sc_vbat_mv < (int32_t)EOC_RESTART_MV) {
        eoc = !eoc;
        log_printf("charge: %s at %lus, STATUS 0x%02x, VINREG %lumV;",
                   eoc ? "EOC" : "EOC cleared, charging again", s_now, status, (vinreg + 1u) * vinreg_ratio);
        log_values(s);
    }
    if (vin != vinreg) {
        if (i2c_write(&i2c_charger, SC8815_ADDR, SC_VINREG, vin)) {
            vinreg = vin;
        } else {
            stop(OFF, "SC8815 NACK writing VINREG", s_now, s);
        }
    }
    if (state == ON && input == IN_DOCK) {
        dock_ibus_follow(s, s_now);
    }
}

/*
 * pd.c asks for no more than 5 V (pd_hv_hold()) while the node, which follows USB-C, may reach where 9-12 V must not go:
 * the dock switch may conduct (the charge runs from the dock, or it was let go less than DOCK_OFF_TICKS ago: it closes
 * slowly), the reverse mode runs, or its 12 V has not come down yet (draining).
 */
static bool node_held(void)
{
    return (state == ON && input == IN_DOCK) || (dock_let_go && tick_now - dock_off_ticks < DOCK_OFF_TICKS)
           || state == OTG || draining;
}

void charge_tick(uint32_t ticks)
{
    const struct sense *s = sense_values();
    uint32_t s_now = ticks / 10u;
    struct pd_status pd;
    bool pd_hv;                         /* the PD contract is above 5 V */
    bool no_otg;                        /* the ban on 12 V: in the dock, or into a 9-12 V source */
    bool otg_may;
    bool usb_pd_wait;                   /* a USB-C source on CC whose PD is not settled: no USB-C charge starts */

    pd_status_get(&pd);
    pd_hv = pd.contract_mv > PD_SAFE_MV;
    no_otg = charge_docked() || dock_present(s) || pd_hv;
    /* not while PD negotiates either: a Request above 5 V may be on its way */
    otg_may = !no_otg && !(state == ON && input == IN_DOCK) && ticks - dock_off_ticks >= DOCK_OFF_TICKS
              && pd.state != PD_ST_NEGOTIATING;
    tick_now = ticks;
    pd_hv_hold(node_held());            /* set at once where it starts (start(), otg_start()); let go here */
    /* two readings in a row: VBUS is read every 100 ms, and one short dip must not throw the PD contract away */
    if (s->vin_mv < TS1C_EXT_POWER_MV) {
        if (vin_seen && vin_low) {
            vin_seen = false;
            pd_vbus_lost();             /* the source is gone: the search for the CC starts over, BC_LVL reads 0 */
        }
        vin_low = true;
    } else {
        vin_seen = true;
        vin_low = false;
    }
    if (state == OTG && no_otg && otg_req != OTG_STOP) {
        otg_stop(s, ticks);
        otg_req = OTG_START;            /* heat.c's request waits for the dock to go, or it drops it */
    } else if (otg_req == OTG_STOP || (otg_req == OTG_START && otg_may)) {
        enum otg_request req = otg_req;

        otg_req = OTG_NONE;
        if (req == OTG_START) {
            otg_start(s, s_now);
        } else if (state == OTG) {
            otg_stop(s, ticks);
        }
    }
    usb_pd_wait = s->bc_lvl != 0 && pd_waiting(&pd);
    switch (state) {
    case OFF:
        if (draining) {
            /*
             * 2 ticks hold an SC8815 reading (odd ticks) taken after the stop; under a contract above 5 V (one that went
             * up before the hold) the node must not be above the source, its voltage + 10 %
             */
            if (ticks - otg_stop_ticks < 2u
                || s->sc_vbus_mv >= (pd_hv ? (int32_t)(pd.contract_mv * 11u / 10u) : NODE_DRAINED_MV)) {
                break;
            }
            draining = false;
            log_printf("charge: node down to %ldmV %lus after otg, may charge\n", s->sc_vbus_mv,
                       (ticks - otg_stop_ticks) / 10u);
        }
        if ((s->bc_lvl != 0 || dock_can_charge(s)) && !usb_pd_wait && ntc_ok(s) && !pdtest_hold(s)) {
            start(s, &pd, s_now);
        }
        break;
    case ON:
        if (pdtest_hold(s)) {
            stop(OFF, "PD test: source on CC", s_now, s);
            break;
        }
        /* a change of input: the other one started in the same tick, so that heat.c never sees the input off */
        if (input == IN_DOCK && s->bc_lvl != 0 && !usb_pd_wait) {
            stop(OFF, "source on CC, start again from USB-C", s_now, s);
            if (ntc_ok(s)) {
                start(s, &pd, s_now);
            }
        } else if (input == IN_DOCK && dock_word_out()) {
            stop(OFF, "the station's word: out of the dock", s_now, s);
        } else if (input == IN_DOCK && !dock_present(s)) {
            stop(OFF, "dock gone", s_now, s);
        } else if (input == IN_USB && s->bc_lvl == 0 && dock_can_charge(s)) {
            stop(OFF, "no source on CC (BC_LVL 0), start again from the dock", s_now, s);
            if (ntc_ok(s)) {
                start(s, &pd, s_now);
            }
        } else if (input == IN_USB && s->bc_lvl == 0) {
            stop(OFF, "no source on CC (BC_LVL 0)", s_now, s);
        } else if (input == IN_USB && (ibus_set(usb_limit_ma(s, &pd)) != ibus_lim || pd.contract_mv != usb_pd_mv)) {
            stop(OFF, "BC_LVL or the PD contract changed, start again with its limit", s_now, s);
            if (ntc_ok(s) && !usb_pd_wait) {
                start(s, &pd, s_now);
            }
        } else if (input == IN_DOCK && vinreg_ratio_of(s->dock_mv) != vinreg_ratio) {
            stop(OFF, "the dock's voltage crossed 10.5 V, start again with its VINREG ratio", s_now, s);
            /* again from the dock only: a source on CC here still negotiates, and takes over once it is done (off) */
            if (ntc_ok(s) && s->bc_lvl == 0) {
                start(s, &pd, s_now);
            }
        } else if (s->ntc2_dc > NTC_STOP_DC) {
            stop(HOT, "supercap NTC above 50C", s_now, s);
        } else if (s->ntc2_dc <= NTC_OPEN_DC) {
            stop(OFF, "supercap NTC reads 0C, open", s_now, s);
        } else if (ticks % 10u == 6u) {
            upkeep(s, s_now);
        }
        break;
    case HOT:
        if (s->ntc2_dc < NTC_RESUME_DC) {
            state = OFF;
            log_printf("charge: supercap NTC below 40C at %lus, may start again\n", s_now);
        }
        break;
    case FAIL:
    case OTG:
        break;
    }
}

void charge_otg(bool on)
{
    if (on) {
        otg_req = OTG_START;
        return;
    }
    if (state == OTG) {
        R32_PB_OUT |= PIN_PSTOP;
    }
    otg_req = OTG_STOP;
}

bool charge_otg_active(void)
{
    return state == OTG;
}

bool charge_input_on(void)
{
    return state == ON;
}

bool charge_input_can_start(void)
{
    const struct sense *s = sense_values();
    enum state back = state == OTG ? otg_prev : state;

    if (back == HOT && s->ntc2_dc < NTC_RESUME_DC) {
        back = OFF;
    }
    return back == OFF && (s->bc_lvl != 0 || dock_can_charge(s)) && ntc_ok(s) && !pdtest_hold(s);
}

void charge_dock_word_set(bool in, uint16_t mv, uint16_t budget_ma, bool sleep)
{
    dock_word_valid = true;
    dock_word = in;
    dock_word_mv = mv;
    dock_word_budget_ma = budget_ma;
    dock_word_sleep = sleep;
}

void charge_dock_word_clear(void)
{
    dock_word_valid = false;
    dock_word_mv = 0;
    dock_word_budget_ma = 0;
    dock_word_sleep = false;
}

uint16_t charge_dock_word_mv(void)
{
    return dock_word_mv;
}

uint16_t charge_dock_word_budget_ma(void)
{
    return dock_word_budget_ma;
}

bool charge_dock_word_sleep(void)
{
    return dock_word_sleep;
}

bool charge_dock_hv(void)
{
    return state == ON && input == IN_DOCK && dock_hv_word(sense_values());
}

bool charge_usb_hv(void)
{
    return state == ON && input == IN_USB && usb_pd_mv >= TS1C_DOCK_HV_MV && usb_budget_ma >= DOCK_HV_BUDGET_MIN_MA;
}


uint32_t charge_usb_hv_mv(void)
{
    return usb_pd_mv;
}

uint32_t charge_usb_hv_budget_ma(void)
{
    return usb_budget_ma;
}

void charge_heat_pulse(bool on)
{
    if (on) {
        heat_gate = true;
        R32_PB_OUT |= PIN_PSTOP;
    } else {
        heat_gate = false;
        if (state == ON) {
            R32_PB_CLR = PIN_PSTOP;
        }
    }
}

bool charge_dock_unbudgeted(void)
{
    const struct sense *s = sense_values();

    return state == ON && input == IN_DOCK && s->dock_mv >= TS1C_DOCK_HV_MV && !dock_hv_word(s);
}

bool charge_dock_may_rise(void)
{
    return state == ON && input == IN_DOCK && dock_word_valid && dock_word && dock_word_mv != 0
           && dock_word_mv <= PD_SAFE_MV && tick_now - dock_start_ticks < DOCK_RISE_TICKS;
}

void charge_dock_share(bool on)
{
    share_wanted = on;
}

bool charge_dock_share_ready(void)
{
    return state == ON && share_set;
}

uint32_t charge_dock_heater_ma(void)
{
    return dock_word_mv * 1000u / HEATER_MOHM;
}

bool charge_dock_word_valid(void)
{
    return dock_word_valid;
}

bool charge_docked(void)
{
    return dock_word_valid ? dock_word : dock_present(sense_values());
}

uint8_t charge_state_code(void)
{
    static const uint8_t code[] = { 0, 1, 3, 4, 5 };    /* by enum state: off, on, hot, fail, otg */

    return state == ON && eoc ? 2u : code[state];
}

const char *charge_state(void)
{
    static const char *const name[] = { "off", "on", "eoc", "hot", "fail", "otg" };

    return name[charge_state_code()];
}

uint32_t charge_switches(void)
{
    uint32_t sw = 0;

    if (R32_PB_PIN & PIN_VIN_SWITCH) {
        sw |= TS1C_SW_USB;
    }
    if ((R8_TMR3_CTRL_MOD & RB_TMR_OUT_EN) && !(R32_PB_PIN & PIN_DOCK_LATCH)) {
        sw |= TS1C_SW_DOCK;
    }
    /* a heater pulse holds PSTOP at 1 for its length while the charge goes on (charge_heat_pulse()): still on */
    if ((state == ON && heat_gate) || !(R32_PB_PIN & PIN_PSTOP)) {   /* the gate first: TMR1 clears it before PSTOP */
        sw |= TS1C_SW_SC8815;
        if (state == OTG) {
            sw |= TS1C_SW_REVERSE;
        }
    }
    return sw;
}

uint32_t charge_vinreg_mv(void)
{
    return state == ON ? (vinreg + 1u) * vinreg_ratio : 0u;
}

uint32_t charge_ibus_lim_ma(void)
{
    return state == ON ? ibus_lim_ma(ibus_lim) : 0u;
}

#endif
