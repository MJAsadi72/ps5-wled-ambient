/* Host test for the ptrace injector in third_party/glint/inject.c.
 *
 * The injector only runs on the console, where it stops a system process
 * with ptrace and changes kernel state to be allowed to. Here it runs
 * against a model: a target process with registers and a few areas of
 * memory, the kernel calls it makes, and a clock. The model records every
 * request, so the test checks what cannot be seen from the PC on the console:
 *
 * - after every kind of call, also a failed one, the target's registers and
 *   the memory borrowed for the call are as before, and so are the payload's
 *   credentials and the protection of the borrowed memory;
 * - a call that may block never runs with the payload's credentials raised;
 * - how many kernel calls each kind of remote call makes;
 * - an int3 found in the target's code is used only after a call has returned
 *   to it, or where the kernel reports its page as executable; one that cannot
 *   be run leaves the target as it was and no signal reaches it;
 * - a call through the borrowed window ends with a fault at the byte there,
 *   as the window is not made executable: nothing runs there, no signal
 *   reaches the target, and after the first such call no byte is written.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* The injector's system calls go to the model below. Its own includes come
 * after these definitions, so the system headers (included above, so their
 * declarations keep the real names) redeclare them under the fake names, and
 * the requests it names come from tests/fake_ps5. */
static long   fake_syscall(long number, ...);
static pid_t  fake_waitpid(pid_t pid, int *status, int options);
static int    fake_kill(pid_t pid, int sig);
static int    fake_usleep(useconds_t usec);
static int    fake_clock_gettime(clockid_t clk, struct timespec *ts);
static pid_t  fake_getpid(void);
static int    fake_sysctl(const int *name, u_int namelen, void *oldp, size_t *oldlenp,
                          const void *newp, size_t newlen);

#define syscall        fake_syscall
#define waitpid        fake_waitpid
#define kill           fake_kill
#define usleep         fake_usleep
#define clock_gettime  fake_clock_gettime
#define getpid         fake_getpid

#include "../third_party/glint/inject.c"

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("inject: fail at line %d: %s\n", __LINE__, #cond); \
        failures++; \
    } \
} while (0)

/* ---- the model ---- */

#define TARGET_PID   4242
#define OWN_PID      1111
#define OWN_AUTHID   0x4800000000010001ULL

#define SCRATCH      0x2000000000LL   /* the 16 KB window the payload borrows */
#define CODE_RIP     0x2000004123LL   /* where the target was stopped: one page above */
#define FN           0x1800000000LL   /* a library function the target is asked to run */
#define FN_PLAIN     0x3000000000LL   /* another one, in code that has no int3 around */
#define FRAME        0x2100000000LL   /* the encoder's buffer in the target */
#define STACK        0x7f0000000000LL
#define STACK_TOP    (STACK + 0x8000)
#define TRAP         (SCRATCH + 0xf00)
#define FN_INT3      ((FN & ~0xfffLL) + 0x2b)   /* a byte 0xCC inside FN's page */

static uint8_t g_scratch[0x4000], g_frame[0x100000], g_stack[0x10000], g_code[0x1000];
static uint8_t g_fn_code[0x1000], g_plain_code[0x1000], g_data_trap[0x1000];

static struct {
    intptr_t base;
    size_t   len;
    uint8_t *bytes;
    int      prot;      /* the protection the kernel reports */
    int      exec;      /* the processor can run code from the page */
} g_regions[] = {
    /* 0 */ { SCRATCH,             sizeof(g_scratch), g_scratch, 0, 0 },  /* protection: k.prot; executable while k.prot says so */
    /* 1 */ { FRAME,               sizeof(g_frame),   g_frame,   PROT_READ | PROT_WRITE, 0 },
    /* 2 */ { STACK,               sizeof(g_stack),   g_stack,   PROT_READ | PROT_WRITE, 0 },
    /* 3 */ { CODE_RIP & ~0xfffLL, sizeof(g_code),    g_code,    PROT_READ | PROT_EXEC, 1 },
    /* 4 */ { FN & ~0xfffLL,       sizeof(g_fn_code), g_fn_code, 0, 1 },    /* protection: k.fn_page_prot */
    /* 5 */ { FN_PLAIN & ~0xfffLL, sizeof(g_plain_code), g_plain_code, PROT_READ | PROT_EXEC, 1 },
    /* 6. A page of read-only data with a byte 0xCC, right below FN_PLAIN's
     * page: returning to it would be a jump into data. */
    { (FN_PLAIN & ~0xfffLL) - 0x1000, sizeof(g_data_trap), g_data_trap, PROT_READ, 0 },
};
#define REGION_FN      4
#define REGION_DATA    6

/* Whether the target is set running one of the functions. */
static int is_fn(int64_t rip)
{
    return rip == (int64_t)FN || rip == (int64_t)FN_PLAIN;
}

/* The kernel, as far as the injector sees it. */
static struct {
    uint64_t authid;
    uint8_t  caps[16];
    int      prot;          /* of the scratch window */
    int      fn_page_prot; /* that the kernel reports for the page of FN */
    /* How often it was asked, by kind. */
    unsigned cred_reads, cred_sets, prot_gets, prot_sets;
    /* Counters of the writes, for the two rules below. */
    unsigned n_cred, n_prot;
    /* Make exactly the n-th write fail. */
    unsigned fail_cred_at, fail_prot_at;
    /* Make every write from the n-th on fail. */
    unsigned fail_cred_from;
} k;

/* The target process. */
static struct {
    int attached, stopped, in_call;
    int sig;                         /* signal of the current stop */
    struct reg regs;
    struct fpreg fp;
    /* The call in flight: what the function returns and how long it takes. */
    int64_t  result;
    long     ms;
    int      signal_first;           /* it stops with this signal half-way (0: never) */
    int      never;                  /* it never returns */
    int      clobber_fp;             /* it changes the floating-point registers */
    uint64_t args[6];                /* arguments the function was given */
    int64_t  signal_us, end_us;      /* on the fake clock */
    int      signalled;
    /* What it noticed. */
    int      started;                /* it was set running the function */
    int      raised_while_running;   /* it ran with the payload's credentials raised */
    int      raised_when_returned;
    int      forwarded[8], nforwarded;
    int      signals[32], nsignals;  /* signals sent to it with kill() */
    unsigned fail_io_at;             /* the n-th transfer of memory from now fails */
} t;

