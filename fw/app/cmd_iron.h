/*
 * The iron's text commands (docs/development.md, "Bluetooth demo"): the table fw/common/scpi.c runs a command line
 * against. Their transport is ble_iron.c. Iron only.
 */

#ifndef CMD_IRON_H
#define CMD_IRON_H

#if defined(BOARD_IRON)

#include <stdint.h>

#include "../common/scpi.h"

extern const struct scpi_cmd cmd_iron[];
extern const uint8_t cmd_iron_count;

#endif

#endif
