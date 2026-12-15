/* Stand-in for FreeBSD's x86/reg.h, for the host test of the injector
 * (tests/test_inject.c): the register layout ptrace hands over, with the
 * fields the injector names and their signedness. */
#ifndef FAKE_PS5_X86_REG_H
#define FAKE_PS5_X86_REG_H

#include <stdint.h>

struct reg {
    int64_t  r_r15, r_r14, r_r13, r_r12, r_r11, r_r10, r_r9, r_r8;
    int64_t  r_rdi, r_rsi, r_rbp, r_rbx, r_rdx, r_rcx, r_rax;
    uint32_t r_trapno, r_fs, r_gs;
    uint32_t r_err, r_es;
    int64_t  r_rip, r_cs, r_rflags, r_rsp, r_ss;
};

/* The floating-point and SSE registers are saved and restored as one block. */
struct fpreg {
    uint8_t bytes[512];
};

#endif
