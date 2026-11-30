/*
 * Startup code shared by the loader and the application (WCH CH579M, Cortex-M0).
 *
 * Both images are entered with SP loaded from their vector table and with no
 * NVIC line enabled; the interrupt mask is left as the previous stage had it.
 */

#ifndef IMAGE_ID
#define IMAGE_ID 0
#endif

    .syntax unified
    .cpu    cortex-m0
    .thumb

/*
 * Vector table: 16 core entries + 20 CH579 IRQs, the size of 0x4000-0x408F in
 * the stock image. The stock bootloader forwards every exception through a
 * RAM copy of the first 0x100 bytes of the running image.
 *
 * Every IRQ has its own name; an image that does not define one gets
 * Default_Handler there (PROVIDE in image.ld).
 */
    .section .vectors, "a", %progbits
    .align  2
    .word   _estack             /* initial SP */
    .word   Reset_Handler
    .word   Default_Handler     /* NMI */
    .word   Default_Handler     /* HardFault */
    .word   0, 0, 0             /* reserved */
    .word   IMAGE_ID            /* reserved slot 7: the image id read by REQ_INFO and tools/ts1c.py */
#ifdef VERSION_STR
    .word   version_str         /* reserved slot 8: the address of the version string, read by tools/ts1c.py and version.c */
    .rept   7                   /* reserved, reserved, SVCall, reserved, reserved, PendSV, SysTick */
#else
    .rept   8                   /* reserved, SVCall, reserved, PendSV, SysTick */
#endif
    .word   Default_Handler
    .endr
    .word   TMR0_IRQHandler     /* IRQ 0 */
    .word   GPIO_IRQHandler
    .word   SLAVE_IRQHandler
    .word   SPI0_IRQHandler
    .word   BB_IRQHandler
    .word   LLE_IRQHandler      /* IRQ 5, the BLE link layer */
    .word   USB_IRQHandler
    .word   ETH_IRQHandler
    .word   TMR1_IRQHandler
    .word   TMR2_IRQHandler
    .word   UART0_IRQHandler    /* IRQ 10 */
    .word   UART1_IRQHandler
    .word   RTC_IRQHandler
    .word   ADC_IRQHandler
    .word   SPI1_IRQHandler
    .word   LED_IRQHandler
    .word   TMR3_IRQHandler
    .word   UART2_IRQHandler
    .word   UART3_IRQHandler
    .word   WDT_IRQHandler      /* IRQ 19 */

    .section .text.Reset_Handler, "ax", %progbits
    .thumb_func
    .global Reset_Handler
Reset_Handler:
    ldr     r0, =_estack        /* do not rely on the previous stage having loaded SP from the table */
    mov     sp, r0

    /* Copy .data from flash to RAM. */
    ldr     r0, =_sdata
    ldr     r1, =_edata
    ldr     r2, =_sidata
1:  cmp     r0, r1
    bhs     2f
    ldmia   r2!, {r3}
    stmia   r0!, {r3}
    b       1b

    /* Clear .bss. */
2:  ldr     r0, =_sbss
    ldr     r1, =_ebss
    movs    r2, #0
3:  cmp     r0, r1
    bhs     4f
    stmia   r0!, {r2}
    b       3b

4:  bl      main
5:  b       5b                  /* main() never returns */

    .ltorg

/* Weak: the application replaces it with its fault handler, the loader keeps this one. */
    .thumb_func
    .weak   Default_Handler
Default_Handler:
    b       .

#ifdef VERSION_STR
    .section .rodata.version, "a", %progbits
version_str:
    .asciz  VERSION_STR
#endif
