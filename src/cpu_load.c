/* clockid_t, for the CPU clock of a thread, on the host build. */
#define _GNU_SOURCE
#include "cpu_load.h"

#include "log.h"

#include <errno.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <time.h>

static struct {
    int valid;
    struct timeval wall;
    struct rusage ru;
    float display;
} g_cpu;

static double tv_delta_us(const struct timeval *a, const struct timeval *b)
{
    return (double)(a->tv_sec - b->tv_sec) * 1000000.0 + (double)(a->tv_usec - b->tv_usec);
}

void wa_cpu_load_tick(void)
{
    struct timeval wall;
    struct rusage ru;

    gettimeofday(&wall, NULL);
    if (getrusage(RUSAGE_SELF, &ru) != 0)
        return;

    if (!g_cpu.valid) {
        g_cpu.wall = wall;
        g_cpu.ru = ru;
        g_cpu.valid = 1;
        g_cpu.display = 0.f;
        return;
    }

    double wall_us = tv_delta_us(&wall, &g_cpu.wall);
    if (wall_us < 200000.0)
        return;

    double cpu_us = tv_delta_us(&ru.ru_utime, &g_cpu.ru.ru_utime) +
                    tv_delta_us(&ru.ru_stime, &g_cpu.ru.ru_stime);
    float pct = (float)(cpu_us / wall_us * 100.0);
    if (pct < 0.f)
        pct = 0.f;

    /* ~1 Hz sample of last second's duty cycle (no EMA — avoids a false "creep" in the UI). */
    g_cpu.display = pct;

    g_cpu.wall = wall;
    g_cpu.ru = ru;

    /* The main thread's share of it, for the breakdown in the log. */
    (void)wa_cpu_self_ns(WA_CPU_THREAD_MAIN);
}

float wa_cpu_load_percent(void)
{
    float p = g_cpu.display;
    if (p > 100.f)
        p = 100.f;
    return p;
}

/* ---- which thread and which step of the work used that CPU time ---- */

/* Whether CLK_RUSAGE only gives a new reading after a reading of the whole
 * process. Decided when the clock is found. */
static int g_refresh_first;

/* How the CPU time of a thread is read. */
enum {
    CLK_NONE = 0,
    CLK_RUSAGE,  /* getrusage(RUSAGE_THREAD): the thread's own user and system time */
    CLK_CLOCK,   /* clock_gettime() on the CPU clock of the thread */
    CLK_TICKS    /* the tick counters of the thread, read from the kernel */
};

static int g_clock_kind;

/* Why the last clock tried did not work. */
static char g_clock_problem[256];

typedef struct {
    int      valid;   /* registered, and its CPU time can be read */
    clockid_t clock;   /* CLK_CLOCK */
#ifdef WA_PS5
    long     tid;
    intptr_t td;      /* CLK_TICKS: the thread's structure in the kernel */
#endif
    /* Read by the thread itself and kept for the other threads. */
    _Atomic uint64_t ns;      /* CPU time since it registered */
    _Atomic uint64_t sys_ns;  /* the system part of it, when the clock tells them apart */
} thread_clock;

static thread_clock g_thread[WA_CPU_THREAD_COUNT];

/* Set once a thread has looked for a clock. */
static int g_searched;

static _Atomic uint64_t g_stage[WA_CPU_STAGES];

static void note_problem(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_clock_problem, sizeof(g_clock_problem), fmt, args);
    va_end(args);
}

#ifdef WA_PS5
#include <sys/param.h>
#include <sys/proc.h>       /* struct thread: where a thread's tick counters are */
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <sys/thr.h>
#include <unistd.h>

#include <ps5/kernel.h>

/* CLK_TICKS: offset of td_sticks in the thread's structure; td_iticks and
 * td_uticks follow. */
static size_t g_off_sticks = offsetof(struct thread, td_sticks);

/* The part of the thread's structure that is searched for the tick counters.
 * It stays within the thread's own memory in the kernel, whatever the size
 * of the structure: a thread's structure is larger than this. */
#define TD_SCAN_BYTES 1024

/* Ticks per second of the kernel's statistics clock, which is what the tick
 * counters count; 0 when the kernel does not say. */
static long stat_hz(void)
{
    static long hz = -1;
    if (hz < 0) {
        struct clockinfo ci;
        size_t len = sizeof(ci);
        memset(&ci, 0, sizeof(ci));
        hz = 0;
        if (sysctlbyname("kern.clockrate", &ci, &len, NULL, 0) == 0)
            hz = ci.stathz ? ci.stathz : ci.hz;
    }
    return hz;
}

/* Nanoseconds per tick; 127 per second is the usual rate. */
static uint64_t stat_tick_ns(void)
{
    long hz = stat_hz();
    return 1000000000ull / (uint64_t)(hz > 0 ? hz : 127);
}
#else
#include <pthread.h>
#endif

