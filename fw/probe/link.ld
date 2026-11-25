/*
 * Memory layout of the TS1C station probe, mimicking the stock Miniware
 * application image (TS1C_APP_Ctrl_User_H180_V160.hex): the bootloader owns
 * 0x0000-0x3FFF, the application starts at 0x4000, and a 512-byte marker
 * block sits at 0x36600.
 */

ENTRY(Reset_Handler)

MEMORY
{
    FLASH   (rx)  : ORIGIN = 0x00004000, LENGTH = 0x32600   /* up to the marker block */
    MARKER  (r)   : ORIGIN = 0x00036600, LENGTH = 0x200
    RAM     (rwx) : ORIGIN = 0x20000100, LENGTH = 0x7F00    /* stock leaves 0x20000000-0xFF unused */
}

_estack = ORIGIN(RAM) + LENGTH(RAM);                        /* 0x20008000 */

SECTIONS
{
    /* One contiguous output section, so the 0xFF gap is part of the image. */
    .image :
    {
        KEEP(*(.vectors))                                   /* 0x4000 */
        . = 0x300;                                          /* offset of the identification string */
        _ident = .;
        KEEP(*(.ident))                                     /* 0x4300 */
        . = ALIGN(4);
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH =0xFF

    _sidata = LOADADDR(.data);

    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data .data.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    .marker :
    {
        KEEP(*(.marker))
    } > MARKER

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
    }
}

ASSERT(ADDR(.image) == 0x4000, "vector table must be at 0x4000")
ASSERT(_ident == 0x4300, "identification string must be at 0x4300")
