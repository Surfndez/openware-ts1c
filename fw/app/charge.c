/*
 * Charging the supercapacitor from the USB-C input or the dock, see charge.h. Once a second, after sense.c has
 * measured that second (ADC on tick 1, SC8815 on 2, FUSB302 on 3):
 *   - off: a source on CC (BC_LVL >= 1) or the dock present (its contacts read DOCK_MIN_MV or more), and the
 *     supercapacitor NTC above 0 and at or below 50 deg C start the charge, from USB-C if it has a source, else from
 *     the dock: with PSTOP = 1 every register below is written and the block 0x00..0x0C read back, then the input's
 *     switch on and PSTOP = 0, the order of usbc_PowerTask 0xFE5C and charge_SetLimits 0x1B3E8. The USB-C switch is
 *     PB4 = 1 (the input onto the SC8815's VBUS node); the dock's is TMR3 on PA2 at 500 Hz, 1 % (dock_PowerTask
 *     0x10F3C step 0x0D) with PB8 pulled low for 10 ms while it runs (step 0x0C: a high PB8 holds the switch off),
 *     with PB4 left 0. USB-C comes first: through an open dock switch the node, fed from USB-C, keeps the contacts above
 *     4 V when the iron is lifted, so with the switch off the contacts read the station's own voltage. A NACK or a
 *     register that reads back otherwise leaves the charger stopped until reset (fail).
 *   - on / eoc: VINREG is moved to follow VBAT (vinreg_set()); STATUS bit 1 (EOC) is followed and
 *     logged; the SC8815 ends the charge at EOC and starts it again below 95 % of 4.1 V by itself
 *     (DIS_TERM = 0); EOC needs both VBAT above 98 % of 4.1 V and the charging current below 1/10 of
 *     its limit. A change of input stops it and starts it again from the other input in the same tick: a source
 *     appearing on CC while charging from the dock, or BC_LVL 0 (the source gone) while charging from USB-C with the
 *     dock present. BC_LVL 0 out of the dock, another BC_LVL (off, then started again with its limit), the dock gone
 *     while charging from it, the NTC above 50 deg C or at 0 (open), an SC8815 that stops answering, or a NACK
 *     writing VINREG stop it: PSTOP = 1 first, then both input switches off; the dock switch's off is TMR3 cleared
 *     (no edges) and PB8 an output at 1, as the stock holds it out of the dock.
 *   - hot: stopped by the NTC; back to off below 40 deg C, the pair ntc2_OvertempCheck 0xCF34 meant
 *     (docs/iron.md 1.5).
 *   - otg: asked for by charge_otg(true), from any state; the request waits while the iron is docked (charge_docked())
 *     or its contacts read DOCK_MIN_MV or more (no reverse mode in the dock: the stock heats there only above 18 V, and
 *     through an open dock switch 12 V would reach the station), while the charge runs from the dock (it stops by
 *     itself once the dock goes), and for DOCK_OFF_TICKS after the dock switch was let go (it closes slowly). A
 *     running reverse mode is stopped here the tick either of the two becomes true, and its request stays waiting.
 *     The charge stopped as above, the PB4 pin must read 0 and the TMR3 output on PA2 must be off, then with PSTOP = 1
 *     otg_table is written and read back, PSTOP = 0: 12 V out of VBUS, the stock's
 *     limits (5 A out of the node, 10 A out of the supercapacitor). Nothing else is checked while it runs. charge_otg(false) sets PSTOP = 1, then CTRL0 is
 *     written to 0x04 (EN_OTG 0) and the state before otg comes back (hot and fail stay what they were).
 *     The charge starts again through its usual setup (CTRL0 0x14 among it), but only once a reading taken after the stop shows the
 *     node below NODE_DRAINED_MV.
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"
#include "charge.h"
#include "i2c.h"
#include "ironos.h"
#include "sense.h"
#include "../common/board.h"
#include "../common/log.h"

#define PIN_VIN_SWITCH  (1u << 4)   /* PB4: USB-C VBUS onto the SC8815's VBUS node, 1 = on */
#define PIN_PSTOP       (1u << 14)  /* PB14: SC8815 PSTOP, 1 = converter stopped */
#define PIN_DOCK_SWITCH (1u << 2)   /* PA2: TMR3 PWM, the edges pump the dock input switch on; no edges = off */
#define PIN_DOCK_LATCH  (1u << 8)   /* PB8: high holds the dock switch off and stays high until pulled low */

