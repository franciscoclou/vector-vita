/* s3e call timing (calltime.c): one 8-byte thunk per wrapped s3e export.
 * Thunk i loads i into ip and joins the common path, which reads the
 * clock, calls the real shim with the caller's r0-r3 and 8 stack words,
 * and hands i and the start time to vec_calltime_done. Everything lives
 * in this frame, so nested calls (s3eDeviceYield running a callback that
 * calls s3e) and other threads are fine. Shims are softfp or integer-only,
 * so r0-r3 and the stack are all their arguments; r0:r1 is kept for
 * 64-bit returns.
 */
#if VEC_CALLTIME
    .arm
    .text
    .balign 4
    .global vec_calltime_thunks
vec_calltime_thunks:
    .set i, 0
    .rept 512
    mov ip, #(i & 0xff)
    .if i >= 256
    b vec_calltime_common_hi
    .else
    b vec_calltime_common
    .endif
    .set i, i + 1
    .endr

vec_calltime_common_hi:
    add ip, ip, #256
vec_calltime_common:
    push {r4, r5, r6, r7, ip, lr}     /* ip at sp+56, lr at sp+60 below */
    sub sp, sp, #40                   /* 32: stack args, 8: start time */
    ldrd r4, r5, [sp, #64]
    strd r4, r5, [sp, #0]
    ldrd r4, r5, [sp, #72]
    strd r4, r5, [sp, #8]
    ldrd r4, r5, [sp, #80]
    strd r4, r5, [sp, #16]
    ldrd r4, r5, [sp, #88]
    strd r4, r5, [sp, #24]
    mov r4, r0
    mov r5, r1
    mov r6, r2
    mov r7, r3
    bl vec_calltime_now
    strd r0, r1, [sp, #32]
    mov r0, r4
    mov r1, r5
    mov r2, r6
    mov r3, r7
    ldr ip, [sp, #56]
    ldr r4, =vec_calltime_real
    ldr r4, [r4, ip, lsl #2]
    blx r4
    mov r4, r0
    mov r5, r1
    ldr r0, [sp, #56]
    ldrd r2, r3, [sp, #32]
    bl vec_calltime_done
    mov r0, r4
    mov r1, r5
    add sp, sp, #40
    pop {r4, r5, r6, r7, ip, pc}
    .ltorg
#endif

    .section .note.GNU-stack, "", %progbits
