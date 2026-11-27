/*
 * The iron's measurements, see sense.h. Nothing here heats, charges or switches a power path: of the
 * power pins only PSTOP (PB14, set to 1 here, released by charge.c) and /CE (PB15) are driven, and
 * of the SC8815 registers only AD_START in CTRL3 is written (charge.c writes the rest). Formulas and
 * constants are the stock firmware's (docs/iron.md 4.2, 1.2, 4.5; addresses there).
 *
 * Every source is read once a second, one per main loop tick, so no step blocks the loop for more
 * than a few milliseconds. The log line once a minute carries every value with its raw reading:
 *   vin 4255mV(2:708)    converted value, then (PGA gain code 0..2 : averaged ADC count before calibration)
 *   sc ok vbus ... raw a b c d   the four 10-bit SC8815 ADC codes (VBUS, VBAT, IBUS, IBAT) of the formulas
 *   chg on               the charge state of charge.c
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH579SFR.h"
#include "charge.h"
#include "i2c.h"
#include "sense.h"
#include "../common/board.h"
#include "../common/log.h"

#define PIN_PSTOP       (1u << 14)  /* PB14: SC8815 PSTOP, 1 = converter stopped */
#define PIN_CE          (1u << 15)  /* PB15: SC8815 /CE, 0 = chip on */
#define PIN_ISRC        (1u << 0)   /* PB0: the tip resistance current source, driven by heat.c; only read here */

/* ADC inputs, all on port A: AIN0 PA4, AIN1 PA5, AIN12 PA8, AIN2 PA12, AIN5 PA15. */
#define ADC_PINS        ((1u << 4) | (1u << 5) | (1u << 8) | (1u << 12) | (1u << 15))
#define AIN_CJ          0u          /* PA4: cold-junction NTC */
#define AIN_VIN         1u          /* PA5: USB-C VBUS / 11 */
#define AIN_DOCK        2u          /* PA12: dock contacts / 11 */
#define AIN_TC          5u          /* PA15: thermocouple amplifier */
#define AIN_NTC2        12u         /* PA8: supercapacitor NTC */
#define AIN_CHIP_TEMP   15u         /* the chip's temperature sensor */

#define PGA_M12DB       0u
#define PGA_M6DB        1u
#define PGA_0DB         2u
#define ADC_OVER        0xFFBu      /* app_ADC_ReadVolt 0x569C: at or above it, the next lower gain */
#define ADC_AVERAGE     8u          /* conversions averaged after one dropped (datasheet 15.3.1) */
#define VREF_UV         1065000     /* app_ADC_ReadVolt */
#define DIVIDER         11          /* PA5, PA12 */
#define TC_OFFSET       166         /* 0x2000017C in the stock .data */

/* The chip's temperature sensor calibration in ROM, read as ADC_GetCurrentTS of the WCH SDK does. */
#define ROM_TMP_85C_ADDR 0x40634u
#define ROM_TMP_25C_ADDR 0x40638u
#define TS_VREF_UV_8    132500      /* the SDK takes 1060 mV here; / 8 keeps raw x it in 32 bits */

#define SC8815_ADDR     0x74u
#define SC_VBAT_SET     0x00u
#define SC_RATIO        0x08u
#define SC_CTRL3        0x0Cu
#define SC_AD_START     0x20u
#define SC_ADC_FIRST    0x0Du       /* VBUS, VBAT, IBUS, IBAT: high byte, then bits 7:6 of the low one */

#define FUSB_ADDR       0x22u
#define FUSB_DEVICE_ID  0x01u
#define FUSB_SWITCHES0  0x02u
#define FUSB_POWER      0x0Bu
#define FUSB_STATUS0    0x40u
#define FUSB_PDWN       0x03u       /* Rd on both CC lines, the reset value */
#define FUSB_MEAS_CC1   0x04u
#define FUSB_MEAS_CC2   0x08u
#define FUSB_POWER_ALL  0x0Fu
#define FUSB_BC_LVL     0x03u
#define FUSB_VBUSOK     0x80u

#define ACC_ADDR        0x19u       /* 8-bit 0x32 in the stock */
#define ACC_WHO_AM_I    0x0Fu
#define ACC_CTRL1       0x20u
#define ACC_OUT_X_L     0x28u
#define ACC_MOVE        100         /* counts on any axis between readings, 0x954C */

