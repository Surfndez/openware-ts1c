/*
 * The station's dock power, after the stock's dock task (docs/station.md 4.2-4.5), for the station only.
 *
 * Every 100 ms: the iron is in the dock when PA2 reads 0 (the dock sensor) or the voltage on AIN0 (PA4, read as the
 * stock reads it, adc.c) is outside 1.5..2.2 V. When it is first seen the current-limit reference goes on (PWM9 on PB3, data 104 of 128, the stock's
 * value for 3000 mA on HW 1.80); after 2.5 s in the dock PB9 powers the contacts. When the iron leaves, the
 * power and the reference go off at once (the stock drops PB9 up to 300 ms late).
 *
 * The over-current signal is PA9, which goes high when the reference is exceeded; it is also high while the
 * reference is 0, so its rising-edge interrupt is armed only while the power is on. The interrupt cuts PB9 and
 * the next tick starts the 2.5 s wait again from 500 ms, so that the power returns 2 s later.
 *
 * The sensor can be forced (dock_station_force(), REQ_INPUT INPUT_DOCK): in or out of the dock whatever the pins read,
 * a lift emulator; everything here and dock_station_iron_in() follow the forced value as they follow the sensor.
 *
 * USB PD (pd.c): the power comes on only while pd_dock_may_power(), checked with PB9 set in one go, interrupts off, so
 * that the PD interrupt cannot change the voltage between the two. For a voltage change the PD interrupt cuts PB9
 * itself (dock_station_pd_cut()) and the next tick takes the power and the over-current interrupt as off; the power
 * comes back as soon as PD allows, the 2.5 s being over. An over-current at a contract above 5 V asks PD for 5 V until
 * the iron leaves (pd_hv_block()).
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "../common/board.h"
#include "../common/log.h"
#include "../common/ts1c.h"
#include "adc.h"
#include "dock_station.h"
#include "pd.h"

#define PIN_DOCK_SENSE      (1u << 2)   /* PA2: input with a pull-up, 0 = the iron is in the dock */
#define PIN_DOCK_ANALOG     (1u << 4)   /* PA4 = AIN0: floating input */
#define PIN_OVERCURRENT     (1u << 9)   /* PA9: floating input, rises when the current limit is exceeded */
#define PIN_DOCK_POWER      (1u << 9)   /* PB9: high powers the dock contacts */
#define PIN_ILIMIT_REF      (1u << 3)   /* PB3: PWM9, the current-limit reference */

#define NVIC_ISER           (*(volatile uint32_t *)0xE000E100u)
#define NVIC_ICPR           (*(volatile uint32_t *)0xE000E280u)

#define TICK_MS             100u
#define POWER_AFTER_MS      2500u       /* the power comes on once the iron has been in the dock more than this */
#define RETRY_FROM_MS       500u        /* after an over-current: 2 s more of waiting */
#define ILIMIT_PWM_DATA     104         /* the stock's HW 1.80 formula for 3000 mA (a 5 V 3 A PDO): 81 % of 128 */
#define ILIMIT_PWM_DIV      25          /* 10 kHz with 128 clocks to a cycle */
#define ILIMIT_PWM_7BIT     0x04        /* RB_PWM_CYC_MOD: 7 bit data, RB_PWM_CYCLE_SEL 0: 128 clocks */
#define AIN_DOCK            0u          /* AIN0 = PA4 */
#define AIN_WINDOW_MIN_MV   1500        /* no iron on AIN0 between these */
#define AIN_WINDOW_MAX_MV   2200
#define PD_LOW_MV           5000        /* an over-current above this contract voltage bars the higher ones */

static uint8_t forced = INPUT_DOCK_AUTO;    /* INPUT_DOCK_OUT, _IN or _AUTO */
static bool in_dock;
static bool powered;
static uint32_t dock_ms;                /* time in the dock */
static volatile bool overcurrent;       /* GPIO_IRQHandler: PB9 was cut */
static volatile bool pd_cut;            /* dock_station_pd_cut(): PB9 was cut for a voltage change */

static bool iron_in_dock(void)
{
    struct adc_value v;

    if (forced != INPUT_DOCK_AUTO) {
        return forced == INPUT_DOCK_IN;
    }
    if (!(R32_PA_PIN & PIN_DOCK_SENSE)) {
        return true;
    }
    adc_measure(AIN_DOCK, &v);
    return v.uv < AIN_WINDOW_MIN_MV * 1000 || v.uv > AIN_WINDOW_MAX_MV * 1000;
}