/* dock_PowerTask 0x10F3C takes the dock as present above 4 V on its contacts (PA12 x 11) */
#define DOCK_MIN_MV     4000
#define DOCK_MA         1000        /* the input current limit from the dock */
#define DOCK_PWM_PERIOD 64000u      /* 500 Hz at 32 MHz, timers_Init 0xFDC0 */
#define DOCK_PWM_DUTY   640u        /* 1 %, tmr3_SetDuty 0xF6CC in the dock */
#define DOCK_LATCH_MS   10u         /* PB8 held low; on the bench a ~2 ms low cleared it */
/* no reverse mode this long after the dock switch was let go: on the bench the node was at the USB-C level in 62 ms */
#define DOCK_OFF_TICKS  10u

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

/*
 * The charging setup of the stock, in its order (sc_Init 0xEC98, then sc_SetMode(1, ...) 0xED0C; the
 * EN_OTG write and VBUSREF of sc_Init are for discharging and left out). Every bit marked "internal
 * use, don't overwrite" in the datasheet keeps its reset value. IBUS_LIM is set from BC_LVL, from the dock to
 * DOCK_MA. VINREG,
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
    { SC_IBAT_LIM, 25 },    /* the stock's 3.1322 A through 0xEF58: (25 + 1) / 256 x 6 x 10 mV / 2 mOhm = 3.05 A */
    { SC_IBUS_LIM, 0 },     /* replaced by ibus_set() */
    { SC_VINREG, 0 },       /* replaced by vinreg_set(), at VINREG_RATIO 40x below */
    { SC_CTRL0, 0x14 },     /* EN_OTG 0 (charging), VINREG 40x (the datasheet's choice below 12 V), 300 kHz, dead time 20 ns */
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

enum state { OFF, ON, HOT, FAIL, OTG };
enum otg_request { OTG_NONE, OTG_START, OTG_STOP };
enum input { IN_USB, IN_DOCK };

static enum state state;
static enum input input;            /* the one the charge runs from, while on */
static bool eoc;
static enum otg_request otg_req;
static enum state otg_prev;         /* the state otg_stop() goes back to: off, hot or fail */
static bool draining;               /* after otg: no charge until the node has come down */
static uint32_t otg_stop_ticks;
static uint32_t tick_now;           /* the tick of the running charge_tick() */
static uint32_t dock_off_ticks;     /* the tick stop() let the dock switch go; 0 at the reset */
static bool dock_word_valid;        /* the station's word arrived during the current link ... */
static bool dock_word;              /* ... and says: in the dock */
static uint8_t ibus_lim, vinreg, status, status_before, status_after;    /* the last two: around the setup, PSTOP = 1 */
static uint8_t regs[SC_BLOCK];      /* the last read-back of 0x00..0x0C, also for ts1c.py read */

/*
 * By BC_LVL 1..3 (default USB, 1.5 A, 3 A): mA. Default USB is taken as 2 A, not 0.5 A: a USB-A to USB-C
 * cable announces it through the resistor in its plug whatever the port can give (docs/SPEC.md). Any
 * other default USB source gets 2 A too: one that cannot give it either sags, and VINREG holds the node,
 * or cuts its output on overcurrent.
 */
static const uint16_t source_ma[4] = { 0, 2000, 1500, 3000 };