static int64_t g_now_us;

/* The CPU time of the calling thread, as the payload provides it. Reading
 * it costs a little time too. */
uint64_t sl_cpu_thread_ns(void)
{
    g_now_us += 1;
    return (uint64_t)g_now_us * 1000;
}

static int find_region(intptr_t addr, size_t len)
{
    if (addr <= 0 || len > INTPTR_MAX - (size_t)addr)
        return -1;
    for (size_t i = 0; i < sizeof(g_regions) / sizeof(g_regions[0]); i++) {
        if (addr >= g_regions[i].base && addr + (intptr_t)len <= g_regions[i].base + (intptr_t)g_regions[i].len)
            return (int)i;
    }
    return -1;
}

static int read_mem(intptr_t addr, void *dst, size_t len)
{
    int r = find_region(addr, len);
    if (r < 0)
        return -1;
    memcpy(dst, g_regions[r].bytes + (addr - g_regions[r].base), len);
    return 0;
}

static int write_mem(intptr_t addr, const void *src, size_t len)
{
    int r = find_region(addr, len);
    if (r < 0)
        return -1;
    memcpy(g_regions[r].bytes + (addr - g_regions[r].base), src, len);
    return 0;
}

static void stop_target(int sig)
{
    t.stopped = 1;
    t.sig = sig;
}

static int prot_of(intptr_t addr, size_t len);
static int can_exec(intptr_t addr);

/* The function returns: its result, the picture it wrote, damage to registers
 * it does not own, and the return to the address on the stack. Where that
 * is a page the target can execute, it must be an int3 (0xCC), as the
 * processor would decode it; where it is not, the instruction fetch there
 * stops the target. The injector decides which. */
static void return_from_call(void)
{
    int64_t at = (int64_t)t.regs.r_rsp;
    uint64_t ret = 0;
    uint8_t op = 0;

    t.regs.r_rax = (uint64_t)t.result;
    for (int64_t i = 0; i < t.result && i < (int64_t)sizeof(g_frame); i++)
        g_frame[i] = (uint8_t)(i * 7 + 3);
    t.regs.r_rbx ^= 0x5a5a;
    t.regs.r_r12 += 1;
    t.regs.r_rdi = 0;
    if (t.clobber_fp)
        t.fp.bytes[10] ^= 0xff;

    t.raised_when_returned = k.authid == SL_PTRACE_AUTHID;
    if (read_mem(at, &ret, sizeof(ret)) != 0) {
        t.regs.r_rip = 0;
        stop_target(SIGSEGV);
    } else if (!can_exec((intptr_t)ret)) {
        /* Code cannot be run from this address, or nothing is mapped there:
         * the processor stops on the first instruction, before running
         * anything. The call is over. */
        t.regs.r_rip = (int64_t)ret;
        stop_target(SIGSEGV);
        t.in_call = 0;
        return;
    } else if (read_mem((intptr_t)ret, &op, 1) != 0) {
        t.regs.r_rip = (int64_t)ret;
        stop_target(SIGSEGV);
    } else if (op != 0xcc) {
        /* Some other instruction: the target would run on into code the
         * model does not have. It never stops, as far as the injector can
         * see. */
        t.regs.r_rip = (int64_t)ret;
    } else {
        t.regs.r_rip = (int64_t)ret + 1;
        stop_target(SIGTRAP);
    }
    t.in_call = op == 0xcc ? 0 : 1;
}

/* What happened in the target by now. The clock only moves while the
 * injector waits, so every moment at which the target runs with a call in
 * flight and the payload's credentials raised is seen here. */
static void progress(void)
{
    if (!t.in_call || t.stopped)
        return;
    if (k.authid == SL_PTRACE_AUTHID)
        t.raised_while_running = 1;
    if (t.signal_first && !t.signalled && g_now_us >= t.signal_us) {
        t.signalled = 1;
        stop_target(t.signal_first);
        return;
    }
    if (!t.never && g_now_us >= t.end_us)
        return_from_call();
}

/* ---- what the injector calls, in place of the console's ---- */

static pid_t fake_getpid(void)
{
    return OWN_PID;
}

static long fake_syscall(long number, ...)
{
    va_list ap;
    long req, addr, data;
    pid_t pid;

    if (number != SYS_PTRACE)
        abort();
    va_start(ap, number);
    req = va_arg(ap, long);
    pid = va_arg(ap, pid_t);
    addr = va_arg(ap, long);
    data = va_arg(ap, long);
    va_end(ap);

    g_now_us += 1;
    if (pid != TARGET_PID)
        abort();

    switch (req) {
    case PT_ATTACH:
        t.attached = 1;
        stop_target(SIGSTOP);
        return 0;
    case PT_DETACH:
        t.attached = 0;
        t.stopped = 0;
        t.in_call = 0;
        return 0;
    case PT_CONTINUE:
        if (!t.stopped) {
            errno = EBUSY;
            return -1;
        }
        if (!t.in_call && is_fn(t.regs.r_rip)) {
            /* A call starts. */
            uint64_t args[6] = { t.regs.r_rdi, t.regs.r_rsi, t.regs.r_rdx, t.regs.r_rcx, t.regs.r_r8, t.regs.r_r9 };
            memcpy(t.args, args, sizeof(args));
            t.in_call = 1;
            t.signalled = 0;
            t.signal_us = g_now_us + t.ms * 500;
            t.end_us = g_now_us + t.ms * 1000;
            t.started = 1;
        } else {
            /* The target is continued after a stop: the signal number is
             * the one passed on, 0 for none. */
            if (t.nforwarded < (int)(sizeof(t.forwarded) / sizeof(t.forwarded[0])))
                t.forwarded[t.nforwarded] = (int)data;
            t.nforwarded++;
        }
        t.stopped = 0;
        return 0;
    case PT_GETREGS:
        if (!t.stopped) {
            errno = EBUSY;
            return -1;
        }
        memcpy((void *)(intptr_t)addr, &t.regs, sizeof(t.regs));
        return 0;
    case PT_SETREGS:
        if (!t.stopped) {
            errno = EBUSY;
            return -1;
        }
        memcpy(&t.regs, (void *)(intptr_t)addr, sizeof(t.regs));
        return 0;
    case PT_GETFPREGS:
        if (!t.stopped) {
            errno = EBUSY;
            return -1;
        }
        memcpy((void *)(intptr_t)addr, &t.fp, sizeof(t.fp));
        return 0;
    case PT_SETFPREGS:
        if (!t.stopped) {
            errno = EBUSY;
            return -1;
        }
        memcpy(&t.fp, (void *)(intptr_t)addr, sizeof(t.fp));
        return 0;
    case PT_IO: {
        struct ptrace_io_desc *io = (void *)(intptr_t)addr;
        int ok;
        if (!t.stopped) {
            errno = EBUSY;
            return -1;
        }
        if (t.fail_io_at > 0 && --t.fail_io_at == 0) {
            /* Nothing is transferred: a write that "failed" must not have
             * happened either. */
            io->piod_len = 0;
            errno = EFAULT;
            return -1;
        }
        if (io->piod_op == PIOD_READ_D)
            ok = read_mem((intptr_t)io->piod_offs, io->piod_addr, io->piod_len) == 0;
        else if (io->piod_op == PIOD_WRITE_D)
            ok = write_mem((intptr_t)io->piod_offs, io->piod_addr, io->piod_len) == 0;
        else
            abort();
        if (!ok) {
            io->piod_len = 0;
            errno = EFAULT;
            return -1;
        }
        return 0;
    }
    default:
        printf("inject: unexpected ptrace request %ld\n", req);
        abort();
    }
}

