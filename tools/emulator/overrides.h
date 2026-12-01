/*
 * Forced into every translation unit of the emulator (-include): the addresses the station's code reads and writes by
 * number are pointed at buffers of tools/emulator/proto.c, since a page owns only the memory it has asked the browser
 * for, and the registers at 0x40000000 would want a gigabyte of it.
 *
 * The CH579's registers: make emulator rewrites the WCH header into build/emulator/CH579SFR.h, found before the
 * vendor's, with every address 0x4000xxxx turned into offset xxxx of proto_sfr, the 64 KB of the peripheral space
 * (PERIPH_BASE..PERIPH_END of ts1c.h); the code then reads and writes the bytes, halfwords and words of one buffer, as
 * it does the registers. Two of them do something besides holding a value, and are calls into the model of the panel
 * instead: the SPI0 data buffer, which sends a byte, and its interrupt flag, which says the byte is out.
 *
 * The rest are the addresses that the firmware defines itself, each under #ifndef for this: the NVIC registers of
 * ui_station.c, the Miniware loader's version string it reads, the settings page of settings_station.c and the
 * vector slot of ts1c.h that holds the address of the version string.
 */

#ifndef PROTO_OVERRIDES_H
#define PROTO_OVERRIDES_H

#include <stdint.h>

extern volatile uint8_t proto_sfr[0x10000];

#include "CH579SFR.h"

volatile uint8_t *proto_spi0_out(void);         /* the byte written here goes to the panel */
volatile uint8_t *proto_spi0_flag(void);        /* the byte is out: RB_SPI_FREE, at once */

#undef R8_SPI0_BUFFER
#define R8_SPI0_BUFFER          (*proto_spi0_out())
#undef R8_SPI0_INT_FLAG
#define R8_SPI0_INT_FLAG        (*proto_spi0_flag())

extern volatile uint32_t proto_nvic_iser, proto_nvic_icpr;
extern const char proto_loader_version[];
extern uint8_t proto_dataflash[];
extern const char *const proto_version;

#define NVIC_ISER               proto_nvic_iser
#define NVIC_ICPR               proto_nvic_icpr
#define LOADER_VERSION_ADDR     ((uintptr_t)proto_loader_version)
#define RECORD_ADDR             ((uint32_t)(uintptr_t)proto_dataflash)
#define APP_VERSION_PTR_ADDR    ((uintptr_t)&proto_version)

#endif
