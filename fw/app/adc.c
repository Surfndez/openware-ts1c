/*
 * The ADC, see adc.h. Built for both boards.
 */

#include <stdint.h>

#include "CH579SFR.h"
#include "adc.h"
#include "../common/board.h"

#define ADC_OVER        0xFFBu      /* app_ADC_ReadVolt 0x569C: at or above it, the next lower gain */
#define ADC_AVERAGE     8u          /* conversions averaged after one dropped (datasheet 15.3.1) */
#define VREF_UV         1065000     /* app_ADC_ReadVolt */

/* ADC_DataCalib_Fine of the WCH SDK by PGA gain, as app_ADC_ReadVolt applies it: (raw * K + B) >> 10. */
static const uint16_t cal_k[3] = { 996, 997, 998 };
static const uint32_t cal_b[3] = { 57025, 57098, 55429 };

/*
 * One conversion. The BLE library samples the temperature sensor from its interrupt (ll_hw_temp_sample
 * calls cfg.tsCB, ble.c chip_temperature_raw): it puts channel and configuration back, but a conversion
 * of ours under way would end with its result, so each conversion runs with interrupts off (~5 us).
 */
static uint16_t adc_convert(uint8_t channel, uint8_t cfg)
{
    uint32_t primask = irq_save();
    uint16_t value;

    R8_ADC_CHANNEL = channel;
    R8_ADC_CFG = cfg;
    R8_ADC_CONVERT = RB_ADC_START;
    while (R8_ADC_CONVERT & RB_ADC_START) {
    }
    value = R16_ADC_DATA & RB_ADC_DATA;
    irq_restore(primask);
    return value;
}

uint16_t adc_average(uint8_t channel, uint8_t cfg)
{
    uint32_t sum = 0;

    (void)adc_convert(channel, cfg);
    for (unsigned i = 0; i < ADC_AVERAGE; i++) {
        sum += adc_convert(channel, cfg);
    }
    return (uint16_t)((sum + ADC_AVERAGE / 2u) / ADC_AVERAGE);
}

void adc_measure(uint8_t channel, struct adc_value *v)
{
    uint8_t gain = PGA_0DB;
    int32_t c;

    for (;;) {
        v->raw = adc_average(channel, RB_ADC_POWER_ON | RB_ADC_BUF_EN | (uint8_t)(gain << 4));
        if (v->raw < ADC_OVER || gain == PGA_M12DB) {
            break;
        }
        gain--;
    }
    v->gain = gain;
    c = (int32_t)((v->raw * cal_k[gain] + cal_b[gain]) >> 10);
    if (gain == PGA_0DB) {
        v->uv = c * (VREF_UV / 8) / 256;                    /* c / 2048 * Vref */
    } else if (gain == PGA_M6DB) {
        v->uv = c * (VREF_UV / 8) / 128 - VREF_UV;          /* (c / 1024 - 1) * Vref */
    } else {
        v->uv = c * (VREF_UV / 8) / 64 - 3 * VREF_UV;       /* (c / 512 - 3) * Vref */
    }
}