static uint64_t tv_ns(const struct timeval *tv)
{
    return (uint64_t)tv->tv_sec * 1000000000ull + (uint64_t)tv->tv_usec * 1000ull;
}

/* CPU time of the calling thread, read the way `kind` says: in *ns, and its
 * system part in *sys_ns (0 when the clock does not tell them apart).
 * Returns -1 when it cannot be read. */
static int read_own(int kind, const thread_clock *t, uint64_t *ns, uint64_t *sys_ns)
{
    struct timespec ts;

    switch (kind) {
#ifdef WA_PS5
    case CLK_RUSAGE: {
        struct rusage ru;
        if (g_refresh_first && getrusage(RUSAGE_SELF, &ru) != 0)
            return -1;
        if (getrusage(RUSAGE_THREAD, &ru) != 0)
            return -1;
        *ns = tv_ns(&ru.ru_utime) + tv_ns(&ru.ru_stime);
        *sys_ns = tv_ns(&ru.ru_stime);
        return 0;
    }

    case CLK_TICKS: {
        /* td_sticks, td_iticks and td_uticks are next to each other. Time in
         * interrupt mode is not part of the process's CPU time either. */
        uint32_t ticks[3];
        if (t->td <= 0 || kernel_copyout(t->td + (intptr_t)g_off_sticks, ticks, sizeof(ticks)) != 0)
            return -1;
        uint64_t tick = stat_tick_ns();
        *ns = ((uint64_t)ticks[0] + (uint64_t)ticks[2]) * tick;
        *sys_ns = (uint64_t)ticks[0] * tick;
        return 0;
    }
#endif
    case CLK_CLOCK:
        if (clock_gettime(t->clock, &ts) != 0)
            return -1;
        *ns = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        *sys_ns = 0;
        return 0;

    default:
        return -1;
    }
}

/* Spends about BURN_MS of CPU time in the calling thread. Several ticks
 * of the statistics clock, which is about 8 ms per tick. */
#define BURN_MS 60

static int time_reached(const struct timespec *until)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec > until->tv_sec || (now.tv_sec == until->tv_sec && now.tv_nsec >= until->tv_nsec);
}

static struct timespec in_burn_time(void)
{
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_nsec += (long)BURN_MS * 1000000L;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_nsec -= 1000000000L;
        until.tv_sec++;
    }
    return until;
}

/* Spends about BURN_MS of CPU time in the calling thread, in user mode. */
static void burn_user(void)
{
    struct timespec until = in_burn_time();
    volatile uint64_t x = 0;
    while (!time_reached(&until)) {
        for (int i = 0; i < 100000; i++)
            x += (uint64_t)i;
    }
}

#ifdef WA_PS5
/* Spends about BURN_MS of CPU time in the calling thread, nearly all of it in
 * the kernel: a system call every few instructions. */
static void burn_kernel(void)
{
    struct timespec until = in_burn_time();
    struct rusage ru;
    volatile uint64_t x = 0;
    while (!time_reached(&until)) {
        for (int i = 0; i < 100; i++)
            x += (uint64_t)getrusage(RUSAGE_SELF, &ru);
    }
}
#endif

/* Three copies of the start of a thread's structure in the kernel: at the
 * start, after the thread ran `growth` statistics ticks (give or take) in
 * user mode, and after it ran as long in the kernel, in system calls. Its
 * tick counters are three 32-bit words in a row: system, interrupt and user
 * ticks. The user ticks must have grown in the first period and barely in the
 * second, the system ticks the other way round. Returns the offset of the
 * system ticks, or -1 when no such words were found. */
static inline int find_tick_counters(const uint32_t *start, const uint32_t *after_user,
                                      const uint32_t *after_kernel, size_t bytes, uint32_t growth)
{
    uint32_t lo = growth / 3 > 1 ? growth / 3 : 1;
    uint32_t hi = growth * 3 + 2;
    int best = -1;
    uint32_t best_growth = 0;

    for (size_t o = 0; o + 2 < bytes / 4; o++) {
        uint32_t user = after_user[o + 2] - start[o + 2];
        uint32_t user_in_kernel = after_kernel[o + 2] - after_user[o + 2];
        uint32_t system_before = after_user[o] - start[o];
        uint32_t system = after_kernel[o] - after_user[o];
        if (user < lo || user > hi || user_in_kernel > 3)
            continue;
        if (system_before > 1 || system < lo || system > hi)
            continue;
        if (user > best_growth) {
            best = (int)(o * 4);
            best_growth = user;
        }
    }
    return best;
}

#ifdef WA_PS5
/* CLK_TICKS: where the tick counters are in the thread's structure. The
 * offsets of the SDK header, unless they do not count while the thread runs;
 * then the words that grew are looked for. */
