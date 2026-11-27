/*
 * Steps 1 and 2 of heating, see heat.h. PA3, PA6 and PB1 are held at 0; only a pulse request in otg drives
 * PA3, from TMR0, for one 100 ms pulse.
 *   - off: the reverse mode stopped (PSTOP = 1 through charge_otg(false), if it runs) and PB0 = 0,
 *     written by the USB handler itself; charging goes on as usual.
 *   - rtip: once a second the current source PB0 is switched on (tick 7), PA15 measured with it on
 *     (tick 8), PB0 off and PA15 measured again (tick 9); the tip resistance is the difference, as the
 *     stock's tip_MeasureStep 0x9774 computes it: R = dV x 1000 / 91 / 0.45 x 0.818 Ohm. sense.c's own
 *     ADC step is tick 1, so it never sees PB0 high.
 *   - otg: the SC8815 as a 6 V source (charge.c), its values logged once a second from the first full
 *     second after it started, so that the first line already holds a reading taken in reverse mode.
 *   - pulse (a request in otg, not a mode): one 100 ms heater pulse out of the 6 V node, PA3 driven by TMR0 at
 *     100 kHz, 50 %, as the stock's heat_TMR0_On50 0x585C (timers_Init 0xFDC0, TMR0_PWMInit 0xFD08); PB1
 *     and PA6 stay 0. The node must read at least PULSE_VBUS_MV right before it. The tip, the SC8815
 *     voltages and currents are read before, during and after it; the main loop waits for the pulse and
 *     the 50 ms after it, and the tip is then read 0.1 .. 1.0 s after the pulse.
 * A new mode turns the previous one off first and is applied on the next tick.
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"
#include "charge.h"
#include "heat.h"
#include "sense.h"
#include "../common/board.h"
#include "../common/log.h"
#include "../common/ts1c.h"

#define PIN_ISRC        (1u << 0)   /* PB0: the tip resistance current source */
#define PIN_HEAT_B      (1u << 1)   /* PB1: heater output, held at 0 */
#define PIN_HEAT_A      ((1u << 3) | (1u << 6))     /* PA3, PA6: heater outputs, held at 0 */

#define PULSE_MS        100u
#define AFTER_MS        50u         /* the stock measures ~45 ms after a pulse */
#define AFTER_N         10u         /* tip readings, one per tick, after that */
#define PULSE_VBUS_MV   5500        /* the node must hold at least this for a pulse */
#define TMR0_PERIOD     320u        /* 100 kHz at 32 MHz */
#define TMR0_DUTY       160u        /* 50 % */

enum mode { MODE_OFF = HEAT_OFF, MODE_RTIP = HEAT_RTIP, MODE_OTG = HEAT_OTG };

static enum mode mode;
static enum mode requested;
static bool pending;
static bool pins_ready;
static bool isrc_on;                /* PB0 set by this cycle's tick 7 */
static bool on_taken;
static int32_t on_uv;
static bool otg_seen;               /* charge.c reported the reverse mode running ... */
static uint32_t otg_since;          /* ... since this tick */
static bool pulse_req;
static unsigned after_left;         /* tip readings still to take after a pulse; 0 = none running */
static bool after_late;             /* the first tick after a pulse comes right after it: skipped */
static int32_t tip_after50;
static int32_t tip_after[AFTER_N];

/*
 * Push-pull 20 mA at 0: the stock's idle heater state (GPIOA_ModeCfg(PA3, 4), GPIOA_ModeCfg(PA6, 4),
 * GPIOB_ModeCfg(PB1, 4); heat_Stop 0x5F88 drives them 0) and PB0 as adcpins_Init 0x10702 sets it.
 */
static void pins_init(void)
{
    R32_PA_CLR = PIN_HEAT_A;
    R32_PA_DIR |= PIN_HEAT_A;
    R32_PA_PD_DRV |= PIN_HEAT_A;
    R32_PB_CLR = PIN_HEAT_B | PIN_ISRC;
    R32_PB_DIR |= PIN_HEAT_B | PIN_ISRC;
    R32_PB_PD_DRV |= PIN_HEAT_B | PIN_ISRC;
    pins_ready = true;
}

/*
 * TMR0 back to its reset value RB_TMR_ALL_CLEAR: output and count off, the duty FIFO (8 deep) emptied, PA3
 * back to its GPIO level 0. Also ends a pulse request and the series after one.
 */
static void pulse_abort(void)
{
    R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR;
    pulse_req = false;
    after_left = 0;
    after_late = false;
}

bool heat_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len)
{
    (void)data;
    if (req->bRequest != REQ_HEAT || len != 0 || req->wValue > HEAT_PULSE) {
        return false;
    }
    if (req->wValue == HEAT_OFF) {
        pulse_abort();
        charge_otg(false);
        R32_PB_CLR = PIN_ISRC;
        isrc_on = false;
        on_taken = false;
        otg_seen = false;
        mode = MODE_OFF;
        pending = false;
        log_printf("heat: mode off\n");
    } else if (req->wValue == HEAT_PULSE) {
        if (mode != MODE_OTG) {
            return false;
        }
        pulse_req = true;
    } else {
        requested = (enum mode)req->wValue;
        pending = true;
    }
    return true;
}

static void apply(void)
{
    pending = false;
    pulse_abort();
    if (mode == MODE_OTG) {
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
    if (mode == MODE_OTG) {
        charge_otg(true);
    }
    log_printf("heat: mode %s\n", mode == MODE_RTIP ? "rtip" : "otg");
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
        log_printf("heat: rtip on %lduV off %lduV R %ldmOhm\n", on_uv, off_uv, (on_uv - off_uv) * 409 / 20475);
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
    /* The node checked on a reading taken now, not on the last 1 Hz one. */
    if (!sense_sc_sample(before) || before[0] < PULSE_VBUS_MV) {
        log_printf("heat: pulse refused at %lus: vbus %ldmV right before it, needs %dmV (0: SC8815 NACK)\n",
                   s_now, before[0], PULSE_VBUS_MV);
        return;
    }
    /* The datasheet's PWM steps from the cleared state pulse_abort() or the reset leaves. */
    R32_TMR0_CNT_END = TMR0_PERIOD;
    R8_TMR0_CTRL_MOD = 0;
    R32_TMR0_FIFO = TMR0_DUTY;
    last = SYST_CVR;
    R8_TMR0_CTRL_MOD = RB_TMR_OUT_EN | RB_TMR_COUNT_EN;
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

void heat_tick(uint32_t ticks)
{
    const struct sense *s = sense_values();
    bool reading;

    if (pending) {
        apply();
    }
    if (mode == MODE_RTIP) {
        rtip_tick(ticks % 10u);
        return;
    }
    if (mode != MODE_OTG) {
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
    /* 10 ticks after the start hold an SC8815 reading (tick 2) taken in reverse mode, with its RATIO */
    reading = otg_seen && ticks - otg_since >= 10u;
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
