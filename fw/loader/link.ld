/*
 * The loader replaces the application the stock Miniware bootloader (0x0000-0x3FFF)
 * starts: vectors at 0x4000, the string it checks at 0x4300, at most 8 KB.
 */

FLASH_ORIGIN = 0x00004000;
FLASH_LENGTH = 0x2000;          /* up to APP_BASE = 0x6000 */
IDENT_OFFSET = 0x300;

INCLUDE image.ld

ASSERT(_ident == 0x4300, "identification string must be at 0x4300")
