/*
 * Sections shared by the loader and the application. The image's link script
 * sets FLASH_ORIGIN, FLASH_LENGTH and IDENT_OFFSET, then includes this file.
 *
 * RAM for both images: data and bss from 0x20000100 (0x20000000-0x200000FF
 * holds the vector table the stock bootloader forwards exceptions through),
 * a NOINIT area at 0x20007000 that no startup code clears, the stack below
 * 0x20008000.
 */

ENTRY(Reset_Handler)

MEMORY
{
    FLASH   (rx)  : ORIGIN = FLASH_ORIGIN, LENGTH = FLASH_LENGTH
    RAM     (rwx) : ORIGIN = 0x20000100, LENGTH = 0x6F00
    NOINIT  (rw)  : ORIGIN = 0x20007000, LENGTH = 0x800
}

_estack = 0x20008000;

SECTIONS
{
    /* One contiguous output section, so a gap before the identification string is part of the image. */
    .image :
    {
        KEEP(*(.vectors))
        . = MAX(., IDENT_OFFSET);                           /* the stock bootloader looks for its string here */
        _ident = .;
        KEEP(*(.ident))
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

    .noinit (NOLOAD) :
    {
        KEEP(*(.noinit))
    } > NOINIT

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
    }
}

ASSERT(ADDR(.image) == FLASH_ORIGIN, "vector table must be at the start of the image")
ASSERT(SIZEOF(.noinit) <= 0x800, "noinit data does not fit")