struct adc_value {
    uint16_t raw;                   /* averaged count before the calibration */
    uint8_t  gain;
    int32_t  uv;
};

/* Cold junction (0x200001B2 in the stock .data): count of V*4096/3.3 at T = 0.5*i - 1 deg C. The stock
 * table has 3982 at 46 and 3615 at 64; the curve gives 2982 and 2615. */
static const uint16_t cj_table[163] = {
    3670, 3659, 3649, 3638, 3627, 3615, 3604, 3592, 3581, 3568, 3556, 3544, 3531, 3518, 3505, 3492,
    3478, 3465, 3451, 3437, 3422, 3408, 3393, 3378, 3363, 3348, 3332, 3317, 3301, 3285, 3268, 3252,
    3235, 3218, 3201, 3184, 3167, 3149, 3131, 3113, 3095, 3076, 3058, 3039, 3021, 3001, 2982, 2963,
    2944, 2924, 2904, 2884, 2864, 2844, 2824, 2803, 2783, 2762, 2742, 2721, 2700, 2679, 2658, 2636,
    2615, 2594, 2572, 2551, 2529, 2508, 2486, 2464, 2443, 2421, 2399, 2377, 2355, 2333, 2312, 2290,
    2268, 2246, 2224, 2202, 2181, 2159, 2137, 2115, 2094, 2072, 2051, 2029, 2008, 1986, 1965, 1944,
    1923, 1902, 1880, 1860, 1839, 1818, 1797, 1777, 1757, 1736, 1716, 1696, 1676, 1656, 1637, 1617,
    1598, 1579, 1559, 1540, 1522, 1503, 1484, 1466, 1448, 1430, 1411, 1394, 1376, 1359, 1341, 1324,
    1307, 1290, 1273, 1257, 1240, 1224, 1208, 1192, 1176, 1161, 1145, 1130, 1115, 1100, 1085, 1071,
    1056, 1042, 1028, 1014, 1000, 987, 973, 960, 947, 934, 921, 908, 896, 884, 871, 859,
    847, 836, 824,
};

/* Supercapacitor NTC (0x1C084 in the stock image): mV at T = i deg C, 0..110. */
static const uint16_t ntc2_table[111] = {
    2944, 2926, 2908, 2889, 2869, 2849, 2828, 2806, 2784, 2761, 2738, 2713, 2688, 2663, 2636, 2609,
    2581, 2553, 2525, 2495, 2465, 2435, 2404, 2372, 2340, 2307, 2274, 2241, 2208, 2173, 2139, 2104,
    2069, 2034, 1999, 1963, 1927, 1892, 1856, 1821, 1785, 1749, 1714, 1678, 1644, 1608, 1573, 1539,
    1505, 1471, 1437, 1404, 1371, 1338, 1307, 1275, 1244, 1213, 1183, 1153, 1124, 1095, 1067, 1039,
    1013, 985, 960, 935, 909, 885, 860, 837, 815, 793, 771, 749, 728, 708, 689, 670,
    651, 632, 615, 598, 581, 565, 549, 533, 518, 504, 490, 476, 462, 450, 437, 425,
    413, 401, 390, 379, 368, 358, 348, 338, 329, 320, 311, 302, 294, 286, 278,
};

/* ADC_DataCalib_Fine of the WCH SDK by PGA gain, as app_ADC_ReadVolt applies it: (raw * K + B) >> 10. */
static const uint16_t cal_k[3] = { 996, 997, 998 };
static const uint32_t cal_b[3] = { 57025, 57098, 55429 };

static struct sense values;

static struct adc_value vin, dock, cj, tc, ntc2;
static uint16_t chip_raw;
static bool pb0_high;
static bool tip_held;               /* heat.c feeds the tip values, adc_step leaves PA15 alone */
static int32_t tip_zero_dc;         /* the cold-junction zero from heat.c, added to every tip reading */

static struct {
    int32_t tem0, vol0_mv, k;       /* T = tem0 + (V - vol0) * 16 / k, as ADC_GetCurrentTS */
    bool valid;
} ts_cal;

