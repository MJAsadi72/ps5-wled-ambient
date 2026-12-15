#include "inject.h"

#ifdef SL_PS5

#include "glint.h"        /* sl_cpu_thread_ns(), local addition */

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <x86/reg.h>

#include <ps5/kernel.h>

#define SYS_PTRACE 26

/* Local addition: counters behind sl_inject_get_counts(). Only the capture
 * thread updates them; another thread reads them for the periodic log. */
static _Atomic uint64_t g_count_calls, g_count_steps, g_count_cred, g_count_polls;

/* Local addition: CPU time of the parts of the sampled calls (one call in
 * SL_INJECT_TIMING_EVERY), by kind of work. Each kernel helper is built
 * from several system calls, so what a remote call costs is mostly decided
 * here. Reading the thread's CPU time is a system call too, which is why
 * only some calls are timed. While a call is timed, the time since the
 * previous mark belongs to `g_timing_bucket`. */
static _Atomic uint64_t g_cpu_cred, g_cpu_prot, g_cpu_ptrace, g_cpu_wait, g_cpu_other;
static int g_timing;
static uint64_t g_timing_at;
static _Atomic uint64_t *g_timing_bucket;

static void timing_mark(_Atomic uint64_t *bucket)
{
    if (!g_timing) return;
    uint64_t now = sl_cpu_thread_ns();
    *g_timing_bucket += now - g_timing_at;
    g_timing_at = now;
    g_timing_bucket = bucket;
}

void sl_inject_get_counts(sl_inject_counts *out)
{
    out->calls = g_count_calls;
    out->ptrace_steps = g_count_steps;
    out->cred_changes = g_count_cred;
    out->polls = g_count_polls;
    out->cpu_cred_ns = g_cpu_cred;
    out->cpu_prot_ns = g_cpu_prot;
    out->cpu_ptrace_ns = g_cpu_ptrace;
    out->cpu_wait_ns = g_cpu_wait;
    out->cpu_other_ns = g_cpu_other;
}

/*
 * Authid temporarily installed on the payload process while it attaches to
 * a system process as a debugger. The payload keeps its original authid in
 * `saved_authid` across the ptrace call and restores it before returning.
 */
#define SL_PTRACE_AUTHID 0x4800000000010003ULL

/*
 * struct kinfo_proc offsets used by sl_find_pid.
 *
 * We walk the KERN_PROC_PROC sysctl output (mib = { CTL_KERN, KERN_PROC,
 * KERN_PROC_PROC }) rather than linking the FreeBSD libutil helpers. Each
 * entry starts with its total size as an int, so we read the pid at +0x48
 * and the comm string at +0x1bf relative to that entry.
 */
#define KINFO_PID_OFF   0x48
#define KINFO_COMM_OFF  0x1bf

/* Attach retry: SIGSTOP is delivered asynchronously, so the stopped state
 * takes a few ms to settle after PT_ATTACH. We poll waitpid() in 5 ms
 * increments for up to this many ms before giving up. */
#define SL_WAIT_STOP_MS 1995
#define SL_WAIT_STEP_MS 5

/*
 * Credentials for ptrace. ptrace on the console only works while the payload
 * holds the debugger authid and full caps, and swapping those in and out
 * costs four kernel calls. A remote call is a fixed run of ptrace requests on
 * a stopped target, so inj_call_fast() keeps one "window" open for its setup
 * requests and one for its teardown (local modification; upstream swaps the
 * credentials around every single request). A window is never open while the
 * target runs for long: only across a call that is expected to return at
 * once, and for at most SL_FAST_WINDOW_MS (see inj_call_wait).
 */
typedef struct sl_cred {
    pid_t    self;
    uint64_t authid;
    uint8_t  caps[16];
} sl_cred;

/* The payload's own authid and caps. They are read from the kernel once:
 * nothing changes them while the payload runs, except cred_raise() and
 * cred_restore() below, which put them back (local modification; upstream
 * reads them for every request). They are only ever read while no window is
 * open, so the debugger credentials cannot be taken for the payload's own;
 * should that happen all the same, the request fails. */
static sl_cred g_own_cred;
static int g_own_cred_known;

static int cred_load(sl_cred *c)
{
    if (!g_own_cred_known) {
        timing_mark(&g_cpu_cred);
        sl_cred own;
        own.self = getpid();
        own.authid = kernel_get_ucred_authid(own.self);
        if (own.authid == 0 || own.authid == SL_PTRACE_AUTHID) return -1;
        if (kernel_get_ucred_caps(own.self, own.caps) != 0) return -1;
        g_own_cred = own;
        g_own_cred_known = 1;
    }
    *c = g_own_cred;
    return 0;
}

