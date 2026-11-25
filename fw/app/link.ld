/* The application starts at APP_BASE = 0x6000 and ends below DataFlash (0x3E800). */

FLASH_ORIGIN = 0x00006000;
FLASH_LENGTH = 0x38800;
IDENT_OFFSET = 0;

INCLUDE image.ld
