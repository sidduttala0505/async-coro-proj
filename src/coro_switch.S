// x86-64 SysV context switch. Only the six callee-saved registers matter --
// coro_switch is a normal call, so the compiler already spilled the rest.

.text

// void coro_switch(coro_ctx *from, coro_ctx *to)
.globl coro_switch
.type  coro_switch, @function
.align 16
coro_switch:
    pushq   %rbx
    pushq   %rbp
    pushq   %r12
    pushq   %r13
    pushq   %r14
    pushq   %r15

    movq    %rsp, 0(%rdi)
    movq    0(%rsi), %rsp

    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %rbp
    popq    %rbx

    ret
.size coro_switch, .-coro_switch


// Entered by the first switch into a new coroutine; coro_new plants this
// address in the return slot and the coro* in the r12 slot. Was a C function
// reading r12 via inline asm, which only worked by luck of GCC's prologue.
.globl coro_trampoline
.type  coro_trampoline, @function
.align 16
coro_trampoline:
    xorq    %rbp, %rbp
    movq    %r12, %rdi
    pushq   $0                      // realign to 16, and a null return address
    call    coro_entry_c
    ud2                             // coro_entry_c is _Noreturn
.size coro_trampoline, .-coro_trampoline

.section .note.GNU-stack,"",@progbits