/* Give the payload the debugger authid and full caps. */
static int cred_raise(const sl_cred *c)
{
    uint8_t full_caps[16];
    memset(full_caps, 0xff, sizeof(full_caps));

    timing_mark(&g_cpu_cred);
    if (kernel_set_ucred_authid(c->self, SL_PTRACE_AUTHID) != 0) return -1;
    if (kernel_set_ucred_caps(c->self, full_caps) != 0) {
        kernel_set_ucred_authid(c->self, c->authid);
        return -1;
    }
    g_count_cred++;
    return 0;
}

/* Give the credentials back. Takes a non-const pointer so the caps reach
 * kernel_set_ucred_caps() exactly as they do in upstream's code. Tries more
 * than once, because a failure here would leave the payload with debugger
 * rights. Keeps errno, which carries the result of the last ptrace request,
 * unless restoring fails. */
static int cred_restore(sl_cred *c)
{
    timing_mark(&g_cpu_cred);
    int err = errno;
    int ok = 0;
    for (int attempt = 0; attempt < 3 && !ok; attempt++) {
        int caps_ok = kernel_set_ucred_caps(c->self, c->caps);
        int authid_ok = kernel_set_ucred_authid(c->self, c->authid);
        ok = caps_ok == 0 && authid_ok == 0;
    }
    if (ok) errno = err;
    return ok;
}

/* One ptrace request while a window is open. */
static long step_ptrace(int req, pid_t pid, void *addr, int data)
{
    timing_mark(&g_cpu_ptrace);
    g_count_steps++;
    errno = 0;
    return syscall(SYS_PTRACE, req, pid, addr, data);
}

/*
 * ptrace with the payload temporarily given the debugger authid and full caps.
 * Restores authid and caps afterwards and preserves errno.
 */
static long inj_ptrace(int req, pid_t pid, void *addr, int data)
{
    sl_cred cred;
    if (cred_load(&cred) != 0) return -1;
    if (cred_raise(&cred) != 0) return -1;

    long rc = step_ptrace(req, pid, addr, data);
    cred_restore(&cred);
    return rc;
}

int sl_find_pid(const char *name)
{
    int mib[4] = { 1, 14, 8, 0 };
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0) return -1;

    char *buf = malloc(len);
    if (!buf) return -1;

    int pid = -1;
    if (sysctl(mib, 4, buf, &len, NULL, 0) == 0) {
        char *end = buf + len;
        for (char *p = buf; p < end;) {
            int entry_size = *(int *)p;
            if (entry_size <= 0) break;
            if (strcmp(p + KINFO_COMM_OFF, name) == 0) {
                pid = *(int *)(p + KINFO_PID_OFF);
                break;
            }
            p += entry_size;
        }
    }
    free(buf);
    return pid;
}

intptr_t sl_resolve_in(pid_t pid, const char *basename, const char *sym)
{
    uint32_t handle = 0;
    if (kernel_dynlib_handle(pid, basename, &handle) != 0) return 0;
    return kernel_dynlib_dlsym(pid, handle, sym);
}

static pid_t tracee(const sl_inject *ctx)
{
    return ctx->thread_pid > 0 ? ctx->thread_pid : ctx->target_pid;
}

/* Poll waitpid until the target is stopped by a signal, or SL_WAIT_STOP_MS
 * elapses. Returns 0 if a stop was observed, -1 on timeout or wait error. */
static int wait_for_stop(pid_t pid)
{
    int status;
    for (int waited = 0; waited < SL_WAIT_STOP_MS; waited += SL_WAIT_STEP_MS) {
        pid_t r = waitpid(pid, &status, WNOHANG | WUNTRACED);
        /* FreeBSD WSTOPPED(status): low 8 bits are 0x7f. */
        if (r == pid) return (status & 0x7f) == 0x7f ? 0 : -1;
        if (r < 0 && errno != EINTR) return -1;
        usleep(SL_WAIT_STEP_MS * 1000);
    }
    return -1;
}

/*
 * Attach to `name` and stop it. Retries EPERM/EBUSY for about 2 s, then
 * records a scratch area just below the stopped RIP.
 */
static FILE *g_map_dump;

void sl_inject_set_map_dump(FILE *out)
{
    g_map_dump = out;
}

#define SL_MAP_DUMP_SPAN 0x200000
#define SL_MAP_DUMP_STEP 0x4000