static bool sc_ack_ce_high, sc_ok, sc_logged;
static uint8_t sc_ratio, sc_ctrl3;
static uint16_t sc_code[4];

static bool fusb_present, fusb_ok;
static uint8_t fusb_id, fusb_status0, fusb_cc;     /* fusb_cc: the CC line with Rp seen, 0 = none */

static bool acc_present, acc_ok, acc_have_prev;
static uint8_t acc_id;
static int16_t acc[3];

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

static uint16_t adc_average(uint8_t channel, uint8_t cfg)
{
    uint32_t sum = 0;

    (void)adc_convert(channel, cfg);
    for (unsigned i = 0; i < ADC_AVERAGE; i++) {
        sum += adc_convert(channel, cfg);
    }
    return (uint16_t)((sum + ADC_AVERAGE / 2u) / ADC_AVERAGE);
}

/* app_ADC_ReadVolt: 0 dB, then -6 dB and -12 dB while the count is at the top; calibrated; in uV. */
static void adc_measure(uint8_t channel, struct adc_value *v)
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

/* The stock's 12-bit count of a 3.3 V scale: V * 1000 / 3300 * 4096. */
static int32_t count_3v3(int32_t uv)
{
    return uv > 0 ? uv * 512 / 412500 : 0;
}

/* Position of v in a falling table, in 1/100 of an index, interpolated; clamped to the table. */
static int32_t table_pos(const uint16_t *table, unsigned n, int32_t v)
{
    unsigned i = 0;

    if (v >= table[0]) {
        return 0;
    }
    if (v <= table[n - 1u]) {
        return (int32_t)(n - 1u) * 100;
    }
    while (v <= table[i + 1u]) {
        i++;
    }
    return (int32_t)i * 100 + (table[i] - v) * 100 / (table[i] - table[i + 1u]);
}

static void ts_cal_read(void)
{
    uint32_t c25 = *(const volatile uint32_t *)ROM_TMP_25C_ADDR;
    uint32_t c85 = *(const volatile uint32_t *)ROM_TMP_85C_ADDR;
    uint8_t sum = (uint8_t)((c85 >> 16) + (c85 >> 8) + c85);

    if ((c25 >> 16) != 0) {
        ts_cal.tem0 = (int32_t)(c25 & 0xFFFFu);
        ts_cal.vol0_mv = (int32_t)(c25 >> 16);
        ts_cal.k = 64;
        ts_cal.valid = true;
    } else if ((uint8_t)(c85 >> 24) == sum && (c25 & 0xFFFFu) != 0) {
        ts_cal.k = (int32_t)(c25 & 0xFFFFu);
        ts_cal.tem0 = (int32_t)((c85 >> 16) & 0xFFu);
        ts_cal.vol0_mv = (int32_t)(c85 & 0xFFFFu);
        ts_cal.valid = true;
    }
}

/* ADC_InterTSSampInit and ADC_GetCurrentTS of the SDK, in 0.1 deg C; the sensor's power as it was. */
static void chip_temp_measure(void)
{
    uint8_t sensor = R8_TEM_SENSOR;
    int32_t uv;

    R8_TEM_SENSOR = sensor | RB_TEM_SEN_PWR_ON;
    chip_raw = adc_average(AIN_CHIP_TEMP, RB_ADC_POWER_ON | (uint8_t)(PGA_0DB << 4));
    R8_TEM_SENSOR = sensor;
    uv = chip_raw * TS_VREF_UV_8 / 256;
    values.chip_dc = ts_cal.valid ? ts_cal.tem0 * 10 + (uv - ts_cal.vol0_mv * 1000) * 16 / (ts_cal.k * 100) : 0;
}

/* temp_Compute 0x96E0: T = -3e-6 e^2 + 0.1209 e - 9.5008 + T_cj, e = count - 166; then the zero */
int32_t sense_tip_dc(int32_t uv)
{
    int32_t e = count_3v3(uv) - TC_OFFSET;

    return values.handle_dc + (1209 * e - 3 * e * e / 100 - 95008) / 1000 + tip_zero_dc;
}

