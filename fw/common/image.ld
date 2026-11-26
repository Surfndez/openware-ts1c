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

/*
 * Default handlers of the named IRQ vectors in startup.S. Resolved here at link time, so they follow
 * the Default_Handler that wins the link (the application's fault handler, the loader's loop); an
 * alias made in startup.S itself would stay bound to the weak copy there. A handler defined by the
 * image (LLE_IRQHandler of the BLE library glue) replaces its default.
 */
PROVIDE(TMR0_IRQHandler = Default_Handler);
PROVIDE(GPIO_IRQHandler = Default_Handler);
PROVIDE(SLAVE_IRQHandler = Default_Handler);
PROVIDE(SPI0_IRQHandler = Default_Handler);
PROVIDE(BB_IRQHandler = Default_Handler);
PROVIDE(LLE_IRQHandler = Default_Handler);
PROVIDE(USB_IRQHandler = Default_Handler);
PROVIDE(ETH_IRQHandler = Default_Handler);
PROVIDE(TMR1_IRQHandler = Default_Handler);
PROVIDE(TMR2_IRQHandler = Default_Handler);
PROVIDE(UART0_IRQHandler = Default_Handler);
PROVIDE(UART1_IRQHandler = Default_Handler);
PROVIDE(RTC_IRQHandler = Default_Handler);
PROVIDE(ADC_IRQHandler = Default_Handler);
PROVIDE(SPI1_IRQHandler = Default_Handler);
PROVIDE(LED_IRQHandler = Default_Handler);
PROVIDE(TMR3_IRQHandler = Default_Handler);
PROVIDE(UART2_IRQHandler = Default_Handler);
PROVIDE(UART3_IRQHandler = Default_Handler);
PROVIDE(WDT_IRQHandler = Default_Handler);

ASSERT(ADDR(.image) == FLASH_ORIGIN, "vector table must be at the start of the image")
ASSERT(SIZEOF(.noinit) <= 0x800, "noinit data does not fit")
