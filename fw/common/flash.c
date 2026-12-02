#include "flash.h"
#include "board.h"
#include "ts1c.h"

bool flash_writable(uint32_t addr, uint32_t len)
{
    return addr >= APP_BASE && addr <= FLASH_WRITE_END && len <= FLASH_WRITE_END - addr;
}

/* Unlock the area addr belongs to, run one command and lock again; true if the chip accepted the address. */
static bool flash_command(uint32_t addr, uint32_t data, uint8_t command)
{
    uint8_t status;

    R8_FLASH_PROTECT = RB_ROM_WE_MUST_10 | (addr < DATA_FLASH_ADDR ? RB_ROM_CODE_WE : RB_ROM_DATA_WE);
    R32_FLASH_ADDR = addr;
    if (command == ROM_CMD_PROG) {
        R32_FLASH_DATA = data;
    }
    R8_FLASH_COMMAND = command;                 /* the CPU stops here until the operation is done */
    status = R8_FLASH_STATUS;                   /* the SDK compares the low byte only: bit 8 is the read-protect flag */
    R8_FLASH_PROTECT = RB_ROM_WE_MUST_10;
    return status == RB_ROM_ADDR_OK;
}

bool flash_erase_page(uint32_t addr)
{
    if ((addr & (FLASH_PAGE_SIZE - 1u)) != 0 || !flash_writable(addr, FLASH_PAGE_SIZE)) {
        return false;
    }
    return flash_command(addr, 0, ROM_CMD_ERASE);
}

/* The little-endian word at data, which may sit at any address (a block inside a command line). */
static uint32_t word_at(const uint8_t *data)
{
    return data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

bool flash_write(uint32_t addr, const uint8_t *data, uint16_t len)
{
    const volatile uint32_t *flash = (const volatile uint32_t *)addr;

    if ((addr & 3u) != 0 || (len & 3u) != 0 || !flash_writable(addr, len)) {
        return false;
    }
    for (uint16_t i = 0; i < len / 4u; i++) {
        if (!flash_command(addr + 4u * i, word_at(&data[4u * i]), ROM_CMD_PROG)) {
            return false;
        }
    }
    for (uint16_t i = 0; i < len / 4u; i++) {
        if (flash[i] != word_at(&data[4u * i])) {
            return false;
        }
    }
    return true;
}