static pid_t fake_waitpid(pid_t pid, int *status, int options)
{
    if (pid != TARGET_PID || !(options & WNOHANG))
        abort();
    progress();
    if (!t.stopped)
        return 0;
    *status = 0x7f | (t.sig << 8);   /* FreeBSD WSTOPPED */
    return pid;
}

static int fake_usleep(useconds_t usec)
{
    g_now_us += (int64_t)usec;
    progress();
    return 0;
}

static int fake_clock_gettime(clockid_t clk, struct timespec *ts)
{
    if (clk != CLOCK_MONOTONIC)
        abort();
    ts->tv_sec = g_now_us / 1000000;
    ts->tv_nsec = (g_now_us % 1000000) * 1000;
    return 0;
}

static int fake_kill(pid_t pid, int sig)
{
    if (pid != TARGET_PID)
        abort();
    if (t.nsignals < (int)(sizeof(t.signals) / sizeof(t.signals[0])))
        t.signals[t.nsignals++] = sig;
    if (sig == SIGSTOP && t.attached) {
        /* A call the target did not return from is abandoned where it is. */
        stop_target(SIGSTOP);
        t.in_call = 0;
    }
    return 0;
}

static int fake_sysctl(const int *name, u_int namelen, void *oldp, size_t *oldlenp,
                       const void *newp, size_t newlen)
{
    const int mib[4] = { 1, 14, 8, 0 };   /* KERN_PROC_PROC */
    uint8_t *p = oldp;
    (void)newp;
    (void)newlen;
    if (namelen != 4 || memcmp(name, mib, sizeof(mib)) != 0)
        abort();
    if (!oldp) {
        *oldlenp = 0x200;
        return 0;
    }
    memset(p, 0, 0x200);
    *(int *)(p + 0) = 0x200;
    *(int *)(p + KINFO_PID_OFF) = TARGET_PID;
    strcpy((char *)(p + KINFO_COMM_OFF), "target");
    *oldlenp = 0x200;
    return 0;
}

static int prot_of(intptr_t addr, size_t len)
{
    int r = find_region(addr, len);
    if (r < 0)
        return -1;
    if (r == 0)
        return k.prot;
    if (r == REGION_FN)
        return k.fn_page_prot;
    return g_regions[r].prot;
}

/* Whether the processor can run code at `addr`: from the borrowed window
 * only while it is made executable. */
static int can_exec(intptr_t addr)
{
    int r = find_region(addr, 1);
    if (r < 0)
        return 0;
    return r == 0 ? (k.prot & PROT_EXEC) != 0 : g_regions[r].exec != 0;
}

/* Whether the write counted by `n` is one the test made to fail. */
static int fails(unsigned *n, unsigned at, unsigned from)
{
    (*n)++;
    return (at != 0 && *n == at) || (from != 0 && *n >= from);
}

int kernel_get_vmem_protection(pid_t pid, intptr_t addr, size_t len)
{
    (void)pid;
    k.prot_gets++;
    g_now_us += 3;
    return prot_of(addr, len);
}

int kernel_set_vmem_protection(pid_t pid, intptr_t addr, size_t len, int prot)
{
    (void)pid;
    k.prot_sets++;
    g_now_us += 3;
    if (fails(&k.n_prot, k.fail_prot_at, 0) || find_region(addr, len) != 0)
        return -1;
    k.prot = prot;
    return 0;
}

int kernel_dynlib_handle(pid_t pid, const char *basename, uint32_t *handle)
{
    (void)pid;
    (void)basename;
    *handle = 1;
    return 0;
}

intptr_t kernel_dynlib_dlsym(pid_t pid, uint32_t handle, const char *sym)
{
    (void)pid;
    (void)handle;
    (void)sym;
    return FN;
}

uint64_t kernel_get_ucred_authid(pid_t pid)
{
    (void)pid;
    k.cred_reads++;
    g_now_us += 3;
    return k.authid;
}

int32_t kernel_get_ucred_caps(pid_t pid, uint8_t caps[16])
{
    (void)pid;
    k.cred_reads++;
    g_now_us += 3;
    memcpy(caps, k.caps, 16);
    return 0;
}

int32_t kernel_set_ucred_authid(pid_t pid, uint64_t authid)
{
    (void)pid;
    k.cred_sets++;
    g_now_us += 3;
    if (fails(&k.n_cred, k.fail_cred_at, k.fail_cred_from))
        return -1;
    k.authid = authid;
    return 0;
}

int32_t kernel_set_ucred_caps(pid_t pid, const uint8_t caps[16])
{
    (void)pid;
    k.cred_sets++;
    g_now_us += 3;
    if (fails(&k.n_cred, k.fail_cred_at, k.fail_cred_from))
        return -1;
    memcpy(k.caps, caps, 16);
    return 0;
}

