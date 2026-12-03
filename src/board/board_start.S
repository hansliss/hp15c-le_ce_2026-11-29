#ifdef HP15C_BOARD_CE
.syntax unified
.cpu cortex-m4
.thumb
.section .text.start, "ax", %progbits
.global _start
_start:
    .word 0x200013e0
    .word reset
    .word ce_board_nmi
    .rept 125
    .word fault
    .endr
.thumb_func
reset:
    cpsid i
    ldr r0, =0xe000ed08
    ldr r1, =_start
    str r1, [r0]
    ldr sp, =0x20008000
    dsb
    isb
    bl fc_board_run
.thumb_func
fault:
    b fault
#else
.syntax unified
.cpu arm7tdmi
.arm
.section .text.start, "ax", %progbits
.global _start
.type _start, %function
_start:
    b reset
    .rept 7
    b .
    .endr
reset:
    msr cpsr_c, #0xd3
    ldr sp, =0x201000
    ldr r0, =fc_board_run
    bx r0

#endif

/* GCC can emit memory calls for aggregate operations during LTO.
 * The board image is freestanding, so provide the two byte operations. */
.thumb
.section .text.__wrap_memcpy, "ax", %progbits
.global __wrap_memcpy
.type __wrap_memcpy, %function
.thumb_func
__wrap_memcpy:
    push {r4}
    movs r3, r0
    cmp r2, #0
    beq 2f
1:
    ldrb r4, [r1]
    strb r4, [r3]
    adds r1, #1
    adds r3, #1
    subs r2, #1
    bne 1b
2:
    pop {r4}
    bx lr
.size __wrap_memcpy, . - __wrap_memcpy

.section .text.__wrap_memset, "ax", %progbits
.global __wrap_memset
.type __wrap_memset, %function
.thumb_func
__wrap_memset:
    movs r3, r0
    cmp r2, #0
    beq 2f
1:
    strb r1, [r3]
    adds r3, #1
    subs r2, #1
    bne 1b
2:
    bx lr
.size __wrap_memset, . - __wrap_memset