static void dump_map(sl_inject *ctx, uint64_t center, uint64_t rsp)
{
    if (!g_map_dump) return;
    FILE *out = g_map_dump;
    g_map_dump = NULL;

    fprintf(out, "map dump rip=0x%llx rsp=0x%llx pid=%d\n",
            (unsigned long long)center, (unsigned long long)rsp, ctx->target_pid);
    uint64_t lo = center > SL_MAP_DUMP_SPAN ? center - SL_MAP_DUMP_SPAN : 0x1000;
    uint64_t hi = center + SL_MAP_DUMP_SPAN;
    for (uint64_t a = lo; a < hi; a += SL_MAP_DUMP_STEP) {
        int p = kernel_get_vmem_protection(ctx->target_pid, (intptr_t)a, SL_MAP_DUMP_STEP);
        if (p >= 0) fprintf(out, "  0x%llx prot=0x%x\n", (unsigned long long)a, (unsigned)p);
    }
    fflush(out);
}

#define SL_SCRATCH_PROT_RW 0x80000002u
#define SL_SCRATCH_WINDOW  0x4000

static int prot_is_rw(int prot)
{
    return prot >= 0 && ((uint32_t)prot & SL_SCRATCH_PROT_RW) == 2;
}

/*
 * Pick a 16 KB writable window for the trap and the call: rip - 0x4000 first.
 * If that page isn't mapped writable, scan outward from RIP in 16 KB steps for
 * the nearest writable window.
 */
static int pick_scratch(sl_inject *ctx, uint64_t rip_page, intptr_t *out)
{
    int prot = -1;
    if (rip_page > SL_SCRATCH_WINDOW) {
        prot = kernel_get_vmem_protection(ctx->target_pid,
                                          (intptr_t)(rip_page - SL_SCRATCH_WINDOW), 0x1000);
        if (prot_is_rw(prot)) {
            *out = (intptr_t)((rip_page - SL_SCRATCH_WINDOW) & ~(uint64_t)(SL_SCRATCH_WINDOW - 1));
            ctx->last_prot = prot;
            return 0;
        }
    }

    for (uint64_t d = SL_SCRATCH_WINDOW; d <= SL_MAP_DUMP_SPAN; d += SL_SCRATCH_WINDOW) {
        for (int dir = -1; dir <= 1; dir += 2) {
            if (dir < 0 && rip_page < d) continue;
            uint64_t a = dir < 0 ? rip_page - d : rip_page + d;
            a &= ~(uint64_t)(SL_SCRATCH_WINDOW - 1);
            prot = kernel_get_vmem_protection(ctx->target_pid, (intptr_t)a, SL_SCRATCH_WINDOW);
            if (prot_is_rw(prot)) {
                *out = (intptr_t)a;
                ctx->last_prot = prot;
                return 0;
            }
        }
    }
    ctx->last_prot = prot;
    return -1;
}

/* Attach errors worth retrying. On FreeBSD/PS5, PT_ATTACH can fail with
 * EBUSY (another tracer is attaching) or EEXIST (the target is already
 * being traced) during normal rapid-restart windows; both clear in a few
 * tens of ms. */
#define SL_ATTACH_EEXIST 17
#define SL_ATTACH_EBUSY  16

int sl_inject_begin(const char *name, sl_inject *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->stage = "find-pid";
    ctx->target_pid = sl_find_pid(name);
    if (ctx->target_pid <= 0) return -1;

    ctx->stage = "attach";
    long rc = inj_ptrace(PT_ATTACH, ctx->target_pid, NULL, 0);
    ctx->last_errno = errno;
    if (rc != 0) {
        for (int tries = 199; ; tries--) {
            if (ctx->last_errno != SL_ATTACH_EEXIST && ctx->last_errno != SL_ATTACH_EBUSY) goto fail;
            if (tries == 0) goto fail;
            usleep(10000);
            rc = inj_ptrace(PT_ATTACH, ctx->target_pid, NULL, 0);
            ctx->last_errno = errno;
            if (rc == 0) break;
        }
    }

    ctx->stage = "wait-stop";
    ctx->running = 1;
    if (wait_for_stop(ctx->target_pid) != 0) goto fail;

    ctx->stage = "get-regs";
    struct reg regs;
    if (inj_ptrace(PT_GETREGS, ctx->target_pid, &regs, 0) != 0) goto fail;

    ctx->stage = "scratch-prot";
    uint64_t rip_page = regs.r_rip & ~0xfffULL;
    ctx->last_rip = regs.r_rip;
    ctx->thread_pid = ctx->target_pid;
    ctx->scratch_len = 0x4000;
    if (pick_scratch(ctx, rip_page, &ctx->scratch) != 0) {
        ctx->last_errno = errno;
        dump_map(ctx, rip_page, regs.r_rsp);
        goto fail;
    }

    ctx->attached = 1;
    ctx->running = 0;
    ctx->stage = "attached";
    return 0;

fail:
    ctx->last_errno = errno;
    if (ctx->running) sl_inject_ensure_stopped(ctx);
    if (inj_ptrace(PT_DETACH, ctx->target_pid, NULL, 0) != 0) {
        kill(ctx->target_pid, SIGCONT);
    }
    ctx->attached = 0;
    ctx->running = 0;
    return -1;
}