static void reference_on(void)
{
    R8_PWM_CLOCK_DIV = ILIMIT_PWM_DIV;
    R8_PWM_CONFIG = (R8_PWM_CONFIG & 0xF0u) | ILIMIT_PWM_7BIT;
    R8_PWM9_DATA = ILIMIT_PWM_DATA;
    R8_PWM_POLAR &= ~RB_PWM9_POLAR;
    R8_PWM_OUT_EN |= RB_PWM9_OUT_EN;
}

static void reference_off(void)
{
    R8_PWM_OUT_EN &= ~RB_PWM9_OUT_EN;
    R32_PB_CLR = PIN_ILIMIT_REF;
}

/* Rising edge on PA9, as GPIOA_ITModeCfg of the SDK does it; the flag is cleared before the enable. */
static void overcurrent_arm(void)
{
    R16_PA_INT_MODE |= PIN_OVERCURRENT;
    R32_PA_OUT |= PIN_OVERCURRENT;
    R16_PA_INT_IF = PIN_OVERCURRENT;
    R16_PA_INT_EN |= PIN_OVERCURRENT;
}

static void overcurrent_disarm(void)
{
    R16_PA_INT_EN &= ~PIN_OVERCURRENT;
}

void GPIO_IRQHandler(void)
{
    R32_PB_CLR = PIN_DOCK_POWER;
    overcurrent = true;
    R16_PA_INT_IF = PIN_OVERCURRENT;
}

bool dock_station_pd_cut(void)
{
    bool on = (R32_PB_OUT & PIN_DOCK_POWER) != 0;

    R32_PB_CLR = PIN_DOCK_POWER;        /* one write: no read-modify-write to race with */
    if (on) {
        pd_cut = true;
    }
    return on;
}

void dock_station_init(void)
{
    R32_PA_DIR &= ~(PIN_DOCK_SENSE | PIN_DOCK_ANALOG | PIN_OVERCURRENT);
    R32_PA_PD_DRV &= ~(PIN_DOCK_SENSE | PIN_DOCK_ANALOG | PIN_OVERCURRENT);    /* on an input it is the pull-down */
    R32_PA_PU &= ~(PIN_DOCK_ANALOG | PIN_OVERCURRENT);
    R32_PA_PU |= PIN_DOCK_SENSE;
    NVIC_ICPR = 1u << GPIO_IRQn;
    NVIC_ISER = 1u << GPIO_IRQn;
}

void dock_station_tick(void)
{
    if (!iron_in_dock()) {
        if (in_dock) {
            overcurrent_disarm();
            R32_PB_CLR = PIN_DOCK_POWER;
            reference_off();
            pd_hv_block(false);
            log_printf("dock: iron out\n");
        }
        in_dock = false;
        powered = false;
        overcurrent = false;
        pd_cut = false;
        dock_ms = 0;
        return;
    }
    if (!in_dock) {
        in_dock = true;
        reference_on();
        log_printf("dock: iron in\n");
    }
    if (overcurrent) {
        overcurrent_disarm();
        R32_PB_CLR = PIN_DOCK_POWER;    /* the ISR's clear may have been undone by the read-modify-write that set PB9 */
        overcurrent = false;
        powered = false;
        dock_ms = RETRY_FROM_MS;
        log_printf("dock: overcurrent, off\n");
        if (pd_contract_mv() > PD_LOW_MV) {
            pd_hv_block(true);
        }
    }
    if (pd_cut) {
        pd_cut = false;
        overcurrent_disarm();
        powered = false;
    }
    dock_ms += TICK_MS;
    if (!powered && dock_ms > POWER_AFTER_MS) {
        uint32_t primask = irq_save();

        if (pd_dock_may_power()) {
            powered = true;
            overcurrent_arm();          /* PA9 is low with the reference on: arming first loses no edge */
            R32_PB_OUT |= PIN_DOCK_POWER;
        }
        irq_restore(primask);
        if (powered) {
            log_printf("dock: power on\n");
        }
    }
}

void dock_station_force(uint8_t mode)
{
    forced = mode;
    log_printf("dock: sensor %s\n", mode == INPUT_DOCK_IN ? "forced in" : mode == INPUT_DOCK_OUT ? "forced out" : "real");
}

bool dock_station_iron_in(void)
{
    return in_dock;
}

#endif /* BOARD_STATION */