static void adc_step(void)
{
    adc_measure(AIN_VIN, &vin);
    adc_measure(AIN_DOCK, &dock);
    adc_measure(AIN_CJ, &cj);
    if (!tip_held) {
        adc_measure(AIN_TC, &tc);
    }
    adc_measure(AIN_NTC2, &ntc2);
    chip_temp_measure();
    pb0_high = (R32_PB_PIN & PIN_ISRC) != 0;

    values.vin_mv = vin.uv * DIVIDER / 1000;
    values.dock_mv = dock.uv * DIVIDER / 1000;
    values.handle_dc = table_pos(cj_table, 163, count_3v3(cj.uv)) / 20 - 10;    /* 0.5 * i - 1 */
    if (!tip_held) {
        values.tip_dc = sense_tip_dc(tc.uv);
        values.tip_uv = tc.uv;
    }
    values.ntc2_dc = table_pos(ntc2_table, 111, ntc2.uv / 1000) / 10;           /* adc_ReadCh12 0x9638 */
}

/*
 * The four 10-bit codes of the block 0x0D..0x14 (VBUS, VBAT, IBUS, IBAT) and their values as sc_ReadADC
 * 0xEDC0 converts them with RATIO: mV, mV, mA, mA. Shunts from the stock formulas: RS1 = 5 mOhm, RS2 = 2 mOhm.
 */
static void sc_convert(const uint8_t adc[8], uint8_t ratio, uint16_t code[4], int32_t out[4])
{
    for (unsigned i = 0; i < 4; i++) {
        code[i] = (uint16_t)(adc[2 * i] * 4u + (adc[2 * i + 1u] >> 6) + 1u);
    }
    out[0] = code[0] * ((ratio & 0x01u) ? 10 : 25);                 /* x 5 or 12.5, x 2 mV */
    out[1] = code[1] * ((ratio & 0x02u) ? 10 : 25);
    out[2] = code[2] * ((ratio & 0x0Cu) == 0x08u ? 3 : 6) * 10 / 3; /* x 2/1200 x ratio x 10/5 A */
    out[3] = code[3] * ((ratio & 0x10u) ? 12 : 6) * 25 / 3;         /* x 2/1200 x ratio x 10/2 A */
}

/*
 * The SC8815's ADC, the converter stopped or charging: AD_START is set again whenever CTRL3 reads it
 * clear; then the codes as sc_ReadADC 0xEDC0 reads and converts them, with RATIO as it reads on every
 * step: the reset value 0x38 (VBAT_MON 12.5x, IBAT 12x) until charge.c writes 0x2A (5x, 6x).
 */
static void sc8815_step(void)
{
    uint8_t adc[8];
    int32_t v[4];
    bool started = false;

    sc_ok = i2c_read(&i2c_charger, SC8815_ADDR, SC_CTRL3, &sc_ctrl3, 1);
    if (sc_ok && !(sc_ctrl3 & SC_AD_START)) {
        sc_ok = i2c_write(&i2c_charger, SC8815_ADDR, SC_CTRL3, sc_ctrl3 | SC_AD_START);
        started = sc_ok;
    }
    if (!sc_logged) {
        sc_logged = true;
        if (sc_ok) {
            log_printf("sense: SC8815 answers with /CE low: CTRL3 0x%02x%s\n", sc_ctrl3,
                       started ? ", AD_START set" : "");
        } else {
            log_printf("sense: SC8815 does not answer with /CE low\n");
        }
    }
    if (!sc_ok) {
        return;
    }
    sc_ok = i2c_read(&i2c_charger, SC8815_ADDR, SC_RATIO, &sc_ratio, 1)
            && i2c_read(&i2c_charger, SC8815_ADDR, SC_ADC_FIRST, adc, sizeof(adc));
    if (!sc_ok) {
        return;
    }
    sc_convert(adc, sc_ratio, sc_code, v);
    values.sc_vbus_mv = v[0];
    values.sc_vbat_mv = v[1];
    values.sc_ibus_ma = v[2];
    values.sc_ibat_ma = v[3];
}

bool sense_sc_sample(int32_t out[4])
{
    uint8_t adc[8];
    uint16_t code[4];

    if (!i2c_read(&i2c_charger, SC8815_ADDR, SC_ADC_FIRST, adc, sizeof(adc))) {
        return false;
    }
    sc_convert(adc, sc_ratio, code, out);
    return true;
}

