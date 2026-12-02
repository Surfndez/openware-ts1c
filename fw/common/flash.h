/* CodeFlash and DataFlash programming of the CH579 (datasheet section 4.4), linked into the loader and the station application. */

#ifndef FLASH_H
#define FLASH_H

#include <stdbool.h>
#include <stdint.h>

/* [addr, addr + len) lies inside the range that may be erased and written, [APP_BASE, FLASH_WRITE_END). */
bool flash_writable(uint32_t addr, uint32_t len);

/* Erase the 512-byte page at addr (512-aligned, writable). The CPU is halted for the operation. */
bool flash_erase_page(uint32_t addr);

/* Program len bytes (a multiple of 4) from data, at any alignment, at the 4-aligned addr into erased flash, then compare them back. */
bool flash_write(uint32_t addr, const uint8_t *data, uint16_t len);

#endif
