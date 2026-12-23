.text
.global arm32_isys, arm32_isys_begin, arm32_isys_end, arm32_isys_cancel
.hidden arm32_isys, arm32_isys_begin, arm32_isys_end, arm32_isys_cancel
.type arm32_isys, %function
.balign 16
arm32_isys:
ldr x8, [x6, #16]
arm32_isys_begin:
ldr x9, [x6]
ldar x9, [x9]
ldr x10, [x6, #8]
bics xzr, x9, x10
b.ne arm32_isys_cancel
svc #0
arm32_isys_end:
ret
arm32_isys_cancel:
mov x0, #-513
ret
.size arm32_isys, . - arm32_isys
.section .note.GNU-stack, "", %progbits
