/* Stand-in for FreeBSD's sys/ptrace.h, for the host test of the injector
 * (tests/test_inject.c). The values are FreeBSD's; only the requests the
 * injector makes are named. */
#ifndef FAKE_PS5_SYS_PTRACE_H
#define FAKE_PS5_SYS_PTRACE_H

#include <sys/types.h>

#define PT_CONTINUE   7
#define PT_ATTACH     10
#define PT_DETACH     11
#define PT_IO         12
#define PT_GETREGS    33
#define PT_SETREGS    34
#define PT_GETFPREGS  35
#define PT_SETFPREGS  36

#define PIOD_READ_D   1
#define PIOD_WRITE_D  2

struct ptrace_io_desc {
    u_int   piod_op;
    void   *piod_offs;
    void   *piod_addr;
    size_t  piod_len;
};

#endif
