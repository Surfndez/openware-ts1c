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

/* The values BulkData and the telemetry characteristic carry (ble_iron.c), then those charge.c works from. */
struct sense {
    int32_t  tip_dc;                /* tip temperature, 0.1 deg C (stock formula, cold junction and sense_tip_zero() added) */
    int32_t  tip_uv;                /* PA15, the thermocouple amplifier's output, uV */
    int32_t  vin_mv;                /* USB-C VBUS: PA5 x 11 */
    int32_t  dock_mv;               /* dock contacts: PA12 x 11 */
    int32_t  handle_dc;             /* cold-junction NTC, 0.1 deg C */
    uint32_t move_ds;               /* main loop time of the last movement, 0.1 s; 0 = none yet */
    int32_t  ntc2_dc;               /* supercapacitor NTC (PA8), 0.1 deg C, within 0..110 deg C */
    int32_t  chip_dc;               /* the chip's own temperature sensor, 0.1 deg C; 0 without calibration data */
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

/* The SC8815 answered at sense_tick()'s last reading of it, so the sc_ values are current, not left from before. */
bool sense_sc_ok(void);

/* PA15 (the thermocouple amplifier's output) measured now, uV; the values above are left alone. */
int32_t sense_tc_uv(void);

/*
 * The tip temperature, 0.1 deg C, of a PA15 reading in uV: the stock formula with the cold junction last measured,
 * plus the zero of sense_tip_zero().
 */
int32_t sense_tip_dc(int32_t uv);

/* The cold-junction zero, 0.1 deg C, added to every tip reading from now on (heat.c, once after the reset). */
void sense_tip_zero(int32_t dc);

/*
 * heat.c takes over the tip values while it heats: the once-a-second step no longer reads PA15 (it would land
 * inside a heater pulse) and the tip values are those of the last uv set here, until sense_tip_release(); the
 * sense: line then shows 0 for the gain and raw code of PA15.
 */
void sense_tip_set(int32_t uv);
void sense_tip_release(void);

#endif

#endif
