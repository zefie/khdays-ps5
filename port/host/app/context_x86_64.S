# The switch between execution contexts on x86-64 with the System V convention (context_posix.c: Linux,
# the PS5): the registers it keeps across a call -- rbx, rbp, r12-r15, MXCSR and the x87 control word --
# on the context's own stack, its stack pointer kept in the context.
#
# The frame, from the stack pointer up: MXCSR, x87 control word, r15, r14, r13, r12, rbx, rbp, rip.

    .text

# void khdays_context_jump(void **save_sp [rdi], void *load_sp [rsi])
    .globl khdays_context_jump
    .type khdays_context_jump, @function
    .p2align 4
khdays_context_jump:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    subq $8, %rsp
    stmxcsr (%rsp)
    fnstcw 4(%rsp)
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    ldmxcsr (%rsp)
    fldcw 4(%rsp)
    addq $8, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret
    .size khdays_context_jump, . - khdays_context_jump

# A new context's first return lands here, its KhdaysContext in rbx, the stack 16-byte aligned (the frame
# is 64 bytes from an aligned top), as a call needs it.
    .globl khdays_context_trampoline
    .type khdays_context_trampoline, @function
    .p2align 4
khdays_context_trampoline:
    movq %rbx, %rdi
    call khdays_context_started
    ud2                          # khdays_context_started does not return
    .size khdays_context_trampoline, . - khdays_context_trampoline

    .section .note.GNU-stack, "", @progbits
