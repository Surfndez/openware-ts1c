/*
 * The station's screens on the computer (make screens): the firmware's own drawing -- ui_station.c, home_station.c,
 * oled.c, fonts.c -- built for the host and fed with frames on stdin; the framebuffer of the last frame (oled_fb,
 * 1024 bytes) goes to stdout. tools/screens.py writes the frames and turns the framebuffers into PNGs.
 *
 * A frame, whitespace-separated numbers:
 *   screen item edit saved limit anim linked docked
 *                                                station_settings.screen; the menu item (-1 home); whether it is
 *                                                being edited (0 the list); its saved mark; its ceiling hint (-1 none);
 *                                                the chevrons' phase; the link; the station's dock sensor
 *   TS1C_TEL_COUNT words                         the telemetry of the reading on show
 *   n, then n x (tip_dc power_dw reg_sp_c reg_src)  the readings before it, the oldest first, the last one the reading
 *                                                on show
 * Every frame starts from an empty history.
 *
 * ui_station.c and settings_station.c are included, not linked: draw() and the menu's state are static there, and the
 * settings start from the firmware's defaults. What they call beyond the drawing is stubbed below. The Versions page
 * (A on Versions) reads the loader's flash and is not drawn here; its row in the list is.
 */

#include <stdio.h>

#include "pd.h"
#include "settings_station.c"
#include "ui_station.c"

static struct station_link link;
static bool docked;

const struct station_link *ble_station_link(void) { return &link; }
bool ble_station_set_temperature(uint16_t c) { (void)c; return false; }
bool ble_station_send_settings(void) { return false; }
bool ble_station_send_dock(void) { return false; }
bool dock_station_iron_in(void) { return docked; }
void dock_station_force(uint8_t mode) { (void)mode; }
/* The station's PD contract of every frame: none, as on the bench's USB port, so the dock gives what the iron takes from 5 V. */
uint32_t pd_contract_mv(void) { return 0; }
uint32_t pd_budget_ma(void) { return 0; }
bool flash_erase_page(uint32_t addr) { (void)addr; return false; }
bool flash_write(uint32_t addr, const uint8_t *data, uint16_t len) { (void)addr; (void)data; (void)len; return false; }
void log_printf(const char *fmt, ...) { (void)fmt; }
uint32_t TMOS_GetSystemClock(void) { return 0; }
void spin_ms(uint32_t ms) { (void)ms; }

static bool read_int(int *v)
{
    return scanf("%d", v) == 1;
}

/* One frame from stdin into the link, the history and the user interface's state; false at the end of the input. */
static bool read_frame(void)
{
    int screen, item, edit, saved, limit, anim_phase, linked, dk, n, v;

    if (scanf("%d %d %d %d %d %d %d %d", &screen, &item, &edit, &saved, &limit, &anim_phase, &linked, &dk) != 8) {
        return false;
    }
    station_settings.screen = (uint8_t)screen;
    menu_item = item;
    menu_edit = edit != 0;
    menu_saved = saved != 0;
    menu_limit = limit;
    anim = (unsigned)anim_phase;
    docked = dk != 0;
    for (unsigned i = 0; i < TS1C_TEL_COUNT; i++) {
        if (!read_int(&v)) {
            return false;
        }
        link.tel[i] = v;
    }
    if (!read_int(&n)) {
        return false;
    }
    struct station_link reading = link;

    home_station_clear();
    for (int k = 0; k < n; k++) {
        int t, p, sp, src;

        if (scanf("%d %d %d %d", &t, &p, &sp, &src) != 4) {
            return false;
        }
        reading.tel[TS1C_TEL_TIP_DC] = t;
        reading.tel[TS1C_TEL_POWER_DW] = p;
        reading.tel[TS1C_TEL_REG_SP_C] = sp;
        reading.tel[TS1C_TEL_REG_SRC] = src;
        home_station_sample(&reading);
    }
    link.linked = linked != 0;
    return true;
}

int main(void)
{
    bool any = false;

    copy(&station_settings, &defaults, sizeof(station_settings));
    for (unsigned i = 0; i < TEMP_COUNT; i++) {
        temp_f[i] = c_to_f(*temp_c[i]);
    }
    while (read_frame()) {
        draw(&link);
        any = true;
    }
    if (!any) {
        fprintf(stderr, "no frame on stdin\n");
        return 1;
    }
    fwrite(oled_fb, 1, sizeof(oled_fb), stdout);
    return 0;
}
