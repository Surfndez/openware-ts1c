/*
 * What the iron measures, nothing heats or charges (sense.c): the CH579 ADC (USB-C VBUS on PA5, the
 * dock contacts on PA12, the cold-junction NTC on PA4, the thermocouple on PA15, the supercapacitor
 * NTC on PA8, the chip's own temperature sensor), the SC8815's ADC, the accelerometer and the CC line
 * of the FUSB302. The station builds none of it.
 */

#ifndef SENSE_H
#define SENSE_H

#include <stdbool.h>
#include <stdint.h>

/* The values BulkData carries (ble_iron.c), then those charge.c works from. */
struct sense {
    int32_t  tip_dc;                /* tip temperature, 0.1 deg C (stock formula, cold junction added) */
    int32_t  tip_uv;                /* PA15, the thermocouple amplifier's output, uV */
    int32_t  vin_mv;                /* USB-C VBUS: PA5 x 11 */
    int32_t  handle_dc;             /* cold-junction NTC, 0.1 deg C */
    uint32_t move_ds;               /* main loop time of the last movement, 0.1 s; 0 = none yet */
    int32_t  ntc2_dc;               /* supercapacitor NTC (PA8), 0.1 deg C, within 0..110 deg C */
    int32_t  sc_vbus_mv;            /* SC8815 ADC, the last good reading */
    int32_t  sc_vbat_mv;
    int32_t  sc_ibus_ma;
    int32_t  sc_ibat_ma;
    uint8_t  bc_lvl;                /* FUSB302 BC_LVL of the CC line with Rp; 0 also when it does not answer */
};

#if defined(BOARD_IRON)

/*
 * Once, before ble_init(): probe the SC8815 with /CE as the board leaves it, then PSTOP (PB14) = 1
 * and /CE (PB15) = 0, so the SC8815 goes to standby (no switching, I2C on) until charge.c starts it;
 * read the FUSB302's device id and power its measure block; identify and set up the accelerometer as
 * the stock does.
 */
void sense_init(void);

/*
 * Call on every tick of the main loop with the tick count (0.1 s): one measurement step per tick,
 * each source once a second, and the log line once a minute.
 */
void sense_tick(uint32_t ticks);

const struct sense *sense_values(void);

/*
 * The SC8815 ADC block read now, converted with the RATIO last read by the once-a-second step:
 * out[] = VBUS mV, VBAT mV, IBUS mA, IBAT mA. False if it does not answer. The values above are left alone.
 */
bool sense_sc_sample(int32_t out[4]);

/* PA15 (the thermocouple amplifier's output) measured now, uV; the values above are left alone. */
int32_t sense_tc_uv(void);

#endif

#endif