static int find_tick_offsets(const thread_clock *t)
{
    uint32_t start[TD_SCAN_BYTES / 4], after_user[TD_SCAN_BYTES / 4], after_kernel[TD_SCAN_BYTES / 4];

    if (kernel_copyout(t->td, start, sizeof(start)) != 0) {
        note_problem("copying the thread's structure at 0x%lx out of the kernel failed (errno %d)",
                     (unsigned long)t->td, errno);
        return -1;
    }
    burn_user();
    if (kernel_copyout(t->td, after_user, sizeof(after_user)) != 0) {
        note_problem("copying the thread's structure at 0x%lx out of the kernel failed (errno %d)",
                     (unsigned long)t->td, errno);
        return -1;
    }
    burn_kernel();
    if (kernel_copyout(t->td, after_kernel, sizeof(after_kernel)) != 0) {
        note_problem("copying the thread's structure at 0x%lx out of the kernel failed (errno %d)",
                     (unsigned long)t->td, errno);
        return -1;
    }

    long hz = stat_hz();
    int off = find_tick_counters(start, after_user, after_kernel, sizeof(start),
                                 (uint32_t)(BURN_MS * (hz > 0 ? hz : 127) / 1000));
    if (off >= 0) {
        g_off_sticks = (size_t)off;
        return 0;
    }

    /* Say what grew while the thread ran in user mode, up to eight words. */
    char list[160];
    size_t len = 0;
    int changed = 0;
    list[0] = '\0';
    for (size_t i = 0; i < TD_SCAN_BYTES / 4 && changed < 8; i++) {
        if (start[i] == after_user[i])
            continue;
        int n = snprintf(list + len, sizeof(list) - len, "%s+0x%zx %x>%x", changed ? ", " : "",
                         i * 4, start[i], after_user[i]);
        if (n < 0 || (size_t)n >= sizeof(list) - len)
            break;
        len += (size_t)n;
        changed++;
    }
    note_problem("none of the first words of its structure at 0x%lx counted %d ms of user-mode work (%s)",
                 (unsigned long)t->td, BURN_MS, changed ? list : "none of them changed");
    return -1;
}

/* Makes the CPU time of the calling thread readable the way `kind` says. */
static int prepare(thread_clock *t, int kind)
{
    if (thr_self(&t->tid) != 0 || t->tid <= 0) {
        note_problem("thr_self failed (errno %d)", errno);
        return -1;
    }
    if (kind == CLK_RUSAGE)
        return 0;
    if (kind == CLK_CLOCK) {
        /* clock_getcpuclockid2(2) names the CPU clock of a thread. */
        int e1 = 0;
        if (syscall(SYS_clock_getcpuclockid2, (id_t)t->tid, CLOCK_THREAD_CPUTIME_ID, &t->clock) != 0) {
            /* Without that call the id is built as on Linux: the thread's id,
             * complemented and shifted, then the kind of clock. */
            e1 = errno;
            t->clock = (~(clockid_t)t->tid << 3) | (clockid_t)CPUCLOCK_WHICH_TID;
        }
        struct timespec ts;
        if (clock_gettime(t->clock, &ts) != 0) {
            note_problem("no CPU clock for the thread: clock_getcpuclockid2 %s, "
                         "clock_gettime on id 0x%lx failed (errno %d)",
                         e1 ? "is refused" : "gave a clock id", e1, (unsigned long)t->clock, errno);
            return -1;
        }
        return 0;
    }
    /* CLK_TICKS */
    errno = 0;
    t->td = kernel_get_proc_thread(getpid(), (pid_t)t->tid);
    if (t->td <= 0) {
        note_problem("the kernel does not list thread %ld of this process (errno %d)", t->tid, errno);
        return -1;
    }
    return 0;
}
#else
static int prepare(thread_clock *t, int kind)
{
    (void)kind;
    if (pthread_getcpuclockid(pthread_self(), &t->clock) != 0) {
        note_problem("pthread_getcpuclockid failed");
        return -1;
    }
    return 0;
}
#endif

/* Non-zero when the clock `kind` counts the CPU time of the calling thread. */
static int try_clock(thread_clock *t, int kind)
{
    uint64_t before, after, sys;

    if (prepare(t, kind) != 0)
        return 0;
#ifdef WA_PS5
    if (kind == CLK_TICKS && find_tick_offsets(t) != 0)
        return 0;
#endif
    if (read_own(kind, t, &before, &sys) != 0)
        return 0;
    burn_user();
    if (read_own(kind, t, &after, &sys) != 0)
        return 0;
    if (after > before && after - before >= (uint64_t)BURN_MS * 1000000ull / 4)
        return 1;
    note_problem("its reading grew by %llu us during %d ms of work",
                 after > before ? (unsigned long long)((after - before) / 1000) : 0, BURN_MS);
    return 0;
}

