/*
 * Charging the supercapacitor from the USB-C input, see charge.h. Once a second, after sense.c has
 * measured that second (ADC on tick 1, SC8815 on 2, FUSB302 on 3):
 *   - off: a source on CC (BC_LVL >= 1) and the supercapacitor NTC above 0 and at or below 50 deg C start the
 *     charge: with PSTOP = 1 every register below is written and the block 0x00..0x0C read back,
 *     then PB4 = 1 (the input onto the SC8815's VBUS node) and PSTOP = 0, the order of usbc_PowerTask
 *     0xFE5C and charge_SetLimits 0x1B3E8. A NACK or a register that reads back otherwise leaves the
 *     charger stopped until reset (fail).
 *   - on / eoc: STATUS bit 1 (EOC) is followed and logged; the SC8815 ends the charge at EOC and starts
 *     it again below 95 % of 4.1 V by itself (DIS_TERM = 0); EOC needs both VBAT above 98 % of 4.1 V
 *     and the charging current below 1/10 of its limit. BC_LVL 0 (the source gone) or another BC_LVL
 *     (off, then started again with its limit), the NTC above 50 deg C or at 0 (open), or an SC8815
 *     that stops answering stop it: PSTOP = 1 first, then PB4 = 0.
 *   - hot: stopped by the NTC; back to off below 40 deg C, the pair ntc2_OvertempCheck 0xCF34 meant
 *     (docs/iron.md 1.5).
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"
#include "charge.h"
#include "i2c.h"
#include "sense.h"
#include "../common/log.h"

#define PIN_VIN_SWITCH  (1u << 4)   /* PB4: USB-C VBUS onto the SC8815's VBUS node, 1 = on */
#define PIN_PSTOP       (1u << 14)  /* PB14: SC8815 PSTOP, 1 = converter stopped */

#define SC8815_ADDR     0x74u
#define SC_VBAT_SET     0x00u
#define SC_IBUS_LIM     0x05u
#define SC_IBAT_LIM     0x06u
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
 * use, don't overwrite" in the datasheet keeps its reset value. IBUS_LIM is set from BC_LVL.
 */
static const struct {
    uint8_t reg, value;
} setup_table[] = {
    { SC_VBAT_SET, 0x00 },  /* no IR compensation, internal, 1S, VCELL 4.1 V */
    { SC_CTRL3, 0x23 },     /* AD_START, EOC at 1/10 of the limit, PFM (discharging only) */
    { SC_RATIO, 0x2A },     /* reserved bit 5 kept, IBAT 6x, IBUS 3x, VBAT_MON 5x, VBUS 12.5x */
    /*
     * EOC by IBUS, no trickle, auto-termination, internal FB, OVP off, reserved bit 0 kept. The stock
     * writes 0xC5, EOC by IBAT: below 1/10 of IBAT_LIM (0.3 A) the charge ends. A 5 V source gives the
     * supercapacitor less: on the bench port VINREG holds the input at 4.5 V and IBAT is 0.1-0.2 A, so
     * with 0xC5 the SC8815 reports EOC at once. By IBUS the end is 1/10 of the source's limit.
     */
    { SC_CTRL1, 0x45 },
    { SC_IBAT_LIM, 25 },    /* the stock's 3.1322 A through 0xEF58: (25 + 1) / 256 x 6 x 10 mV / 2 mOhm = 3.05 A */
    { SC_IBUS_LIM, 0 },     /* replaced by ibus_set() */
    { SC_CTRL0, 0x04 },     /* EN_OTG 0 (charging), VINREG 100x, 300 kHz, dead time 20 ns */
};
#define SETUP_STEPS     (sizeof(setup_table) / sizeof(setup_table[0]))

#define NTC_STOP_DC     500         /* above 50 deg C: stop */
#define NTC_RESUME_DC   400         /* below 40 deg C: may start again */
/*
 * 0 deg C is the bottom of the NTC table, what an open sensor reads (the pin pulled up): no charge, as
 * the stock's ntc2_OvertempCheck 0xCF34 sets a4f at or below 0.005 deg C (docs/iron.md 1.5).
 */
#define NTC_OPEN_DC     0

enum state { OFF, ON, HOT, FAIL };

static enum state state;
static bool eoc;
static uint8_t ibus_lim, status, status_before, status_after;    /* the last two: around the setup, PSTOP = 1 */
static uint8_t regs[SC_BLOCK];      /* the last read-back of 0x00..0x0C, also for ts1c.py read */

/* By BC_LVL 1..3 (default USB, 1.5 A, 3 A): mA. */
static const uint16_t source_ma[4] = { 0, 500, 1500, 3000 };

/* 0xF01C at 3x with RS1 = 5 mOhm: SET = I x 128 / 3 A - 1; 0.5, 1.5, 3 A -> 20, 63, 127. */
static uint8_t ibus_set(uint8_t bc_lvl)
{
    return (uint8_t)(source_ma[bc_lvl] * 128u / 3000u - 1u);
}