int sl_inject_ensure_stopped(sl_inject *ctx)
{
    if (!ctx || !ctx->attached) return -1;
    if (!ctx->running) return 0;

    /* PT_GETREGS only succeeds while the target is already stopped. */
    struct reg regs;
    if (inj_ptrace(PT_GETREGS, tracee(ctx), &regs, 0) == 0) {
        ctx->running = 0;
        return 0;
    }

    if (kill(ctx->target_pid, SIGSTOP) != 0) return -1;
    if (wait_for_stop(ctx->target_pid) != 0) return -1;

    ctx->thread_pid = ctx->target_pid;
    ctx->running = 0;
    return 0;
}

int sl_inject_read_at(sl_inject *ctx, intptr_t addr, void *buf, size_t len)
{
    if (!ctx || !ctx->attached) return -1;
    if (sl_inject_ensure_stopped(ctx) != 0) return -1;

    struct ptrace_io_desc io = {
        .piod_op = PIOD_READ_D,
        .piod_offs = (void *)addr,
        .piod_addr = buf,
        .piod_len = len,
    };
    if (inj_ptrace(PT_IO, tracee(ctx), &io, 0) != 0) return -1;
    return io.piod_len == len ? 0 : -1;
}

int sl_inject_write_at(sl_inject *ctx, intptr_t addr, const void *buf, size_t len)
{
    if (!ctx || !ctx->attached) return -1;
    if (sl_inject_ensure_stopped(ctx) != 0) return -1;

    struct ptrace_io_desc io = {
        .piod_op = PIOD_WRITE_D,
        .piod_offs = (void *)addr,
        .piod_addr = (void *)buf,
        .piod_len = len,
    };
    if (inj_ptrace(PT_IO, tracee(ctx), &io, 0) != 0) return -1;
    return io.piod_len == len ? 0 : -1;
}

void sl_inject_end(sl_inject *ctx)
{
    if (!ctx || !ctx->attached) return;
    if (ctx->running) sl_inject_ensure_stopped(ctx);
    if (inj_ptrace(PT_DETACH, tracee(ctx), NULL, 0) != 0) {
        kill(ctx->target_pid, SIGCONT);
    }
    ctx->attached = 0;
    ctx->running = 0;
    ctx->thread_pid = 0;
}

/* One PT_IO transfer. Only called while a credential window is open. */
static int io_xfer(int op, pid_t pid, intptr_t addr, void *buf, size_t len)
{
    struct ptrace_io_desc io = {
        .piod_op = op,
        .piod_offs = (void *)addr,
        .piod_addr = buf,
        .piod_len = len,
    };
    timing_mark(&g_cpu_ptrace);
    if (step_ptrace(PT_IO, pid, &io, 0) != 0) return -1;
    return io.piod_len == len ? 0 : -1;
}

/*
 * Wait up to timeout_ms for a stop. Returns 0 and sets *sig on stop,
 * 1 if the target is still running at the deadline, -1 on wait error.
 * delay_ms is slept once before the first poll (local addition), for a
 * call that is known to take about that long. The deadline counts from
 * entry, so a delay can shorten the polling but never push the deadline
 * out, and the stall kick that follows a timed-out wait stays on time.
 */
