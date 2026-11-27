/*
 * Step 1 of heating, see heat.h. No heater output is ever set to 1; PA3, PA6 and PB1 are only held at 0.
 *   - off: the reverse mode stopped (PSTOP = 1 through charge_otg(false), if it runs) and PB0 = 0,
 *     written by the USB handler itself; charging goes on as usual.
 *   - rtip: once a second the current source PB0 is switched on (tick 7), PA15 measured with it on
 *     (tick 8), PB0 off and PA15 measured again (tick 9); the tip resistance is the difference, as the
 *     stock's tip_MeasureStep 0x9774 computes it: R = dV x 1000 / 91 / 0.45 x 0.818 Ohm. sense.c's own
 *     ADC step is tick 1, so it never sees PB0 high.
 *   - otg: the SC8815 as a 6 V source (charge.c), its values logged once a second from the first full
 *     second after it started, so that the first line already holds a reading taken in reverse mode.
 * A new mode turns the previous one off first and is applied on the next tick.
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"
#include "charge.h"
#include "heat.h"
#include "sense.h"
#include "../common/log.h"
#include "../common/ts1c.h"

#define PIN_ISRC        (1u << 0)   /* PB0: the tip resistance current source */
#define PIN_HEAT_B      (1u << 1)   /* PB1: heater output, held at 0 */
#define PIN_HEAT_A      ((1u << 3) | (1u << 6))     /* PA3, PA6: heater outputs, held at 0 */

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

bool heat_usb_out(const struct usb_setup *req, const uint8_t *data, uint16_t len)
{
    (void)data;
    if (req->bRequest != REQ_HEAT || len != 0 || req->wValue > HEAT_OTG) {
        return false;
    }
    if (req->wValue == HEAT_OFF) {
        charge_otg(false);
        R32_PB_CLR = PIN_ISRC;
        isrc_on = false;
        on_taken = false;
        otg_seen = false;
        mode = MODE_OFF;
        pending = false;
        log_printf("heat: mode off\n");
    } else {
        requested = (enum mode)req->wValue;
        pending = true;
    }
    return true;
}

static void apply(void)
{
    pending = false;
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

void heat_tick(uint32_t ticks)
{
    const struct sense *s = sense_values();

    if (pending) {
        apply();
    }
    if (mode == MODE_RTIP) {
        rtip_tick(ticks % 10u);
        return;
    }
    if (mode != MODE_OTG || !charge_otg_active()) {
        otg_seen = false;
        return;
    }
    if (!otg_seen) {
        otg_seen = true;
        otg_since = ticks;
    }
    /* 10 ticks after the start hold an SC8815 reading (tick 2) taken in reverse mode */
    if (ticks % 10u == 7u && ticks - otg_since >= 10u) {
        log_printf("heat: otg %lus vbus %ldmV vin %ldmV vbat %ldmV ibus %ldmA ibat %ldmA\n", ticks / 10u,
                   s->sc_vbus_mv, s->vin_mv, s->sc_vbat_mv, s->sc_ibus_ma, s->sc_ibat_ma);
    }
}

#endif
