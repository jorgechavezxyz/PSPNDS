    .arm
    .global _start
    .align 2
_start:
    ldr sp, =0x023FF000
    bl  main
1:
    b   1b
