/*
 * Startup code for the TS1C station probe (WCH CH579M, Cortex-M0).
 *
 * The image is entered from the Miniware bootloader. Interrupts are masked
 * for the whole run: it is unknown whether the bootloader forwards IRQs to
 * the vector table at 0x4000, so the probe polls everything.
 */

    .syntax unified
    .cpu    cortex-m0
    .thumb

/* Vector table: 16 core entries + 20 CH579 IRQs, the size of 0x4000-0x408F in the stock image. */
    .section .vectors, "a", %progbits
    .align  2
    .word   _estack             /* initial SP */
    .word   Reset_Handler
    .word   Default_Handler     /* NMI */
    .word   Default_Handler     /* HardFault */
    .rept   32
    .word   Default_Handler
    .endr

    .section .text.Reset_Handler, "ax", %progbits
    .thumb_func
    .global Reset_Handler
Reset_Handler:
    cpsid   i
    ldr     r0, =_estack        /* do not rely on the loader having loaded SP from the table */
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

    .thumb_func
    .global Default_Handler
Default_Handler:
    b       .
