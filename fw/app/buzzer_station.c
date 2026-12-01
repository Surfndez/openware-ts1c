/* The station's buzzer, see buzzer_station.h. */

#if defined(BOARD_STATION)

#include <stdint.h>

#include "../common/board.h"
#include "buzzer_station.h"

#define PIN_BUZZER      (1u << 19)      /* PB19, TMR0's alternate pin */
#define TONE_PERIOD     8000u           /* 4 kHz at 32 MHz, as the stock */
#define TONE_DUTY       1000u           /* 12.5 % */
#define BEEP_MS         100u            /* the tone and the pause after it */

static unsigned steps;                  /* actions left: odd = silence, even = tone, counting down to 0 */
static uint32_t step_at;                /* the next action is due at this time */
static uint32_t now_last;               /* the time of the last buzzer_poll() */

/*
 * The PWM steps in the order the timer takes them: a FIFO write while RB_TMR_ALL_CLEAR is set is dropped (checked on the
 * station), so the clear comes first and the FIFO after it.
 */
static void tone_on(void)
{
    R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR;
    R32_TMR0_CNT_END = TONE_PERIOD;
    R8_TMR0_CTRL_MOD = 0;
    R32_TMR0_FIFO = TONE_DUTY;
    R8_TMR0_CTRL_MOD = RB_TMR_COUNT_EN | RB_TMR_OUT_EN;
}

/* The cleared timer lets go of the pin, and PB19 reads its GPIO output, 0. */
static void tone_off(void)
{
    R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR;
}

void buzzer_init(void)
{
    /* A 16-bit access: the next halfword, R16_PIN_ANALOG_IE, holds the USB pins' enable (usb.c). */
    R16_PIN_ALTERNATE |= RB_PIN_TMR0;
    R32_PB_CLR = PIN_BUZZER;                /* push-pull 20 mA at 0, PD_DRV after DIR as board_init() */
    R32_PB_DIR |= PIN_BUZZER;
    R32_PB_PD_DRV |= PIN_BUZZER;
    tone_off();
}

void buzzer_beep(unsigned count)
{
    tone_off();
    /*
     * The first action is a silent one: the time comes in steps of a beep, and a tone started at once would last
     * anything up to one step; this one waits for the next step and the tone then lasts the whole beep.
     */
    steps = 2u * count + (count != 0u ? 1u : 0u);
    step_at = now_last;
}

void buzzer_poll(uint32_t now_ms)
{
    now_last = now_ms;
    if (steps == 0u || (int32_t)(now_ms - step_at) < 0) {
        return;
    }
    if (steps % 2u == 0u) {
        tone_on();
    } else {
        tone_off();
    }
    steps--;
    step_at = now_ms + BEEP_MS;
}

#endif