/* ---- the test ---- */

static uint8_t g_own_caps[16];
static struct reg g_orig_regs;
static struct fpreg g_orig_fp;
#define STACK_WORD 0x1122334455667788ULL

struct counts {
    unsigned cred_reads, cred_sets, prot_gets, prot_sets;
    uint64_t calls, ptrace;
};

static struct counts take_counts(void)
{
    struct counts c;
    sl_inject_counts n;
    sl_inject_get_counts(&n);
    memset(&c, 0, sizeof(c));
    c.cred_reads = k.cred_reads;
    c.cred_sets = k.cred_sets;
    c.prot_gets = k.prot_gets;
    c.prot_sets = k.prot_sets;
    c.calls = n.calls;
    c.ptrace = n.ptrace_steps;
    return c;
}

static struct counts since(struct counts a)
{
    struct counts b = take_counts();
    b.cred_reads -= a.cred_reads;
    b.cred_sets -= a.cred_sets;
    b.prot_gets -= a.prot_gets;
    b.prot_sets -= a.prot_sets;
    b.calls -= a.calls;
    b.ptrace -= a.ptrace;
    return b;
}

static void reset_model(void)
{
    memset(&k, 0, sizeof(k));
    memset(&t, 0, sizeof(t));
    memset(g_scratch, 0, sizeof(g_scratch));
    memset(g_frame, 0, sizeof(g_frame));
    memset(g_stack, 0, sizeof(g_stack));
    /* Code: nops, with one byte 0xCC in FN's page and none around FN_PLAIN. */
    memset(g_fn_code, 0x90, sizeof(g_fn_code));
    g_fn_code[FN_INT3 - (FN & ~0xfffLL)] = 0xcc;
    memset(g_plain_code, 0x90, sizeof(g_plain_code));
    memset(g_data_trap, 0, sizeof(g_data_trap));
    g_data_trap[0x10] = 0xcc;
    k.authid = OWN_AUTHID;
    for (int i = 0; i < 16; i++)
        g_own_caps[i] = (uint8_t)(0x10 + i);
    memcpy(k.caps, g_own_caps, 16);
    k.prot = PROT_READ | PROT_WRITE;
    k.fn_page_prot = PROT_READ | PROT_EXEC;
    g_regions[REGION_DATA].prot = PROT_READ;
    for (size_t i = 0; i < sizeof(t.regs) / sizeof(uint64_t); i++)
        ((uint64_t *)&t.regs)[i] = 0x1000 + i;
    t.regs.r_rip = (int64_t)CODE_RIP;
    t.regs.r_rsp = (int64_t)STACK_TOP;
    for (size_t i = 0; i < sizeof(t.fp); i++)
        t.fp.bytes[i] = (uint8_t)(i * 3);
    uint64_t word = STACK_WORD;
    if (write_mem(STACK_TOP - 0x208, &word, sizeof(word)) != 0)
        abort();
}

/* A call starts with the given result and duration. */
static void call_will_return(int64_t result, long ms)
{
    t.result = result;
    t.ms = ms;
    t.signal_first = 0;
    t.never = 0;
    t.started = 0;
    t.raised_while_running = 0;
    t.raised_when_returned = 0;
}

/* Everything the injector may touch is as it was, and the target is stopped
 * between calls. */
static void check_untouched(const sl_inject *ctx, const char *what)
{
    uint64_t word = 0;
    int bad = 0;

    if (memcmp(&t.regs, &g_orig_regs, sizeof(t.regs)) != 0) {
        printf("inject: %s: the target's registers were not put back (rip %llx, rsp %llx, rax %llx)\n",
               what, (unsigned long long)t.regs.r_rip, (unsigned long long)t.regs.r_rsp,
               (unsigned long long)t.regs.r_rax);
        bad = 1;
    }
    if (memcmp(&t.fp, &g_orig_fp, sizeof(t.fp)) != 0) {
        printf("inject: %s: the target's floating-point registers were not put back\n", what);
        bad = 1;
    }
    if (g_scratch[0xf00] != 0x00) {
        printf("inject: %s: the trap byte is still %02x\n", what, g_scratch[0xf00]);
        bad = 1;
    }
    if (read_mem(STACK_TOP - 0x208, &word, sizeof(word)) != 0 || word != STACK_WORD) {
        printf("inject: %s: the stack word is %llx\n", what, (unsigned long long)word);
        bad = 1;
    }
    if (k.authid != OWN_AUTHID) {
        printf("inject: %s: the payload's authid is %llx\n", what, (unsigned long long)k.authid);
        bad = 1;
    }
    if (memcmp(k.caps, g_own_caps, 16) != 0) {
        printf("inject: %s: the payload's caps were not put back\n", what);
        bad = 1;
    }
    if (k.prot != (PROT_READ | PROT_WRITE)) {
        printf("inject: %s: the protection of the borrowed window is %x\n", what, k.prot);
        bad = 1;
    }
    if (ctx->running || !t.stopped || t.in_call) {
        printf("inject: %s: the target is not stopped between calls (running %d, stopped %d, in a call %d)\n",
               what, ctx->running, t.stopped, t.in_call);
        bad = 1;
    }
    CHECK(bad == 0);
}

/* The target has its own credentials and protection, or the test says why
 * it should not. */
static void check_kernel_clean(void)
{
    CHECK(k.authid == OWN_AUTHID && memcmp(k.caps, g_own_caps, 16) == 0);
    CHECK(k.prot == (PROT_READ | PROT_WRITE));
}