/* The first thread to ask: finds a clock that counts its CPU time, and says
 * in the log which one, or why each cannot be used. */
static void find_clock(thread_clock *t)
{
    static const char *const name[] = {
        "", "getrusage(RUSAGE_THREAD)", "the thread's CPU clock", "the thread's tick counters in the kernel",
    };
    int kind = CLK_NONE;

#ifdef WA_PS5
    long hz = stat_hz();
    wa_log("cpu: looking for a way to read the CPU time of one thread (statistics clock: %ld Hz%s)",
           hz > 0 ? hz : 127, hz > 0 ? "" : ", assumed)");
    for (kind = CLK_RUSAGE; kind <= CLK_TICKS; kind++) {
        int ok = try_clock(t, kind);
        if (kind == CLK_RUSAGE && !ok) {
            /* A thread's figures may only be brought up to date when someone
             * asks for the whole process. */
            g_refresh_first = 1;
            ok = try_clock(t, kind);
            if (!ok)
                g_refresh_first = 0;
        }
        if (ok)
            break;
        wa_log("cpu: %s does not work: %s", name[kind],
               g_clock_problem[0] ? g_clock_problem : "its reading did not change during the check");
        g_clock_problem[0] = '\0';
    }
#else
    kind = CLK_CLOCK;
    if (!try_clock(t, kind))
        kind = CLK_NONE;
#endif
    g_clock_kind = kind;

    if (kind != CLK_NONE) {
        wa_log("cpu time per thread is read from %s%s", name[kind],
               kind == CLK_RUSAGE && g_refresh_first ? ", after a reading of the whole process" : "");
    } else {
        wa_log("cpu time per thread cannot be read: %s",
               g_clock_problem[0] ? g_clock_problem : "no clock counted the thread's CPU time");
    }
}

int wa_cpu_thread_attach(unsigned thread)
{
    if (thread >= WA_CPU_THREAD_COUNT)
        return -1;
    thread_clock *t = &g_thread[thread];
    t->valid = 0;

    if (g_clock_kind == CLK_NONE) {
        /* The other threads are started after the main thread has made the
         * first call, so only one of them looks for a clock. */
        if (g_searched)
            return -1;
        g_searched = 1;
        find_clock(t);
    } else if (prepare(t, g_clock_kind) != 0) {
        return -1;
    }
    if (g_clock_kind == CLK_NONE)
        return -1;
    /* find_clock() left `t` ready for the clock it found. */
    t->valid = 1;
    (void)wa_cpu_self_ns(thread);
    return 0;
}

uint64_t wa_cpu_self_ns(unsigned thread)
{
    uint64_t ns, sys;

    if (thread >= WA_CPU_THREAD_COUNT)
        return 0;
    thread_clock *t = &g_thread[thread];
    if (!t->valid)
        return 0;
    /* When it cannot be read now, the last reading stands, so that a step
     * measured around it comes out as nothing rather than as a huge jump. */
    if (read_own(g_clock_kind, t, &ns, &sys) != 0)
        return atomic_load_explicit(&t->ns, memory_order_relaxed);
    atomic_store_explicit(&t->ns, ns, memory_order_relaxed);
    atomic_store_explicit(&t->sys_ns, sys, memory_order_relaxed);
    return ns;
}

uint64_t wa_cpu_thread_ns(unsigned thread)
{
    if (thread >= WA_CPU_THREAD_COUNT)
        return 0;
    return atomic_load_explicit(&g_thread[thread].ns, memory_order_relaxed);
}

uint64_t wa_cpu_thread_sys_ns(unsigned thread)
{
    if (thread >= WA_CPU_THREAD_COUNT)
        return 0;
    return atomic_load_explicit(&g_thread[thread].sys_ns, memory_order_relaxed);
}

int wa_cpu_split_known(void)
{
    return g_clock_kind == CLK_RUSAGE || g_clock_kind == CLK_TICKS;
}

void wa_cpu_stage_add(unsigned stage, uint64_t ns)
{
    if (stage < WA_CPU_STAGES)
        g_stage[stage] += ns;
}

uint64_t wa_cpu_stage_ns(unsigned stage)
{
    return stage < WA_CPU_STAGES ? g_stage[stage] : 0;
}

uint64_t wa_cpu_process_ns(void)
{
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0)
        return 0;
    return tv_ns(&ru.ru_utime) + tv_ns(&ru.ru_stime);
}

int wa_cpu_threads_measured(void)
{
    return g_clock_kind != CLK_NONE;
}

const char *wa_cpu_clock_problem(void)
{
    return g_clock_problem[0] ? g_clock_problem : "no clock counted the thread's CPU time";
}