/* (SET + 1) / 256 x 3 x 10 mV / 5 mOhm, in mA. */
static uint32_t ibus_lim_ma(uint8_t set)
{
    return (set + 1u) * 6000u / 256u;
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
    state = next;
    eoc = false;
    log_printf("charge: stop at %lus, %s;", s_now, why);
    log_values(s);
}

static uint8_t setup_value(unsigned i, uint8_t ibus)
{
    return setup_table[i].reg == SC_IBUS_LIM ? ibus : setup_table[i].value;
}

/* With PSTOP = 1: the setup, read back; true if every register reads what it should. */
static bool setup(uint8_t bc_lvl)
{
    uint8_t ibus = ibus_set(bc_lvl);

    if (!i2c_read(&i2c_charger, SC8815_ADDR, SC_STATUS, &status_before, 1)) {
        log_printf("charge: SC8815 NACK reading STATUS, not charging until reset\n");
        return false;
    }
    for (unsigned i = 0; i < SETUP_STEPS; i++) {
        if (!i2c_write(&i2c_charger, SC8815_ADDR, setup_table[i].reg, setup_value(i, ibus))) {
            log_printf("charge: SC8815 NACK writing 0x%02x, not charging until reset\n", setup_table[i].reg);
            return false;
        }
    }
    if (!i2c_read(&i2c_charger, SC8815_ADDR, 0, regs, sizeof(regs))
        || !i2c_read(&i2c_charger, SC8815_ADDR, SC_STATUS, &status_after, 1)) {
        log_printf("charge: SC8815 NACK reading back, not charging until reset\n");
        return false;
    }
    for (unsigned i = 0; i < SETUP_STEPS; i++) {
        uint8_t reg = setup_table[i].reg;

        if (regs[reg] != setup_value(i, ibus)) {
            log_printf("charge: SC8815 0x%02x reads 0x%02x, written 0x%02x: not charging until reset\n",
                       reg, regs[reg], setup_value(i, ibus));
            return false;
        }
    }
    ibus_lim = ibus;
    return true;
}

static void start(const struct sense *s, uint32_t s_now)
{
    if (!setup(s->bc_lvl)) {
        state = FAIL;
        return;
    }
    R32_PB_OUT |= PIN_VIN_SWITCH;   /* the input once the charging mode is set, then the converter */
    R32_PB_CLR = PIN_PSTOP;
    state = ON;
    eoc = false;
    log_printf("charge: start at %lus, BC_LVL %u: IBUS_LIM %u (%lumA) IBAT_LIM %u (3047mA) VBAT 4.1V;"
               " 0x00-0x0C %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x;"
               " STATUS 0x%02x before the setup, 0x%02x after;",
               s_now, s->bc_lvl, ibus_lim, ibus_lim_ma(ibus_lim), regs[SC_IBAT_LIM], regs[0], regs[1],
               regs[2], regs[3], regs[4], regs[5], regs[6], regs[7], regs[8], regs[9], regs[10], regs[11],
               regs[12], status_before, status_after);
    log_values(s);
}

void charge_init(void)
{
    R32_PB_CLR = PIN_VIN_SWITCH;    /* push-pull 20 mA at 0, as GPIOB_ModeCfg(PB4, 4) of the stock */
    R32_PB_DIR |= PIN_VIN_SWITCH;
    R32_PB_PD_DRV |= PIN_VIN_SWITCH;
}

void charge_tick(uint32_t ticks)
{
    const struct sense *s = sense_values();
    uint32_t s_now = ticks / 10u;

    if (ticks % 10u != 6u) {
        return;
    }
    switch (state) {
    case OFF:
        if (s->bc_lvl != 0 && s->ntc2_dc > NTC_OPEN_DC && s->ntc2_dc <= NTC_STOP_DC) {
            start(s, s_now);
        }
        break;
    case ON:
        if (s->bc_lvl == 0) {
            stop(OFF, "no source on CC (BC_LVL 0)", s_now, s);
        } else if (ibus_set(s->bc_lvl) != ibus_lim) {
            stop(OFF, "BC_LVL changed, start again with its limit", s_now, s);
        } else if (s->ntc2_dc > NTC_STOP_DC) {
            stop(HOT, "supercap NTC above 50C", s_now, s);
        } else if (s->ntc2_dc <= NTC_OPEN_DC) {
            stop(OFF, "supercap NTC reads 0C, open", s_now, s);
        } else if (!i2c_read(&i2c_charger, SC8815_ADDR, SC_STATUS, &status, 1)) {
            stop(OFF, "SC8815 NACK reading STATUS", s_now, s);
        } else if (((status & SC_EOC) != 0) != eoc) {
            eoc = !eoc;
            log_printf("charge: %s at %lus, STATUS 0x%02x;", eoc ? "EOC" : "EOC cleared, charging again",
                       s_now, status);
            log_values(s);
        }
        break;
    case HOT:
        if (s->ntc2_dc < NTC_RESUME_DC) {
            state = OFF;
            log_printf("charge: supercap NTC below 40C at %lus, may start again\n", s_now);
        }
        break;
    case FAIL:
        break;
    }
}

const char *charge_state(void)
{
    static const char *const name[] = { "off", "on", "hot", "fail" };

    return state == ON && eoc ? "eoc" : name[state];
}

#endif