int main(void)
{
    static const uint64_t args[6] = { 11, 22, 33, 44, 55, 66 };
    static uint8_t picture[0x100000];
    sl_inject ctx;
    struct counts c0, c;

    reset_model();

    /* No process of that name. */
    CHECK(sl_inject_begin("nosuchprocess", &ctx) == -1);

    CHECK(sl_inject_begin("target", &ctx) == 0);
    CHECK(ctx.attached == 1 && ctx.running == 0);
    CHECK(ctx.scratch == SCRATCH);
    /* The payload's credentials were read once, the window's protection once
     * to find it. */
    CHECK(k.cred_reads == 2);
    CHECK(k.prot_gets == 1);
    check_kernel_clean();
    g_orig_regs = t.regs;
    g_orig_fp = t.fp;
    /* The function the int3 in the target's code is tried with. */
    ctx.probe_fn = FN;

    /* 1. A call that returns at once, as for a key picture or for audio. The
     * target returns to the 0xCC byte in the function's own page, so the
     * borrowed window is not made executable and no trap byte is written.
     * The byte is tried first with a call of ctx.probe_fn, which ends the
     * same way. */
    call_will_return(8192, 0);
    c0 = take_counts();
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 8192);
    CHECK(memcmp(t.args, args, sizeof(args)) == 0);
    CHECK(t.started == 1);
    CHECK(ctx.code_trap == FN_INT3);
    CHECK(ctx.code_trap_tested == 1 && ctx.code_tried == 1);
    check_untouched(&ctx, "a call that returns at once");
    c = since(c0);
    /* The page of the function was read once, in a window of its own. Then a
     * window for the call that tries the byte and one for the call itself:
     * in each the credentials are raised once and given back once, which is
     * four kernel writes. */
    CHECK(c.calls == 2 && c.cred_sets == 12 && c.prot_sets == 0);
    CHECK(c.prot_gets == 1 && c.cred_reads == 0);
    CHECK(c.ptrace == 17);
    CHECK(t.raised_while_running == 1 && t.raised_when_returned == 1);

    /* The same call again reads nothing more from the kernel and makes eight
     * ptrace requests: the registers twice read and twice set, the stack word
     * read once and written twice, and the continue. */
    call_will_return(8192, 0);
    c0 = take_counts();
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 8192);
    check_untouched(&ctx, "a second call that returns at once");
    c = since(c0);
    CHECK(c.cred_sets == 4 && c.prot_sets == 0 && c.prot_gets == 0 && c.cred_reads == 0);
    CHECK(c.ptrace == 8);

    /* 2. A call that may block, as for a picture, with its floating-point
     * registers saved and the picture copied out by the call. */
    memset(picture, 0xee, sizeof(picture));
    call_will_return(123456, 12);
    t.clobber_fp = 1;
    ctx.copy_src = FRAME;
    ctx.copy_dst = picture;
    ctx.copy_cap = sizeof(picture);
    c0 = take_counts();
    CHECK(inj_call_wait(&ctx, FN, args, 1, 8) == 123456);
    check_untouched(&ctx, "a call that may block");
    c = since(c0);
    /* A window for the setup, closed before the target runs, and one for the
     * result. With the floating-point registers and the copy, eleven ptrace
     * requests. */
    CHECK(c.cred_sets == 8 && c.prot_sets == 0 && c.prot_gets == 0);
    CHECK(c.ptrace == 11);
    CHECK(t.raised_while_running == 0 && t.raised_when_returned == 0);
    CHECK(ctx.copy_len == 123456);
    CHECK(picture[0] == 3 && picture[1] == 10 && picture[123455] == (uint8_t)(123455 * 7 + 3) &&
          picture[123456] == 0xee);
    /* The request was for one call. */
    CHECK(ctx.copy_src == 0 && ctx.copy_dst == NULL && ctx.copy_cap == 0);
    t.clobber_fp = 0;
    call_will_return(5, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 5);
    CHECK(ctx.copy_len == 0);
    check_untouched(&ctx, "a call after one with a copy request");

    /* 3. Nothing is copied when the result does not fit or when it is empty;
     * the call still returns its result. */
    ctx.copy_src = FRAME;
    ctx.copy_dst = picture;
    ctx.copy_cap = 1000;
    call_will_return(2000, 0);
    CHECK(inj_call_wait(&ctx, FN, args, 0, 0) == 2000);
    CHECK(ctx.copy_len == 0);
    check_untouched(&ctx, "a result too large to copy");

    ctx.copy_cap = sizeof(picture);
    call_will_return(0, 0);
    CHECK(inj_call_wait(&ctx, FN, args, 0, 0) == 0);
    CHECK(ctx.copy_len == 0);
    check_untouched(&ctx, "an empty result");

    /* When the transfer fails, the call fails: the capture cannot use a
     * picture it does not have. The third transfer of a call without the
     * floating-point registers saved is the copy. */
    ctx.copy_src = FRAME;
    ctx.copy_dst = picture;
    ctx.copy_cap = sizeof(picture);
    call_will_return(77, 0);
    t.fail_io_at = 3;
    CHECK(inj_call_wait(&ctx, FN, args, 0, 0) == SL_CALL_ERROR);
    CHECK(ctx.copy_len == 0);
    check_untouched(&ctx, "a picture that could not be copied");

    /* A setup step that fails: the function is never run. The second
     * transfer writes the return address to the stack. */
    call_will_return(78, 0);
    t.fail_io_at = 2;
    c0 = take_counts();
    CHECK(sl_inject_call_fast(&ctx, FN, args) == SL_CALL_ERROR);
    CHECK(since(c0).ptrace > 0);
    CHECK(t.started == 0);
    check_untouched(&ctx, "a call whose setup failed");

    /* 4. A call that was not expected to block but does: the window closes
     * after SL_FAST_WINDOW_MS while the target still runs, and the call
     * completes as any other. */
    call_will_return(99, 200);
    c0 = take_counts();
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 99);
    check_untouched(&ctx, "a call that blocked although it was not expected to");
    c = since(c0);
    CHECK(c.cred_sets == 8);
    CHECK(t.raised_while_running == 1);
    CHECK(t.raised_when_returned == 0);

    /* 5. The target is stopped by another signal on the way: it is passed
     * on, and the call completes. */
    call_will_return(7, 10);
    t.signal_first = SIGWINCH;
    t.nforwarded = 0;
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 7);
    CHECK(t.nforwarded == 1 && t.forwarded[0] == SIGWINCH);
    check_untouched(&ctx, "a call interrupted by a signal");

    call_will_return(8, 10);
    t.signal_first = SIGSTOP;
    t.nforwarded = 0;
    c0 = take_counts();
    CHECK(inj_call_wait(&ctx, FN, args, 0, 0) == 8);
    /* SIGSTOP is not passed on. */
    CHECK(t.nforwarded == 1 && t.forwarded[0] == 0);
    check_untouched(&ctx, "a call interrupted by SIGSTOP");
    c = since(c0);
    /* A window for the setup, one for the stop, one for the result. */
    CHECK(c.cred_sets == 12);
    CHECK(t.raised_while_running == 0 && t.raised_when_returned == 0);

    /* 6. A call that never returns: after the timeout the target is stopped
     * and everything is put back; the call fails and counts as a stall. */
    call_will_return(1, 0);
    t.never = 1;
    t.nsignals = 0;
    c0 = take_counts();
    CHECK(sl_inject_call_fast(&ctx, FN, args) == SL_CALL_ERROR);
    check_untouched(&ctx, "a call that never returns");
    check_kernel_clean();
    CHECK(ctx.stall_count == 1);
    /* Kicked once it was clear the call hung, and stopped at the end. */
    CHECK(t.nsignals == 2 && t.signals[0] == SIGCONT && t.signals[1] == SIGSTOP);
    c = since(c0);
    /* Its window was closed on time: a window until then, one at the end. */
    CHECK(c.cred_sets == 8);
    CHECK(t.raised_while_running == 1 && t.raised_when_returned == 0);

    ctx.stall_count = 0;
    t.nsignals = 0;
    CHECK(inj_call_wait(&ctx, FN, args, 0, 5) == SL_CALL_ERROR);
    check_untouched(&ctx, "a blocking call that never returns");
    check_kernel_clean();
    CHECK(ctx.stall_count == 1);
    CHECK(t.nsignals == 2 && t.signals[0] == SIGCONT && t.signals[1] == SIGSTOP);

    /* 7. Reading and writing memory on its own opens a window of its own. */
    uint8_t got[16], put[16];
    call_will_return(64, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 64);
    memset(got, 0, sizeof(got));
    c0 = take_counts();
    CHECK(sl_inject_read_at(&ctx, FRAME, got, sizeof(got)) == 0);
    CHECK(got[0] == 3 && got[15] == (uint8_t)(15 * 7 + 3));
    c = since(c0);
    CHECK(c.calls == 0 && c.cred_sets == 4 && c.prot_sets == 0);
    check_untouched(&ctx, "a read on its own");
    CHECK(sl_inject_read_at(&ctx, FRAME + 0x100000, got, sizeof(got)) == -1);
    check_untouched(&ctx, "a read outside the target's memory");
    for (int i = 0; i < 16; i++)
        put[i] = (uint8_t)(0xf0 + i);
    CHECK(sl_inject_write_at(&ctx, FRAME + 16, put, sizeof(put)) == 0);
    CHECK(memcmp(g_frame + 16, put, sizeof(put)) == 0);
    check_untouched(&ctx, "a write on its own");

    /* 8. A frame as the capture makes it: a key picture request, a picture
     * with the copy, and one read of audio. Per frame, the credentials are
     * changed sixteen times and no protection at all, and nothing is read
     * from the kernel again. */
    c0 = take_counts();
    call_will_return(0, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 0);
    call_will_return(40000, 12);
    ctx.copy_src = FRAME;
    ctx.copy_dst = picture;
    ctx.copy_cap = sizeof(picture);
    CHECK(inj_call_wait(&ctx, FN, args, 0, 8) == 40000);
    CHECK(ctx.copy_len == 40000);
    call_will_return(8192, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 8192);
    c = since(c0);
    CHECK(c.calls == 3 && c.cred_sets == 16 && c.prot_sets == 0);
    CHECK(c.prot_gets == 0 && c.cred_reads == 0);
    CHECK(c.ptrace == 25);
    check_untouched(&ctx, "a frame");

    /* 9. A credential write that fails once in a restore is tried again: the
     * third write of a call is the first of its restore. */
    k.fail_cred_at = 3;
    k.n_cred = 0;
    call_will_return(1, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 1);
    check_untouched(&ctx, "a call with a credential write that failed once");
    CHECK(k.n_cred == 6);
    k.fail_cred_at = 0;

    /* 10. A function in code that has no int3 near it: the pages around it
     * are read once, none is used, and the calls go through the scratch
     * window. Upstream makes the window executable for each call and writes
     * an int3 into it; here the window is left as it is. It cannot be run,
     * so the target stops at the return address with a fault, and that ends
     * the call. The first call through the window writes the int3 all the
     * same and puts it back; the calls after it write nothing there. */
    {
        sl_inject win;
        CHECK(sl_inject_begin("target", &win) == 0);
        c0 = take_counts();
        call_will_return(4, 0);
        CHECK(sl_inject_call_fast(&win, FN_PLAIN, args) == 4);
        CHECK(win.code_trap == 0 && win.code_trap_none == 1);
        CHECK(win.scratch_trap_fault == 1);
        CHECK(memcmp(t.args, args, sizeof(args)) == 0 && t.started == 1);
        c = since(c0);
        /* One protection read for each page around the function, none for
         * the window; a window to read the page that is executable, and one
         * for the call. No change of protection. */
        CHECK(c.calls == 1 && c.cred_sets == 8 && c.prot_sets == 0);
        CHECK(c.prot_gets == 2 * SL_CODE_TRAP_PAGES - 1 && c.ptrace == 12);
        check_untouched(&win, "a call through the scratch window");

        /* The same call again: eight ptrace requests, as the int3 in the
         * window is no longer written. */
        c0 = take_counts();
        call_will_return(5, 0);
        CHECK(sl_inject_call_fast(&win, FN_PLAIN, args) == 5);
        c = since(c0);
        CHECK(c.cred_sets == 4 && c.prot_sets == 0 && c.prot_gets == 0);
        CHECK(c.ptrace == 8);
        check_untouched(&win, "a second call through the scratch window");
        check_kernel_clean();
        sl_inject_end(&win);

        /* 10d. A window that can be run all the same, as if the kernel did
         * not stop an instruction fetch there: the int3 written for the first
         * call runs, so one is written for each call, as upstream does. */
        k.prot = PROT_READ | PROT_WRITE | PROT_EXEC;
        sl_inject run;
        CHECK(sl_inject_begin("target", &run) == 0);
        c0 = take_counts();
        call_will_return(7, 0);
        CHECK(sl_inject_call_fast(&run, FN_PLAIN, args) == 7);
        CHECK(run.scratch_trap_fault == 0);
        c = since(c0);
        CHECK(c.cred_sets == 8 && c.prot_sets == 0 && c.ptrace == 12);
        call_will_return(8, 0);
        c0 = take_counts();
        CHECK(sl_inject_call_fast(&run, FN_PLAIN, args) == 8);
        c = since(c0);
        CHECK(c.cred_sets == 4 && c.prot_sets == 0 && c.ptrace == 11);
        /* The protection of the window is what the kernel made of it here;
         * the test expects the one the injector leaves. */
        k.prot = PROT_READ | PROT_WRITE;
        check_untouched(&run, "a call through a window that can be run");
        sl_inject_end(&run);

        /* 10a. With a function to try an int3 with. The page of data below
         * FN_PLAIN's page holds a byte 0xCC and is not writable: it is read,
         * and the int3 in it is tried with a call. The target stops at it,
         * as code cannot be run from data; the call is dropped and the target
         * resumes where it was: no signal is passed on to it and it is not
         * stopped again. The calls then use the scratch window. */
        sl_inject probe;
        CHECK(sl_inject_begin("target", &probe) == 0);
        probe.probe_fn = FN;
        t.nforwarded = 0;
        t.nsignals = 0;
        c0 = take_counts();
        call_will_return(4, 0);
        CHECK(sl_inject_call_fast(&probe, FN_PLAIN, args) == 4);
        CHECK(probe.code_trap == 0 && probe.code_trap_none == 1);
        CHECK(probe.code_trap_tested == 0 && probe.code_tried == 1);
        CHECK(probe.code_pages == 2 * SL_CODE_TRAP_PAGES - 1);
        CHECK(probe.code_mapped == 2 && probe.code_exec == 1);
        CHECK(probe.code_read == 2 && probe.code_cc == 1);
        CHECK(t.nforwarded == 0 && t.nsignals == 0);
        CHECK(memcmp(t.args, args, sizeof(args)) == 0 && t.started == 1);
        c = since(c0);
        /* A window for each page tried, read or not: every page is tried
         * from here on, as the kernel does not report them all. Then one for
         * the call that tried the int3 and did not return, and one for the
         * call through the scratch window, which writes its int3 for the
         * first call and changes no protection. The protection reads are one
         * per page. */
        CHECK(c.calls == 2 && c.cred_sets == 4 * (2 * SL_CODE_TRAP_PAGES + 1) && c.prot_sets == 0);
        CHECK(c.prot_gets == 2 * SL_CODE_TRAP_PAGES - 1);
        check_untouched(&probe, "an int3 in a page that cannot be run");
        sl_inject_end(&probe);

        /* 10b. The kernel reports the page of the function in other ways
         * than it is. */
        /* Not executable, as the kernel reports it. With a function to try
         * the int3 with, the byte is used once a call has returned to it;
         * without one, the page is not read and the calls use the scratch
         * window. */
        k.fn_page_prot = PROT_READ;
        CHECK(sl_inject_begin("target", &probe) == 0);
        call_will_return(6, 0);
        CHECK(sl_inject_call_fast(&probe, FN, args) == 6);
        CHECK(probe.code_trap == 0 && probe.code_trap_none == 1);
        CHECK(probe.code_read == 0 && probe.code_tried == 0);
        CHECK(probe.code_page_prot == PROT_READ);
        check_untouched(&probe, "a page the kernel reports as not executable, with nothing to try its byte with");
        sl_inject_end(&probe);

        CHECK(sl_inject_begin("target", &probe) == 0);
        probe.probe_fn = FN;
        call_will_return(6, 0);
        c0 = take_counts();
        CHECK(sl_inject_call_fast(&probe, FN, args) == 6);
        CHECK(probe.code_trap == FN_INT3 && probe.code_trap_tested == 1);
        CHECK(probe.code_read == 1 && probe.code_tried == 1);
        CHECK(probe.code_mapped == 1 && probe.code_exec == 0);
        c = since(c0);
        CHECK(c.calls == 2 && c.prot_sets == 0 && c.prot_gets == 1);
        check_untouched(&probe, "an int3 in a page the kernel reports as not executable");
        sl_inject_end(&probe);

        /* Not mapped, as the kernel reports it. The page is read all the
         * same, with a function to try the int3 with, but no byte of it is
         * used: the kernel cannot say that the target cannot write it. The
         * calls use the scratch window. */
        k.fn_page_prot = -1;
        CHECK(sl_inject_begin("target", &probe) == 0);
        probe.probe_fn = FN;
        call_will_return(6, 0);
        c0 = take_counts();
        CHECK(sl_inject_call_fast(&probe, FN, args) == 6);
        CHECK(probe.code_trap == 0 && probe.code_trap_none == 1 && probe.code_tried == 0);
        CHECK(probe.code_read == 1 && probe.code_cc == 1);
        CHECK(probe.code_mapped == 0 && probe.code_exec == 0);
        c = since(c0);
        /* A window for every page tried (see step 10a) and one for the call
         * through the scratch window; one protection read for each page. */
        CHECK(c.calls == 1 && c.cred_sets == 4 * (2 * SL_CODE_TRAP_PAGES) && c.prot_sets == 0);
        CHECK(c.prot_gets == 2 * SL_CODE_TRAP_PAGES - 1);
        check_untouched(&probe, "a page the kernel reports as not mapped");
        sl_inject_end(&probe);

        CHECK(sl_inject_begin("target", &probe) == 0);
        call_will_return(6, 0);
        CHECK(sl_inject_call_fast(&probe, FN, args) == 6);
        CHECK(probe.code_trap == 0 && probe.code_trap_none == 1);
        CHECK(probe.code_read == 0 && probe.code_tried == 0);
        check_untouched(&probe, "a page the kernel reports as not mapped, with nothing to try its byte with");
        k.fn_page_prot = PROT_READ | PROT_EXEC;
        sl_inject_end(&probe);

        /* A page the target can write is never used, whatever the kernel
         * reports of it. */
        k.fn_page_prot = PROT_READ | PROT_WRITE | PROT_EXEC;
        CHECK(sl_inject_begin("target", &probe) == 0);
        probe.probe_fn = FN;
        call_will_return(6, 0);
        CHECK(sl_inject_call_fast(&probe, FN, args) == 6);
        CHECK(probe.code_trap == 0 && probe.code_trap_none == 1);
        CHECK(probe.code_read == 0 && probe.code_tried == 0);
        check_untouched(&probe, "a page the target can write");
        k.fn_page_prot = PROT_READ | PROT_EXEC;
        sl_inject_end(&probe);

        /* 10c. The kernel reports a page executable that is not, and there
         * is no function to try the int3 with: a call ends at that int3, is
         * dropped, and the target resumes where it was without a signal.
         * The calls after it use the scratch window. */
        g_regions[REGION_DATA].prot = PROT_READ | PROT_EXEC;
        CHECK(sl_inject_begin("target", &probe) == 0);
        t.nforwarded = 0;
        t.nsignals = 0;
        call_will_return(9, 0);
        CHECK(sl_inject_call_fast(&probe, FN_PLAIN, args) == SL_CALL_ERROR);
        CHECK(probe.code_trap == 0 && probe.code_trap_none == 1);
        CHECK(probe.code_trap_tested == -1);
        CHECK(t.nforwarded == 0 && t.nsignals == 0);
        CHECK(probe.scratch_trap_fault == 0);
        check_untouched(&probe, "a call that ended at an int3 that cannot be run");
        call_will_return(9, 0);
        CHECK(sl_inject_call_fast(&probe, FN_PLAIN, args) == 9);
        CHECK(probe.scratch_trap_fault == 1);
        check_untouched(&probe, "the call after one that ended at an int3 that cannot be run");
        sl_inject_end(&probe);
        g_regions[REGION_DATA].prot = PROT_READ;

        /* That detached the target: attach again. The new context has no
         * function to try the byte with: as the kernel reports its page
         * executable, the byte is used without being tried. */
        CHECK(sl_inject_begin("target", &ctx) == 0);
        call_will_return(8192, 0);
        CHECK(sl_inject_call_fast(&ctx, FN, args) == 8192);
        CHECK(ctx.code_trap == FN_INT3 && ctx.code_trap_tested == 0);
    }
    check_untouched(&ctx, "after attaching again");

    /* 10. The credentials cannot be given back: the call fails and the
     * payload keeps the debugger's credentials, as upstream has it. */
    k.fail_cred_from = 3;
    k.n_cred = 0;
    call_will_return(5, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == SL_CALL_ERROR);
    CHECK(k.authid == SL_PTRACE_AUTHID);
    CHECK(k.n_cred == 2 + 6);
    k.fail_cred_from = 0;
    /* The next call still knows the payload's own credentials and puts them
     * back. */
    call_will_return(6, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 6);
    check_untouched(&ctx, "a call after the credentials could not be given back");
    check_kernel_clean();
    /* With nothing remembered and the kernel reporting the debugger's
     * authid, a call refuses rather than take those for the payload's own,
     * and does not touch the target. */
    g_own_cred_known = 0;
    k.authid = SL_PTRACE_AUTHID;
    call_will_return(7, 0);
    c0 = take_counts();
    CHECK(sl_inject_call_fast(&ctx, FN, args) == SL_CALL_ERROR);
    CHECK(since(c0).ptrace == 0);
    CHECK(g_own_cred_known == 0);
    CHECK(t.started == 0);
    k.authid = OWN_AUTHID;
    memcpy(k.caps, g_own_caps, 16);
    call_will_return(7, 0);
    CHECK(sl_inject_call_fast(&ctx, FN, args) == 7);
    CHECK(g_own_cred_known == 1 && g_own_cred.authid == OWN_AUTHID);
    check_untouched(&ctx, "the first call of a payload");
    check_kernel_clean();

    /* 11. The CPU time of the parts of a call is counted on one call in
     * SL_INJECT_TIMING_EVERY, and only there. */
    {
        sl_inject_counts n;
        uint64_t before[5];
        int guard = 0;

        sl_inject_get_counts(&n);
        /* Run calls until the next one is not timed. */
        while ((n.calls + 1) % SL_INJECT_TIMING_EVERY == 1) {
            call_will_return(9, 0);
            CHECK(sl_inject_call_fast(&ctx, FN, args) == 9);
            sl_inject_get_counts(&n);
            CHECK(guard++ < SL_INJECT_TIMING_EVERY);
        }
        before[0] = n.cpu_cred_ns; before[1] = n.cpu_prot_ns; before[2] = n.cpu_ptrace_ns;
        before[3] = n.cpu_wait_ns; before[4] = n.cpu_other_ns;
        call_will_return(9, 0);
        CHECK(sl_inject_call_fast(&ctx, FN, args) == 9);
        sl_inject_get_counts(&n);
        CHECK(n.cpu_cred_ns == before[0] && n.cpu_prot_ns == before[1] && n.cpu_ptrace_ns == before[2]);
        CHECK(n.cpu_wait_ns == before[3] && n.cpu_other_ns == before[4]);

        /* Until the next one is timed. */
        guard = 0;
        while ((n.calls + 1) % SL_INJECT_TIMING_EVERY != 1) {
            call_will_return(9, 0);
            CHECK(sl_inject_call_fast(&ctx, FN, args) == 9);
            sl_inject_get_counts(&n);
            CHECK(guard++ < SL_INJECT_TIMING_EVERY);
        }
        call_will_return(9, 0);
        CHECK(sl_inject_call_fast(&ctx, FN, args) == 9);
        sl_inject_get_counts(&n);
        CHECK(n.cpu_cred_ns > before[0]);
        /* No protection is changed for these calls. */
        CHECK(n.cpu_prot_ns == before[1]);
        CHECK(n.cpu_ptrace_ns > before[2]);
        CHECK(n.cpu_other_ns > before[4]);
        CHECK(g_timing == 0);
    }
    check_untouched(&ctx, "after the timed calls");

    /* 12. Detaching leaves the target running, as it was. */
    sl_inject_end(&ctx);
    CHECK(ctx.attached == 0);
    CHECK(t.attached == 0 && t.stopped == 0);
    CHECK(memcmp(&t.regs, &g_orig_regs, sizeof(t.regs)) == 0);
    check_kernel_clean();

    if (failures == 0)
        printf("inject ok (registers, memory, credentials and protection put back on every path; "
               "fewer kernel calls per remote call)\n");
    return failures ? 1 : 0;
}