/* fusb_PollCC 0x6204: measure CC1, then CC2 if CC1 shows no Rp (BC_LVL 0). */
static bool fusb_measure(uint8_t meas)
{
    if (!i2c_write(&i2c_sensors, FUSB_ADDR, FUSB_SWITCHES0, FUSB_PDWN)
        || !i2c_write(&i2c_sensors, FUSB_ADDR, FUSB_SWITCHES0, FUSB_PDWN | meas)) {
        return false;
    }
    spin_ms(1);
    return i2c_read(&i2c_sensors, FUSB_ADDR, FUSB_STATUS0, &fusb_status0, 1);
}

static void fusb_step(void)
{
    if (!fusb_present) {
        return;
    }
    fusb_cc = 1;
    fusb_ok = fusb_measure(FUSB_MEAS_CC1);
    if (fusb_ok && (fusb_status0 & FUSB_BC_LVL) == 0) {
        fusb_ok = fusb_measure(FUSB_MEAS_CC2);
        fusb_cc = (fusb_status0 & FUSB_BC_LVL) != 0 ? 2 : 0;
    }
    values.bc_lvl = fusb_ok ? fusb_status0 & FUSB_BC_LVL : 0u;
}

/* 0x1875C: each output register on its own, 12 bits left-aligned; movement as 0x954C. */
static void accel_step(uint32_t ticks)
{
    uint8_t out[6];
    int16_t now[3];
    bool moved = false;

    if (!acc_present) {
        return;
    }
    acc_ok = true;
    for (unsigned i = 0; i < 6 && acc_ok; i++) {
        acc_ok = i2c_read(&i2c_sensors, ACC_ADDR, (uint8_t)(ACC_OUT_X_L + i), &out[i], 1);
    }
    if (!acc_ok) {
        return;
    }
    for (unsigned i = 0; i < 3; i++) {
        now[i] = (int16_t)((int16_t)(out[2 * i] | out[2 * i + 1u] << 8) >> 4);
        if (acc_have_prev && (now[i] - acc[i] > ACC_MOVE || acc[i] - now[i] > ACC_MOVE)) {
            moved = true;
        }
        acc[i] = now[i];
    }
    acc_have_prev = true;
    if (moved) {
        values.move_ds = ticks;
    }
}

/* v / 10 with one decimal, sign kept: into buf, at least 13 bytes. */
static const char *tenths(char *buf, int32_t v)
{
    uint32_t a = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    char digits[11];
    unsigned n = 0, len = 0;

    digits[n++] = (char)('0' + a % 10u);
    digits[n++] = '.';
    a /= 10u;
    do {
        digits[n++] = (char)('0' + a % 10u);
        a /= 10u;
    } while (a != 0);
    if (v < 0) {
        buf[len++] = '-';
    }
    while (n != 0) {
        buf[len++] = digits[--n];
    }
    buf[len] = '\0';
    return buf;
}

static void log_line(void)
{
    char t_cj[13], t_tc[13], t_ntc2[13], t_chip[13];

    log_printf("sense: vin %ldmV(%u:%u) dock %ldmV(%u:%u) cj %sC(%u:%u) tc %sC %lduV(%u:%u) pb0 %u"
               " ntc2 %sC(%u:%u) chip %sC(%u)"
               " | sc %s vbus %ldmV vbat %ldmV ibus %ldmA ibat %ldmA raw %u %u %u %u ratio %02x ctrl3 %02x"
               " | acc %s %d %d %d | fusb %s cc%u bc %u vbusok %u s0 %02x | chg %s\n",
               values.vin_mv, vin.gain, vin.raw, values.dock_mv, dock.gain, dock.raw,
               tenths(t_cj, values.handle_dc), cj.gain, cj.raw,
               tenths(t_tc, values.tip_dc), values.tip_uv, tip_held ? 0u : tc.gain, tip_held ? 0u : tc.raw,
               (unsigned)pb0_high,
               tenths(t_ntc2, values.ntc2_dc), ntc2.gain, ntc2.raw, tenths(t_chip, values.chip_dc), chip_raw,
               sc_ok ? "ok" : "nack", values.sc_vbus_mv, values.sc_vbat_mv, values.sc_ibus_ma, values.sc_ibat_ma,
               sc_code[0], sc_code[1], sc_code[2], sc_code[3], sc_ratio, sc_ctrl3,
               acc_ok ? "ok" : "nack", acc[0], acc[1], acc[2],
               fusb_ok ? "ok" : "nack", fusb_cc, fusb_status0 & FUSB_BC_LVL, (fusb_status0 & FUSB_VBUSOK) != 0,
               fusb_status0, charge_state());
}

