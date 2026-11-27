/*
 * The CH579's ADC as the stock firmware reads a voltage (app_ADC_ReadVolt 0x569C of the iron, adc_read_volts 0x6238
 * of the station): for the iron's sense.c and the station's dock_station.c.
 */

#ifndef ADC_H
#define ADC_H

#include <stdint.h>

#define PGA_M12DB       0u
#define PGA_M6DB        1u
#define PGA_0DB         2u

struct adc_value {
    uint16_t raw;                   /* averaged count before the calibration */
    uint8_t  gain;
    int32_t  uv;
};

/* One conversion dropped, then ADC_AVERAGE averaged, of channel with R8_ADC_CFG = cfg. */
uint16_t adc_average(uint8_t channel, uint8_t cfg);

/* 0 dB, then -6 dB and -12 dB while the count is at the top; calibrated; in uV. */
void adc_measure(uint8_t channel, struct adc_value *v);

#endif
