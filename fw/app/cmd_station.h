/*
 * The station's text commands (docs/development.md, "Text commands"): the table fw/common/scpi.c runs a command line
 * against. Their transport is the USB serial port (fw/common/cdc.c, main.c). Station only.
 */

#ifndef CMD_STATION_H
#define CMD_STATION_H

#if defined(BOARD_STATION)

#include <stdint.h>

#include "../common/scpi.h"

extern const struct scpi_cmd cmd_station[];
extern const uint8_t cmd_station_count;

#endif

#endif