void sense_init(void)
{
    uint8_t value;
    const char *name;

    R32_PA_PD_DRV &= ~ADC_PINS;                 /* floating inputs, as adcpins_Init 0x10702 */
    R32_PA_PU &= ~ADC_PINS;
    R32_PA_DIR &= ~ADC_PINS;
    ts_cal_read();

    /* PSTOP first, then /CE: the SC8815 leaves shutdown for standby and never switches. */
    i2c_init(&i2c_charger);
    sc_ack_ce_high = i2c_read(&i2c_charger, SC8815_ADDR, SC_VBAT_SET, &value, 1);
    R32_PB_OUT |= PIN_PSTOP;
    R32_PB_DIR |= PIN_PSTOP;
    R32_PB_CLR = PIN_CE;
    R32_PB_DIR |= PIN_CE;
    log_printf("sense: SC8815 with /CE as the board holds it: %s; now PSTOP (PB14) 1, /CE (PB15) 0\n",
               sc_ack_ce_high ? "ACK" : "NACK");

    i2c_init(&i2c_sensors);
    fusb_present = i2c_read(&i2c_sensors, FUSB_ADDR, FUSB_DEVICE_ID, &fusb_id, 1)
                   && i2c_write(&i2c_sensors, FUSB_ADDR, FUSB_POWER, FUSB_POWER_ALL);
    if (fusb_present) {
        log_printf("sense: FUSB302 device id 0x%02x, measure block on\n", fusb_id);
    } else {
        log_printf("sense: FUSB302 does not answer\n");
    }

    /* acc_Init 0x18700: 100 Hz XYZ, data-ready on INT1, +-4 g high resolution. */
    acc_present = i2c_read(&i2c_sensors, ACC_ADDR, ACC_WHO_AM_I, &acc_id, 1);
    if (!acc_present) {
        log_printf("sense: accelerometer does not answer\n");
        return;
    }
    acc_present = i2c_write(&i2c_sensors, ACC_ADDR, ACC_CTRL1, 0x57)
                  && i2c_write(&i2c_sensors, ACC_ADDR, ACC_CTRL1 + 1u, 0x00)
                  && i2c_write(&i2c_sensors, ACC_ADDR, ACC_CTRL1 + 2u, 0x10)
                  && i2c_write(&i2c_sensors, ACC_ADDR, ACC_CTRL1 + 3u, 0x18)
                  && i2c_write(&i2c_sensors, ACC_ADDR, ACC_CTRL1 + 4u, 0x00);
    name = acc_id == 0x33u ? "LIS3DH or LIS2DH12" : acc_id == 0x11u ? "SC7A20" : "unknown";
    log_printf("sense: accelerometer WHO_AM_I 0x%02x (%s), set up %s\n", acc_id, name,
               acc_present ? "ok" : "failed");
}

void sense_tick(uint32_t ticks)
{
    switch (ticks % 10u) {
    case 1:
        adc_step();
        break;
    case 2:
        sc8815_step();
        break;
    case 3:
        fusb_step();
        break;
    case 4:
        accel_step(ticks);
        break;
    case 5:
        /* Once a minute: a line is ~280 bytes, so the 1 KB log keeps ~3 minutes of other events too. */
        if (ticks % 600u == 5u) {
            log_line();
        }
        break;
    default:
        break;
    }
}

int32_t sense_tc_uv(void)
{
    struct adc_value v;

    adc_measure(AIN_TC, &v);
    return v.uv;
}

bool sense_sc_ok(void)
{
    return sc_ok;
}

void sense_tip_set(int32_t uv)
{
    tip_held = true;
    values.tip_uv = uv;
    values.tip_dc = sense_tip_dc(uv);
}

void sense_tip_release(void)
{
    tip_held = false;
}

void sense_tip_zero(int32_t dc)
{
    tip_zero_dc = dc;
}

const struct sense *sense_values(void)
{
    return &values;
}

#endif
