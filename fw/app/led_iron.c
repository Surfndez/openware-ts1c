/*
 * The iron's tail LED, PB12, lit at 1 (the stock: GPIOB_ModeCfg(0x1000, 4), a push-pull output of 20 mA, and
 * led_PB12_Task 0x1A8EC sets the pin to light it). It shows the supercapacitor's level: every LED_PERIOD_TICKS (500 ms)
 * it is lit for a share of the period that shrinks as the level grows, the whole period on an empty supercapacitor
 * (LED_VBAT_EMPTY_MV) down to LED_MIN_ON_TICKS on a full one (LED_VBAT_FULL_MV, the charge's target). The level is by
 * energy (V^2), as the station's battery sign; while the SC8815 does not answer the voltage is not known and the LED
 * stays lit, as on an empty one. While the station sleeps (its dock word, charge_dock_word_sleep()) the LED stays out.
 */

#if defined(BOARD_IRON)

#include <stdbool.h>
#include <stdint.h>

#include "CH57xBLE_LIB.H"
#include "CH579SFR.h"
#include "charge.h"
#include "led_iron.h"
#include "sense.h"
#include "../common/board.h"

#define PIN_LED             (1u << 12)  /* PB12 */
#define LED_PERIOD_TICKS    800u        /* TMOS_GetSystemClock() ticks of 625 us: 500 ms */
#define LED_MIN_ON_TICKS    40u         /* 25 ms: the flash on a full supercapacitor */
#define LED_VBAT_EMPTY_MV   2600        /* heat.c's reg and the power hold stop here */
#define LED_VBAT_FULL_MV    4100        /* charge.c's target, VCELL 4.1 V */

static bool lit;

/* The pin's level, with interrupts off: TMR1's interrupt clears PB1 and PSTOP through R32_PB_CLR; landing between this
 * read and write of R32_PB_OUT, its clear would be undone by the write. */
static void led_set(bool on)
{
    uint32_t primask = irq_save();

    if (on) {
        R32_PB_OUT |= PIN_LED;
    } else {
        R32_PB_CLR = PIN_LED;
    }
    irq_restore(primask);
    lit = on;
}

void led_init(void)
{
    uint32_t primask;

    led_set(true);
    primask = irq_save();
    R32_PB_PD_DRV |= PIN_LED;           /* on an output: 20 mA */
    R32_PB_DIR |= PIN_LED;
    irq_restore(primask);
}

/* Ticks of the period the LED is lit for the supercapacitor's voltage now. */
static uint32_t lit_ticks(void)
{
    /* energies in mV^2 / 1000: the product with the ticks fits 32 bits */
    const uint32_t full = (LED_VBAT_FULL_MV * LED_VBAT_FULL_MV - LED_VBAT_EMPTY_MV * LED_VBAT_EMPTY_MV) / 1000;
    int32_t mv = sense_values()->sc_vbat_mv;
    uint32_t e;

    if (!sense_sc_ok()) {
        return LED_PERIOD_TICKS;
    }
    mv = mv < LED_VBAT_EMPTY_MV ? LED_VBAT_EMPTY_MV : mv > LED_VBAT_FULL_MV ? LED_VBAT_FULL_MV : mv;
    e = (uint32_t)(mv * mv - LED_VBAT_EMPTY_MV * LED_VBAT_EMPTY_MV) / 1000u;
    return LED_PERIOD_TICKS - e * (LED_PERIOD_TICKS - LED_MIN_ON_TICKS) / full;
}

void led_poll(void)
{
    bool on = !charge_dock_word_sleep() && TMOS_GetSystemClock() % LED_PERIOD_TICKS < lit_ticks();

    if (on != lit) {
        led_set(on);
    }
}

#endif
