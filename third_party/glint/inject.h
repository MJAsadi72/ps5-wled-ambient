#ifndef GLINT_INJECT_H
#define GLINT_INJECT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

/*
 * Ptrace injector: stops a system process, borrows a writable page as scratch
 * and runs single function calls in it through a trap trampoline. (Local
 * modification: the borrowed page is not made executable; see
 * scratch_trap_fault below.)
 */
typedef struct sl_inject {
    pid_t    target_pid;
    pid_t    thread_pid;     /* 0 means use target_pid */
    intptr_t scratch;        /* writable scratch area in target */
    size_t   scratch_len;
    int      attached;
    int      running;        /* target must be stopped before use */
    int      quarantined;    /* remote call got stuck, refuse further calls */
    int      stall_count;    /* times a remote call had to be kicked with SIGCONT */
    const char *stage;       /* last operation, for the capture log */
    int      last_errno;     /* errno from the last failed operation */
    uint64_t last_rip;       /* target RIP at attach, for diagnostics */
    int      last_prot;      /* protection read for the scratch page, for diagnostics */
    /* Local addition: an int3 in the target's own code that calls return to
     * (find_code_trap() in inject.c), so that no trap byte needs to be
     * written for a call. 0 until looked for; code_trap_none is set when
     * none was found near the first function called, and the calls use the
     * scratch window.
     *
     * probe_fn, if it is set before the first call, is a function of the
     * target that can be called at any time without effect (the capture sets
     * its getpid). Each int3 found in the target's code is tried with a call
     * of that function before the calls rely on it. Without it, only a page
     * the kernel reports as executable is used, untried. A page the kernel
     * reports as writable, or not as mapped, is never used.
     *
     * What the search found, for the log. */
    intptr_t code_trap;
    int      code_trap_none;
    intptr_t probe_fn;
    intptr_t code_trap_near;     /* the function its pages were searched around */
    int      code_page_prot;     /* the protection the kernel reports for that
                                  * function's page */
    unsigned char code_pages;   /* pages looked at */
    unsigned char code_mapped;  /* of them mapped, as the kernel reports */
    unsigned char code_exec;     /* of them executable, as the kernel reports */
    unsigned char code_read;    /* pages that were read */
    unsigned char code_cc;      /* pages read that hold a byte 0xCC */
    unsigned char code_tried;   /* int3s tried with a call of probe_fn */
    signed char   code_trap_tested; /* 1: the int3 in use passed that call.
                                      * -1: it passed, and a later call could
                                      * not return to it */
    /* Local addition. A call through the scratch window makes the target
     * return to scratch+0xf00 without the window being made executable, as
     * upstream does: the window cannot be run, so the instruction fetch there
     * faults and that stop ends the call. The first such call writes an int3
     * there all the same and puts it back, in case the window can be run. */
    int      scratch_trap_fault; /* 1: that call ended by a fault at the byte,
                                  * so no byte is written from then on */
    /* Memory to copy out of the target after the next call, while the
     * call's last credential window is still open: from copy_src to
     * copy_dst, if the call returns more than 0 and at most copy_cap bytes.
     * The request is for one call; copy_len is how much was copied. */
    intptr_t copy_src;
    void    *copy_dst;
    size_t   copy_cap;
    size_t   copy_len;
} sl_inject;

/* Returned by the remote-call functions on failure (0x8000000000000000). */
#define SL_CALL_ERROR INT64_MIN

/*
 * Call `fn` inside the target with up to six integer arguments (SysV order:
 * rdi, rsi, rdx, rcx, r8, r9). Returns rax, or SL_CALL_ERROR.
 * Set save_fp to preserve and restore the target's x87/SSE state.
 */
int64_t inj_call_fast(sl_inject *ctx, intptr_t fn, const uint64_t args[6], int save_fp);
int64_t sl_inject_call_fast(sl_inject *ctx, intptr_t fn, const uint64_t args[6]);

/*
 * Local addition: inj_call_fast() for a call that is known to take about
 * expect_ms milliseconds (ReadVideo waiting for the next frame). The first
 * poll for its result waits that long, which saves most of the polls a
 * blocking call otherwise gets. The call itself is the same.
 */
int64_t inj_call_wait(sl_inject *ctx, intptr_t fn, const uint64_t args[6], int save_fp, int expect_ms);

/* Pid of the first process whose name matches, or -1. */
int sl_find_pid(const char *name);

/* dlsym of `sym` inside `basename` mapped in `pid`, or 0. */
intptr_t sl_resolve_in(pid_t pid, const char *basename, const char *sym);

/* Attach to the named process and stop it. 0 on success. */
int sl_inject_begin(const char *name, sl_inject *ctx);

/* Log the target's mapped pages around the stop point on the next failed attach, then clear. */
void sl_inject_set_map_dump(FILE *out);

/* Stop the target if it is running. 0 on success. */
int sl_inject_ensure_stopped(sl_inject *ctx);

/* Read/write target memory through PT_IO. 0 on success. */
int sl_inject_read_at(sl_inject *ctx, intptr_t addr, void *buf, size_t len);
int sl_inject_write_at(sl_inject *ctx, intptr_t addr, const void *buf, size_t len);

/* Detach and resume the target. */
void sl_inject_end(sl_inject *ctx);

/* Local addition: work counters for the payload's periodic capture line.
 * Totals since the payload started; only the capture thread updates them. */
typedef struct sl_inject_counts {
    uint64_t calls;        /* remote calls attempted */
    uint64_t ptrace_steps; /* ptrace requests issued */
    uint64_t cred_changes; /* times the payload's credentials were raised for ptrace and restored */
    uint64_t polls;        /* waitpid() polls spent waiting for a remote call to trap */
    /* CPU time of the parts of the sampled calls, one call in 16: changing
     * the payload's credentials, changing the protection of the scratch
     * window, ptrace requests, waiting for the target, and the rest. */
    uint64_t cpu_cred_ns;
    uint64_t cpu_prot_ns;
    uint64_t cpu_ptrace_ns;
    uint64_t cpu_wait_ns;
    uint64_t cpu_other_ns;
} sl_inject_counts;

void sl_inject_get_counts(sl_inject_counts *out);

#endif
