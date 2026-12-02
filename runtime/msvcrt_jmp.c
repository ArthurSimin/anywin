/* msvcrt _setjmp / longjmp for Windows x64 callers (ms_abi).
 *
 * The buffer uses the Windows x64 _JUMP_BUFFER layout (16 x 16 bytes):
 *   0 Frame  8 Rbx  16 Rsp  24 Rbp  32 Rsi  40 Rdi  48 R12  56 R13  64 R14  72 R15  80 Rip
 *   88 MxCsr  92 FpCsr  94 Spare  96..240 Xmm6..Xmm15
 * _setjmp(buf, frame): rcx = buf, rdx = frame address (MinGW passes __builtin_frame_address(0),
 * or NULL); Frame is stored as given (it only matters for SEH unwinding, which C longjmp users do
 * not need). longjmp(buf, val): rcx = buf, edx = val; val 0 becomes 1. No unwinding is done; all
 * Windows non-volatile registers (rbx rbp rsi rdi r12-r15 xmm6-15, MXCSR, x87 CW) are restored. */
#include "aw.h"

void __aw_msvcrt__setjmp(void);
void __aw_msvcrt_longjmp(void);
AW_EXPORT_ENTRY(msvcrt, "_setjmp", __aw_msvcrt__setjmp)
AW_EXPORT_ENTRY(msvcrt, "longjmp", __aw_msvcrt_longjmp)

__asm__(".text\n"
        ".p2align 4\n"
        ".globl __aw_msvcrt__setjmp\n"
        ".type __aw_msvcrt__setjmp,@function\n"
        "__aw_msvcrt__setjmp:\n"
        "    mov %rdx, 0(%rcx)\n"
        "    mov %rbx, 8(%rcx)\n"
        "    lea 8(%rsp), %rax\n"
        "    mov %rax, 16(%rcx)\n"
        "    mov %rbp, 24(%rcx)\n"
        "    mov %rsi, 32(%rcx)\n"
        "    mov %rdi, 40(%rcx)\n"
        "    mov %r12, 48(%rcx)\n"
        "    mov %r13, 56(%rcx)\n"
        "    mov %r14, 64(%rcx)\n"
        "    mov %r15, 72(%rcx)\n"
        "    mov (%rsp), %rax\n"
        "    mov %rax, 80(%rcx)\n"
        "    stmxcsr 88(%rcx)\n"
        "    fnstcw 92(%rcx)\n"
        "    movups %xmm6, 96(%rcx)\n"
        "    movups %xmm7, 112(%rcx)\n"
        "    movups %xmm8, 128(%rcx)\n"
        "    movups %xmm9, 144(%rcx)\n"
        "    movups %xmm10, 160(%rcx)\n"
        "    movups %xmm11, 176(%rcx)\n"
        "    movups %xmm12, 192(%rcx)\n"
        "    movups %xmm13, 208(%rcx)\n"
        "    movups %xmm14, 224(%rcx)\n"
        "    movups %xmm15, 240(%rcx)\n"
        "    xor %eax, %eax\n"
        "    ret\n"
        ".size __aw_msvcrt__setjmp, .-__aw_msvcrt__setjmp\n"
        "\n"
        ".p2align 4\n"
        ".globl __aw_msvcrt_longjmp\n"
        ".type __aw_msvcrt_longjmp,@function\n"
        "__aw_msvcrt_longjmp:\n"
        "    mov %edx, %eax\n"
        "    test %eax, %eax\n"
        "    jnz 1f\n"
        "    mov $1, %eax\n"
        "1:\n"
        "    movups 96(%rcx), %xmm6\n"
        "    movups 112(%rcx), %xmm7\n"
        "    movups 128(%rcx), %xmm8\n"
        "    movups 144(%rcx), %xmm9\n"
        "    movups 160(%rcx), %xmm10\n"
        "    movups 176(%rcx), %xmm11\n"
        "    movups 192(%rcx), %xmm12\n"
        "    movups 208(%rcx), %xmm13\n"
        "    movups 224(%rcx), %xmm14\n"
        "    movups 240(%rcx), %xmm15\n"
        "    ldmxcsr 88(%rcx)\n"
        "    fldcw 92(%rcx)\n"
        "    mov 8(%rcx), %rbx\n"
        "    mov 24(%rcx), %rbp\n"
        "    mov 32(%rcx), %rsi\n"
        "    mov 40(%rcx), %rdi\n"
        "    mov 48(%rcx), %r12\n"
        "    mov 56(%rcx), %r13\n"
        "    mov 64(%rcx), %r14\n"
        "    mov 72(%rcx), %r15\n"
        "    mov 80(%rcx), %rdx\n"
        "    mov 16(%rcx), %rsp\n"
        "    jmp *%rdx\n"
        ".size __aw_msvcrt_longjmp, .-__aw_msvcrt_longjmp\n");