static int wait_stop_sig(pid_t pid, int timeout_ms, int *sig, int delay_ms)
{
    timing_mark(&g_cpu_wait);
    /* Poll finely at first: most calls (ReadAudio, or ReadVideo with a frame
     * ready) finish within microseconds, and a flat 5 ms sleep added up to
     * 5 ms to each of the several calls made per video frame. Calls that
     * block (ReadVideo waiting for the encoder) are still seen within 0.1 ms
     * for a frame time; after that, back off. */
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    if (delay_ms >= timeout_ms) delay_ms = timeout_ms - 1;
    if (delay_ms > 0) usleep((useconds_t)delay_ms * 1000);
    for (;;) {
        int status = 0;
        g_count_polls++;
        pid_t r = waitpid(pid, &status, WNOHANG | WUNTRACED);
        if (r == pid) {
            if ((status & 0x7f) != 0x7f) return -1;
            *sig = (status >> 8) & 0xff;
            return 0;
        }
        if (r < 0 && errno != EINTR) return -1;
        clock_gettime(CLOCK_MONOTONIC, &t);
        int64_t us = (int64_t)(t.tv_sec - t0.tv_sec) * 1000000 + (t.tv_nsec - t0.tv_nsec) / 1000;
        if (us >= (int64_t)timeout_ms * 1000) return 1;
#ifdef SL_AMBIENT
        /* Edge colors only: coarser poll while ReadVideo blocks (saves a full core). */
        usleep(us < 50000 ? 2000 : us < 200000 ? 8000 : 15000);
#else
        usleep(us < 20000 ? 100 : us < 100000 ? 1000 : 5000);
#endif
    }
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#define SL_CALL_TIMEOUT_MS 12000
#define SL_CALL_MAX_RESTARTS 4
#define SL_SIGTRAP 5
#define SL_SCRATCH_TRAP_OFF 0xf00
#define SL_CALL_STACK_RESERVE 0x208

/* How long, in milliseconds, the window of a call that is not expected to
 * block may stay open while the target runs it (local addition). */
#define SL_FAST_WINDOW_MS 50

/* How many pages on each side of a function's page are searched for an int3
 * in the target's code (local addition). */
#define SL_CODE_TRAP_PAGES 15

/* Page read while looking for an int3 in the target's code. Only the capture
 * thread calls find_code_trap(). */
static uint8_t g_code_page[0x1000];

/*
 * Find an int3 (0xCC) in the target's own code, near `fn` (local addition).
 *
 * A remote call ends with the target returning to an int3, which traps.
 * Upstream writes that int3 into the scratch window and makes the window
 * executable for the call. That takes two changes of the page's protection
 * and three transfers of the trap byte per call: after the credentials, the
 * most expensive part of a call (measured on the console: about 57 us for a
 * change of protection against 15 us for a ptrace request).
 *
 * A byte 0xCC in a page of the target's code traps just the same when the
 * target returns to it: the return jumps to that byte, and 0xCC is int3
 * wherever it lies in an instruction. Nothing is written to the code and no
 * protection is changed; the return address on the stack remains the only
 * write into the target.
 *
 * When no such byte can be used, the calls return to the scratch window
 * without a change of protection (call_remote below).
 *
 * The pages searched are those around the function that is about to be
 * called. That is library code, which does not change while the payload
 * runs. Every page is read, whether or not the kernel reports it as mapped
 * or executable, but a byte is only taken from a page the kernel reports
 * as mapped and not writable: the bytes of a writable page could change
 * under the call that ends on them. An int3 that is found is tried with a
 * call of the target's own function that cannot matter (ctx->probe_fn)
 * before the calls rely on it. Without such a function, only a page the
 * kernel reports as executable is used, without being tried.
 */
static int64_t call_remote(sl_inject *ctx, intptr_t fn, const uint64_t args[6], int save_fp,
                           int expect_ms, int may_block);

/* Read one page of the target into g_code_page. 0 if it was read whole. */
static int read_code_page(sl_inject *ctx, intptr_t a)
{
    struct ptrace_io_desc io = {
        .piod_op = PIOD_READ_D,
        .piod_offs = (void *)a,
        .piod_addr = g_code_page,
        .piod_len = sizeof(g_code_page),
    };
    return inj_ptrace(PT_IO, tracee(ctx), &io, 0) == 0 && io.piod_len == sizeof(g_code_page);
}

static void find_code_trap(sl_inject *ctx, intptr_t fn)
{
    ctx->code_trap_none = 1;
    ctx->code_trap_near = fn;
    intptr_t base = fn & ~(intptr_t)0xfff;
    for (int d = 0; d < SL_CODE_TRAP_PAGES; d++) {
        for (int dir = 0; dir < 2; dir++) {
            if (d == 0 && dir == 1) break;
            intptr_t a = base + (dir ? (intptr_t)d : -(intptr_t)d) * 0x1000;
            int prot = kernel_get_vmem_protection(ctx->target_pid, a, sizeof(g_code_page));
            ctx->code_pages++;
            if (a == base) ctx->code_page_prot = prot;
            int reported = prot >= 0;   /* mapped, as the kernel reports it */
            if (reported) {
                ctx->code_mapped++;
                if (prot & PROT_EXEC) ctx->code_exec++;
            }
            /* A page the target can write is never used, as its bytes could
             * change under the call that ends on them. Without a function to
             * try an int3 with, only a page the kernel reports as executable
             * is read. Every other page is read whether or not the kernel
             * reports it as mapped; the log shows how many were read. */
            if (reported && (prot & PROT_WRITE)) continue;
            if (!ctx->probe_fn && !(reported && (prot & PROT_EXEC))) continue;
            if (!read_code_page(ctx, a)) continue;
            ctx->code_read++;
            const uint8_t *hit = memchr(g_code_page, 0xcc, sizeof(g_code_page));
            if (!hit) continue;
            ctx->code_cc++;
            /* Only a page the kernel reports as mapped is used: of one it
             * does not report, it cannot say that the target cannot write
             * it. */
            if (!reported) continue;
            ctx->code_trap = a + (hit - g_code_page);
            ctx->code_trap_none = 0;
            if (!ctx->probe_fn) return;

            /* Try it with a call of the target's own function that cannot
             * matter. If the page cannot be run, the target stops at the int3
             * instead of on it and call_remote drops that int3 (the next page
             * is then tried). */
            ctx->code_tried++;
            const uint64_t no_args[6] = { 0 };
            int64_t rc = call_remote(ctx, ctx->probe_fn, no_args, 0, 0, 0);
            if (ctx->code_trap && rc != SL_CALL_ERROR) {
                ctx->code_trap_tested = 1;
                return;
            }
            int unusable = ctx->code_trap == 0;
            ctx->code_trap = 0;
            ctx->code_trap_none = 1;
            ctx->code_trap_tested = 0;
            /* Any other failure is not the page's: the calls use the scratch
             * window, as after a call that fails any other way. */
            if (!unusable) return;
        }
    }
}

/*
 * Remote call. The target returns to an int3 after running fn: one in its
 * own code where find_code_trap() found one, otherwise one at scratch+0xf00
 * in the scratch window. It points the target's return address at the int3,
 * runs fn, and waits for the stop. Afterwards restores the return slot,
 * registers, optional FP state and, where it was written, the trap byte.
 *
 * The ptrace requests run inside credential windows (see sl_cred): one for
 * the setup and one for the teardown.
 *
 * expect_ms > 0 tells the injector that the call takes about that long
 * (ReadVideo waiting for the next frame): the first poll for its result
 * is delayed by that much.
 *
 * Local modifications. The scratch window is not made executable for a call,
 * as upstream does: the window cannot be run, so the instruction fetch at
 * the return address faults, and that stop ends the call as the int3 would
 * (see scratch_trap_fault in inject.h). Nothing is changed in the page's
 * protection, which was the most expensive part of a call. The payload's
 * own credentials are read from the kernel once, not for every call. When
 * ctx asks for it (copy_src etc.), memory is copied out of the target in
 * the window of the teardown, which saves a window of its own. A call that
 * is not expected to block (may_block is 0) keeps the window of its setup
 * open until it has trapped, which saves closing it and opening it again; if
 * the call takes longer than SL_FAST_WINDOW_MS, the window is closed as for
 * any other.
 */
static int64_t call_remote(sl_inject *ctx, intptr_t fn, const uint64_t args[6], int save_fp,
                           int expect_ms, int may_block)
{
    if (!ctx || ctx->quarantined || !fn) return SL_CALL_ERROR;
    g_count_calls++;

    /* What to copy out after this call: the request is for one call. */
    intptr_t copy_src = ctx->copy_src;
    void *copy_dst = ctx->copy_dst;
    size_t copy_cap = ctx->copy_cap;
    ctx->copy_src = 0;
    ctx->copy_dst = NULL;
    ctx->copy_cap = 0;
    ctx->copy_len = 0;

    /* The CPU time of this call's parts is counted on one call in
     * SL_INJECT_TIMING_EVERY. */
    int timing = (g_count_calls % SL_INJECT_TIMING_EVERY) == 1;
    int64_t result = SL_CALL_ERROR;
    if (timing) {
        g_timing = 1;
        g_timing_at = sl_cpu_thread_ns();
        g_timing_bucket = &g_cpu_other;
    }

    ctx->stage = "ensure-stopped";
    if (sl_inject_ensure_stopped(ctx) != 0) goto done;

    pid_t pid = ctx->target_pid;
    pid_t tid = tracee(ctx);
    /* Where the call returns to: an int3 in the target's code if one was
     * found (find_code_trap, looked for once), else scratch+0xf00 in the
     * scratch window. Upstream makes the window executable for the call;
     * the window is left as it is here (local addition): it cannot be run,
     * so the instruction fetch there faults, and that stop ends the call
     * as the int3 would. The first call through the window writes the int3
     * all the same, in case the window can be run; if that call ends by a
     * fault at the byte, none is written again. */
    if (!ctx->code_trap && !ctx->code_trap_none) find_code_trap(ctx, fn);
    int in_code = ctx->code_trap != 0;
    intptr_t trap = in_code ? ctx->code_trap : ctx->scratch + SL_SCRATCH_TRAP_OFF;
    int write_trap = !in_code && !ctx->scratch_trap_fault;

    sl_cred cred;
    if (cred_load(&cred) != 0) goto done;

    struct reg saved;
    struct fpreg saved_fp;
    uint64_t old_word = 0;
    uint8_t old_trap_byte = 0;
    uint8_t int3 = 0xcc;
    uint64_t ret_addr = (uint64_t)trap;
    intptr_t call_sp = 0;
    int ok = 0;
    /* What has been changed in the target so far and must be put back. */
    int regs_saved = 0, fp_saved = 0, trap_written = 0, stack_written = 0;
    /* Whether every setup step so far succeeded. */
    int setup;

    /* Setup window: the target is stopped. */
    ctx->stage = "raise-creds";
    if (cred_raise(&cred) != 0) goto done;

    ctx->stage = "get-regs";
    regs_saved = step_ptrace(PT_GETREGS, tid, &saved, 0) == 0;
    setup = regs_saved;

    fp_saved = 0;
    if (regs_saved && save_fp) {
        ctx->stage = "get-fpregs";
        fp_saved = step_ptrace(PT_GETFPREGS, tid, &saved_fp, 0) == 0;
        setup = fp_saved;
    }

    if (setup) {
        call_sp = (intptr_t)((saved.r_rsp & ~0xfULL) - SL_CALL_STACK_RESERVE);
        ctx->stage = "read-stack";
        setup = io_xfer(PIOD_READ_D, pid, call_sp, &old_word, sizeof(old_word)) == 0;
    }

    if (setup && write_trap) {
        ctx->stage = "write-trap";
        setup = io_xfer(PIOD_READ_D, pid, trap, &old_trap_byte, 1) == 0;
    }
    if (setup && write_trap) {
        trap_written = 1;
        setup = io_xfer(PIOD_WRITE_D, pid, trap, &int3, 1) == 0;
    }
    if (setup) {
        stack_written = 1;
        setup = io_xfer(PIOD_WRITE_D, pid, call_sp, &ret_addr, sizeof(ret_addr)) == 0;
    }

    if (setup) {
        struct reg call = saved;
        call.r_rip = (int64_t)fn;
        call.r_rsp = (int64_t)call_sp;
        call.r_rdi = (int64_t)args[0];
        call.r_rsi = (int64_t)args[1];
        call.r_rdx = (int64_t)args[2];
        call.r_rcx = (int64_t)args[3];
        call.r_r8  = (int64_t)args[4];
        call.r_r9  = (int64_t)args[5];
        call.r_rax = 0;

        ctx->stage = "set-regs";
        setup = step_ptrace(PT_SETREGS, tid, &call, 0) == 0;
    }
    if (setup) {
        ctx->stage = "continue";
        setup = step_ptrace(PT_CONTINUE, pid, (void *)1, 0) == 0;
        ctx->running = setup;
    }

    /* Close the setup window: the target is now running the call, or never left the stopped state.
     * Except for a call that is not expected to block: its window stays open
     * until the call has trapped (see above). */
    int fast = setup && !may_block;
    int window_open = fast;
    if (!fast) cred_restore(&cred);

    ctx->stage = "wait-trap";
    int64_t deadline = now_ms() + SL_CALL_TIMEOUT_MS;
    int kicked = 0;
    int restarts = 0;
    struct reg cur;
    /* The expected duration is slept once, before the very first poll. */
    int first_wait_ms = expect_ms > 0 ? expect_ms : 0;
    /* The target stopped at the int3 in its own code, which it cannot run. */
    int stopped_at_trap = 0;

    /* No window while the target runs: each pass opens one only once it has
     * stopped, to read the registers and either collect the result or
     * forward a signal. On the trap the window stays open for the restore
     * steps below. */
    while (setup && !ok && now_ms() < deadline) {
        int sig = 0;
        int remaining = (int)(deadline - now_ms());
        if (remaining > 250) remaining = 250;
        if (fast && remaining > SL_FAST_WINDOW_MS) remaining = SL_FAST_WINDOW_MS;

        int w = wait_stop_sig(pid, remaining, &sig, first_wait_ms);
        first_wait_ms = 0;
        if (w < 0) break;
        if (w > 0) {
            /* A call that was not expected to block is still running: close
             * its window now, as for any other. */
            if (fast) {
                cred_restore(&cred);
                fast = 0;
                window_open = 0;
                continue;
            }
            if (!kicked) {
                timing_mark(&g_cpu_wait);
                kill(pid, SIGCONT);
                kicked = 1;
                ctx->stall_count++;
            }
            continue;
        }

        if (!window_open) {
            ctx->stage = "raise-creds";
            if (cred_raise(&cred) != 0) break;
            window_open = 1;
        }
        ctx->running = 0;
        int regs_read = step_ptrace(PT_GETREGS, tid, &cur, 0) == 0;
        if (regs_read && sig == SL_SIGTRAP && cur.r_rip == (int64_t)trap + 1) {
            result = cur.r_rax;
            ok = 1;
            break;
        }

        /* The target stopped at the return address itself, on trying to run
         * an instruction from there: nothing has run. (local addition) */
        if (regs_read && cur.r_rip == (int64_t)trap) {
            if (in_code) {
                /* The int3 in its own code: that page cannot be executed.
                 * The call is dropped and the target resumes where it was,
                 * without the signal. From now on the calls use the scratch
                 * window. */
                ctx->stage = "code-trap-fault";
                ctx->code_trap_tested = -1;
                ctx->code_trap = 0;
                ctx->code_trap_none = 1;
                stopped_at_trap = 1;
                break;
            }
            /* The int3 in the scratch window: the window cannot be run, as
             * the first call through it shows. The call has returned, and
             * no byte needs to be written for the calls after it. */
            result = cur.r_rax;
            ok = 1;
            ctx->scratch_trap_fault = 1;
            break;
        }

        /* Forward every signal except SIGSTOP (17) and SIGCONT (19), which
         * the kernel delivered to interrupt the trampoline rather than to
         * the target. */
        int resumed = 0;
        if (regs_read && restarts < SL_CALL_MAX_RESTARTS) {
            int pass = (sig == SIGSTOP || sig == SIGCONT) ? 0 : sig;
            restarts++;
            ctx->stage = "continue";
            resumed = step_ptrace(PT_CONTINUE, pid, (void *)1, pass) == 0;
        }
        ctx->running = resumed;
        if (!fast) {
            cred_restore(&cred);
            window_open = 0;
        }
        if (!resumed) break;
    }

    /* The call was started but never trapped: force the target to stop. (After
     * a failed setup step it never left the stopped state, and a stop at the
     * int3 in its own code left it stopped.) */
    if (setup && !ok && !stopped_at_trap) {
        ctx->stage = "timeout-stop";
        timing_mark(&g_cpu_wait);
        kill(pid, SIGSTOP);
        int sig = 0;
        if (wait_stop_sig(pid, 2000, &sig, 0) == 0) ctx->running = 0;
    }

    /* Restore window: the target is stopped. After a successful call the
     * window opened to read the result is still open. */
    int window_ok = window_open;
    if (!window_ok) {
        ctx->stage = "raise-creds";
        window_ok = cred_raise(&cred) == 0;
    }
    int regs_ok = 1;
    int fp_ok = 1;

    if (window_ok) {
        /* Copy out what the call produced, while the window is open. A copy
         * that fails makes the call fail, as the target is not at fault. */
        if (ok && copy_src && result > 0 && (uint64_t)result <= copy_cap) {
            ctx->stage = "copy-out";
            size_t len = (size_t)result;
            if (io_xfer(PIOD_READ_D, pid, copy_src, copy_dst, len) == 0) ctx->copy_len = len;
            else result = SL_CALL_ERROR;
        }

        ctx->stage = "restore-trap";
        if (trap_written) io_xfer(PIOD_WRITE_D, pid, trap, &old_trap_byte, 1);

        ctx->stage = "restore-stack";
        if (stack_written) io_xfer(PIOD_WRITE_D, pid, call_sp, &old_word, sizeof(old_word));

        ctx->stage = "restore-regs";
        if (regs_saved) regs_ok = step_ptrace(PT_SETREGS, tid, &saved, 0) == 0;
        if (fp_saved) fp_ok = step_ptrace(PT_SETFPREGS, tid, &saved_fp, 0) == 0;
        window_ok = cred_restore(&cred);
    }

    ctx->stage = "complete";
    if (!window_ok || !regs_ok || !fp_ok) result = SL_CALL_ERROR;
    else if (!ok) result = SL_CALL_ERROR;

done:
    if (timing) {
        timing_mark(&g_cpu_other);
        g_timing = 0;
    }
    return result;
}

int64_t inj_call_wait(sl_inject *ctx, intptr_t fn, const uint64_t args[6], int save_fp, int expect_ms)
{
    return call_remote(ctx, fn, args, save_fp, expect_ms, 1);
}

int64_t inj_call_fast(sl_inject *ctx, intptr_t fn, const uint64_t args[6], int save_fp)
{
    return call_remote(ctx, fn, args, save_fp, 0, 0);
}

int64_t sl_inject_call_fast(sl_inject *ctx, intptr_t fn, const uint64_t args[6])
{
    if (!ctx || ctx->quarantined) return SL_CALL_ERROR;
    return inj_call_fast(ctx, fn, args, 0);
}

#endif /* SL_PS5 */
