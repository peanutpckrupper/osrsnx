/* SPDX-License-Identifier: MIT
 * osrsnx: the flight recorder's trampolines. Each of the engine's PLT slots
 * (its calls into osrsnx: libc, pthreads, GL, NDK) points at one of these.
 * A trampoline records the call (trace_hit, watch.c) and jumps on to the
 * real function with every argument register, the stack and LR unchanged,
 * so the callee sees the engine as its caller.
 */
.equ TRACE_SLOTS, 1024

.section .text.trace_tramps, "ax", %progbits
.align 3
.global trace_tramps
trace_tramps:
.set k, 0
.rept TRACE_SLOTS
    mov x16, #k
    b trace_common
.set k, k + 1
.endr

.section .text.trace_common, "ax", %progbits
.align 2
.type trace_common, %function
trace_common:
    stp x29, x30, [sp, #-224]!
    mov x29, sp
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    stp x4, x5, [sp, #48]
    stp x6, x7, [sp, #64]
    stp x8, x18, [sp, #80]
    stp q0, q1, [sp, #96]
    stp q2, q3, [sp, #128]
    stp q4, q5, [sp, #160]
    stp q6, q7, [sp, #192]
    mov w0, w16
    mov x1, x30
    bl trace_hit            /* returns the real function */
    mov x17, x0
    ldp q6, q7, [sp, #192]
    ldp q4, q5, [sp, #160]
    ldp q2, q3, [sp, #128]
    ldp q0, q1, [sp, #96]
    ldp x8, x18, [sp, #80]
    ldp x6, x7, [sp, #64]
    ldp x4, x5, [sp, #48]
    ldp x2, x3, [sp, #32]
    ldp x0, x1, [sp, #16]
    ldp x29, x30, [sp], #224
    br x17
.size trace_common, . - trace_common
