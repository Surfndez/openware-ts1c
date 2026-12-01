/* The station's settings in the DataFlash, see settings_station.h. */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "../common/flash.h"
#include "../common/log.h"
#include "../common/ts1c.h"
#include "home_station.h"
#include "settings_station.h"

#ifndef RECORD_ADDR                             /* the browser emulator points it at a buffer (tools/emulator/overrides.h) */
#define RECORD_ADDR         0x0003E800u         /* the first page of the DataFlash; the BLE library's SNV is not used (SNVAddr 0) */
#endif
#define SAVE_DELAY_TICKS    4800u               /* 3 s in ticks of 625 us, as the stock waits after a change */

struct record {
    struct station_settings settings;
    uint16_t crc;                               /* CRC-16/AUG-CCITT of settings: poly 0x1021, init 0x1D0F */
} __attribute__((aligned(4)));

_Static_assert(sizeof(struct record) == 28u, "settings record size");

struct station_settings station_settings;

static bool save_armed;
static uint32_t save_at;

static const struct station_settings defaults = {
    .work_c = 300, .boost_c = 400, .preheat_c = 250, .idle_s = 600, .idle_c = 150, .sleep_s = 1800,
    .fahrenheit = 0, .step = 1, .backlight = 5, .screen = SCREEN_FLOW,
    .nopd_heat = 0, .beep_start = 1, .beep_ready = 1, .beep_low = 1,
};

/* The image has no memcpy: structures are copied by hand. */
static void copy(void *dst, const void *src, unsigned len)
{
    uint8_t *d = dst;
    const volatile uint8_t *p = src;

    while (len-- != 0) {
        *d++ = *p++;
    }
}

static uint16_t crc16(const uint8_t *p, unsigned len)
{
    uint16_t crc = 0x1D0Fu;

    while (len-- != 0) {
        crc ^= (uint16_t)(*p++ << 8);
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static bool in_range(unsigned v, unsigned min, unsigned max)
{
    return v >= min && v <= max;
}

static bool valid(const struct record *r)
{
    const struct station_settings *s = &r->settings;

    return r->crc == crc16((const uint8_t *)s, sizeof(*s))
           && in_range(s->work_c, SET_TEMP_MIN_C, SET_TEMP_MAX_C)
           && in_range(s->boost_c, SET_TEMP_MIN_C, SET_TEMP_MAX_C)
           && in_range(s->preheat_c, SET_TEMP_MIN_C, s->work_c)
           && in_range(s->idle_s, SET_IDLE_MIN_S, SET_IDLE_MAX_S)
           && in_range(s->idle_c, SET_TEMP_MIN_C, SET_TEMP_MAX_C)
           && in_range(s->sleep_s, SET_IDLE_MIN_S, SET_IDLE_MAX_S)
           && s->fahrenheit <= 1u
           && in_range(s->step, SET_STEP_MIN, SET_STEP_MAX)
           && in_range(s->backlight, SET_LIGHT_MIN, SET_LIGHT_MAX)
           && s->screen < SET_SCREEN_COUNT
           && s->nopd_heat <= 1u
           && s->beep_start <= 1u
           && s->beep_ready <= 1u
           && s->beep_low <= 1u;
}

void settings_station_init(void)
{
    const struct record *r = (const struct record *)RECORD_ADDR;

    if (valid(r)) {
        copy(&station_settings, &r->settings, sizeof(station_settings));
        log_printf("settings: loaded\n");
    } else {
        copy(&station_settings, &defaults, sizeof(station_settings));
        log_printf("settings: no valid record, defaults\n");
    }
}

void settings_station_changed(uint32_t now)
{
    save_armed = true;
    save_at = now + SAVE_DELAY_TICKS;
}

void settings_station_reset(uint32_t now)
{
    copy(&station_settings, &defaults, sizeof(station_settings));
    settings_station_changed(now);
    log_printf("settings: reset to defaults\n");
}

static bool save(void)
{
    struct record r;

    copy(&r.settings, &station_settings, sizeof(r.settings));
    r.crc = crc16((const uint8_t *)&r.settings, sizeof(r.settings));
    if (flash_erase_page(RECORD_ADDR) && flash_write(RECORD_ADDR, (const uint8_t *)&r, sizeof(r))) {
        log_printf("settings: saved\n");
        return true;
    }
    log_printf("settings: save failed\n");
    return false;
}

bool settings_station_poll(uint32_t now)
{
    if (save_armed && (int32_t)(now - save_at) >= 0) {
        save_armed = false;
        return save();
    }
    return false;
}

#endif