/* 0xF01C at 3x with RS1 = 5 mOhm: SET = I x 128 / 3 A - 1; 2, 1.5, 3, 1 A -> 84, 63, 127, 41. */
static uint8_t ibus_set(uint32_t ma)
{
    return (uint8_t)(ma * 128u / 3000u - 1u);
}

/* The contacts read the dock's voltage; only "the dock can charge" and the second ban on 12 V rest on this alone. */
static bool dock_present(const struct sense *s)
{
    return s->dock_mv >= DOCK_MIN_MV;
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

#define VINREG_MIN_MV   3720        /* SET 92 */
#define VINREG_MAX_MV   4480        /* SET 111, the datasheet's 0x6F at 40x */
#define VINREG_ABOVE_MV 300

/*
 * VINREG at 40x: SET = mV / 40 - 1, rounded up, for VINREG_ABOVE_MV over the supercapacitor within
 * VINREG_MIN_MV..VINREG_MAX_MV. With the node held at a fixed 3.72 V the SC8815 stopped charging once
 * the supercapacitor reached ~3.6 V and did not start again; after a reset it stopped again within
 * seconds (docs/iron.md 1.7).
 */
static uint8_t vinreg_set(int32_t vbat_mv)
{
    int32_t mv = vbat_mv + VINREG_ABOVE_MV;

    if (mv < VINREG_MIN_MV) {
        mv = VINREG_MIN_MV;
    } else if (mv > VINREG_MAX_MV) {
        mv = VINREG_MAX_MV;
    }
    return (uint8_t)((mv + 39) / 40 - 1);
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
    R32_PB_OUT |= PIN_PSTOP;        /* the converter first, then the input */
    R32_PB_CLR = PIN_VIN_SWITCH;
    dock_switch_off();
    if (state == ON && input == IN_DOCK) {
        dock_off_ticks = tick_now;
    }
    state = next;
    eoc = false;
    log_printf("charge: stop at %lus, %s, VINREG %umV;", s_now, why, (vinreg + 1u) * 40u);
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

static void start(const struct sense *s, uint32_t s_now)
{
    struct reg_value table[SETUP_STEPS];
    enum input from = s->bc_lvl != 0 ? IN_USB : IN_DOCK;
    uint8_t ibus = ibus_set(from == IN_DOCK ? DOCK_MA : source_ma[s->bc_lvl]);
    uint8_t vin = vinreg_set(s->sc_vbat_mv);

    for (unsigned i = 0; i < SETUP_STEPS; i++) {
        table[i].reg = setup_table[i].reg;
        table[i].value = setup_table[i].reg == SC_IBUS_LIM ? ibus
                       : setup_table[i].reg == SC_VINREG ? vin : setup_table[i].value;
    }
    if (!setup(table, SETUP_STEPS)) {
        state = FAIL;
        log_printf("charge: not charging until reset\n");
        return;
    }
    ibus_lim = ibus;
    vinreg = vin;
    input = from;
    /* the input once the charging mode is set, then the converter */
    if (from == IN_DOCK) {
        dock_switch_on();
    } else {
        R32_PB_OUT |= PIN_VIN_SWITCH;
    }
    R32_PB_CLR = PIN_PSTOP;
    state = ON;
    eoc = false;
    if (from == IN_DOCK) {
        log_printf("charge: start at %lus from the dock, %ldmV:", s_now, s->dock_mv);
    } else {
        log_printf("charge: start at %lus from USB-C, BC_LVL %u:", s_now, s->bc_lvl);
    }
    log_printf(" IBUS_LIM %u (%lumA) IBAT_LIM %u (%lumA) VBAT 4.1V;", ibus_lim, ibus_lim_ma(ibus_lim),
               regs[SC_IBAT_LIM], ibat_lim_ma(regs[SC_IBAT_LIM]));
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

void charge_tick(uint32_t ticks)
{
    const struct sense *s = sense_values();
    uint32_t s_now = ticks / 10u;
    bool no_otg = charge_docked() || dock_present(s);   /* the ban on 12 V */
    bool otg_may = !no_otg && !(state == ON && input == IN_DOCK) && ticks - dock_off_ticks >= DOCK_OFF_TICKS;

    tick_now = ticks;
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
    if (ticks % 10u != 6u) {
        return;
    }
    switch (state) {
    case OFF:
        if (draining) {
            /* 10 ticks hold an SC8815 reading (tick 2) taken after the stop */
            if (ticks - otg_stop_ticks < 10u || s->sc_vbus_mv >= NODE_DRAINED_MV) {
                break;
            }
            draining = false;
            log_printf("charge: node down to %ldmV %lus after otg, may charge\n", s->sc_vbus_mv,
                       (ticks - otg_stop_ticks) / 10u);
        }
        if ((s->bc_lvl != 0 || dock_present(s)) && ntc_ok(s)) {
            start(s, s_now);
        }
        break;
    case ON:
        /* a change of input: the other one started in the same tick, so that heat.c never sees the input off */
        if (input == IN_DOCK && s->bc_lvl != 0) {
            stop(OFF, "source on CC, start again from USB-C", s_now, s);
            if (ntc_ok(s)) {
                start(s, s_now);
            }
        } else if (input == IN_DOCK && !dock_present(s)) {
            stop(OFF, "dock gone", s_now, s);
        } else if (input == IN_USB && s->bc_lvl == 0 && dock_present(s)) {
            stop(OFF, "no source on CC (BC_LVL 0), start again from the dock", s_now, s);
            if (ntc_ok(s)) {
                start(s, s_now);
            }
        } else if (input == IN_USB && s->bc_lvl == 0) {
            stop(OFF, "no source on CC (BC_LVL 0)", s_now, s);
        } else if (input == IN_USB && ibus_set(source_ma[s->bc_lvl]) != ibus_lim) {
            stop(OFF, "BC_LVL changed, start again with its limit", s_now, s);
        } else if (s->ntc2_dc > NTC_STOP_DC) {
            stop(HOT, "supercap NTC above 50C", s_now, s);
        } else if (s->ntc2_dc <= NTC_OPEN_DC) {
            stop(OFF, "supercap NTC reads 0C, open", s_now, s);
        } else if (!i2c_read(&i2c_charger, SC8815_ADDR, SC_STATUS, &status, 1)) {
            stop(OFF, "SC8815 NACK reading STATUS", s_now, s);
        } else {
            uint8_t vin = vinreg_set(s->sc_vbat_mv);

            if (((status & SC_EOC) != 0) != eoc) {
                eoc = !eoc;
                log_printf("charge: %s at %lus, STATUS 0x%02x, VINREG %umV;",
                           eoc ? "EOC" : "EOC cleared, charging again", s_now, status, (vinreg + 1u) * 40u);
                log_values(s);
            }
            if (vin != vinreg) {
                if (i2c_write(&i2c_charger, SC8815_ADDR, SC_VINREG, vin)) {
                    vinreg = vin;
                } else {
                    stop(OFF, "SC8815 NACK writing VINREG", s_now, s);
                }
            }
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
    return back == OFF && (s->bc_lvl != 0 || dock_present(s)) && ntc_ok(s);
}

void charge_dock_word_set(bool in)
{
    dock_word_valid = true;
    dock_word = in;
}

void charge_dock_word_clear(void)
{
    dock_word_valid = false;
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
    if (!(R32_PB_PIN & PIN_PSTOP)) {
        sw |= TS1C_SW_SC8815;
        if (state == OTG) {
            sw |= TS1C_SW_REVERSE;
        }
    }
    return sw;
}

uint32_t charge_vinreg_mv(void)
{
    return state == ON ? (vinreg + 1u) * 40u : 0u;
}

uint32_t charge_ibus_lim_ma(void)
{
    return state == ON ? ibus_lim_ma(ibus_lim) : 0u;
}

#endif
