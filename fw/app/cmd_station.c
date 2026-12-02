/*
 * The station's text commands, see cmd_station.h:
 *   - *IDN?, :SYST:ERR?, :SYST:INFO?, :SYST:RES, :MEM:READ?, :MEM:WRIT, :LOG?, :LOG:ALL?, :SYST:FAUL? and
 *     :SYST:FAUL:CLE: both boards' (fw/common/cmd_sys.c, scpi.c);
 *   - the controls, as if on the board (ui_station.c): :SYST:KEY A|B[,<ms>] a short press and release, or held ms
 *     (1..65535); :SYST:ENC <n> n steps of the encoder, + clockwise (-32768..32767);
 *   - :SYST:DOCK OUT|IN|AUTO: the dock sensor forced out or in, or the real one again (dock_station_force()).
 */

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

#include "cmd_station.h"
#include "dock_station.h"
#include "ui_station.h"
#include "../common/cmd_sys.h"

static void cmd_key(struct scpi *s)
{
    static const char *const keys[] = { "A", "B" };
    unsigned key;
    int32_t ms = 0;

    if (scpi_arg_choice(s, keys, 2, &key) && (!scpi_arg_present(s) || scpi_arg_int(s, 1, 0xFFFF, &ms))) {
        ui_station_key(key == 1, (uint16_t)ms);
    }
}

static void cmd_enc(struct scpi *s)
{
    int32_t steps;

    if (scpi_arg_int(s, -32768, 32767, &steps)) {
        ui_station_encoder(steps);
    }
}

static void cmd_dock(struct scpi *s)
{
    static const char *const modes[] = {
        [DOCK_FORCE_OUT] = "OUT", [DOCK_FORCE_IN] = "IN", [DOCK_FORCE_AUTO] = "AUTO",
    };
    unsigned mode;

    if (scpi_arg_choice(s, modes, sizeof(modes) / sizeof(modes[0]), &mode)) {
        dock_station_force((uint8_t)mode);
    }
}

const struct scpi_cmd cmd_station[] = {
    CMD_SYS_IDN,
    CMD_SYS_ERR,
    { "SYST:KEY", cmd_key, 0 },
    { "SYST:ENC", cmd_enc, 0 },
    { "SYST:DOCK", cmd_dock, 0 },
    CMD_SYS_OTHER,
    CMD_SYS_MEM_WRIT,
};

const uint8_t cmd_station_count = sizeof(cmd_station) / sizeof(cmd_station[0]);

#endif
