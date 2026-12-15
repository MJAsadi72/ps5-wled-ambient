/* Host test for the search for a thread's tick counters in src/cpu_load.c.
 * Only the console build uses it, and there it reads kernel memory, so the
 * search itself is tested here on made-up structures. */
#define _GNU_SOURCE
#include "../src/cpu_load.c"

#include <stdio.h>
#include <string.h>

/* Not used by this test. */
void wa_log(const char *fmt, ...)
{
    (void)fmt;
}

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("cpu_load: fail at line %d: %s\n", __LINE__, #cond); \
        failures++; \
    } \
} while (0)

/* Three copies of the start of a thread's structure: at the start, after a
 * period in user mode, after as long in system calls. */
enum { WORDS = 256 };
static uint32_t start[WORDS], after_user[WORDS], after_kernel[WORDS];

/* Where the console SDK's header has the system ticks (offset in bytes); the
 * interrupt ticks and the user ticks follow. */
enum { TD_STI = 580, TD_ITI = 584, TD_UTI = 588, TD_PTI = 576, TD_RUNTIME = 568 };

#define W(off) ((off) / 4)

static void reset(void)
{
    memset(start, 0, sizeof(start));
    memcpy(after_user, start, sizeof(start));
    memcpy(after_kernel, start, sizeof(start));
}

/* What the counters at `sti` counted in the period in user mode and in the
 * period in system calls. */
static void run(int sti, uint32_t user, uint32_t system, uint32_t user_in_kernel, uint32_t system_after)
{
    after_user[W(sti + 8)] += user;
    after_user[W(sti)] += system;
    after_kernel[W(sti + 8)] += user + user_in_kernel;
    after_kernel[W(sti)] += system + system_after;
}

/* What else changes in the structure while a thread runs: its running time
 * (64 bit), the profiling ticks in both periods, and unrelated words. */
static void noise(void)
{
    after_user[W(TD_PTI)] += 7;
    after_kernel[W(TD_PTI)] += 13;
    after_user[W(TD_RUNTIME)] += 60000000u;
    after_kernel[W(TD_RUNTIME)] += 60000000u;
    after_user[W(10)] ^= 0x10;
    after_user[W(200)] += 100000;
}

static int search(void)
{
    return find_tick_counters(start, after_user, after_kernel, sizeof(start), 7);
}

int main(void)
{
    /* The layout of the SDK header: seven user ticks, then one more and six
     * in system calls. */
    reset();
    run(TD_STI, 7, 0, 1, 6);
    noise();
    CHECK(search() == TD_STI);

    /* Out of the part of the structure that is searched: not found. */
    CHECK(find_tick_counters(start, after_user, after_kernel, 512, 7) == -1);

    /* After a firmware moved the counters. */
    reset();
    run(TD_STI + 0x40, 7, 1, 1, 6);
    noise();
    CHECK(search() == TD_STI + 0x40);

    /* Two places look like counters: the one that counted more wins. */
    reset();
    run(TD_STI, 7, 0, 1, 6);
    run(900, 2, 0, 0, 2);
    CHECK(search() == TD_STI);

    /* Fewer ticks than expected, as after a short period of work. */
    reset();
    run(TD_STI, 2, 0, 0, 2);
    CHECK(search() == TD_STI);

    /* Nothing counted: not found. */
    CHECK(find_tick_counters(start, start, start, sizeof(start), 7) == -1);

    /* A word that grew in both periods, with a word before it that grew in
     * the second only: not the user ticks, which barely grow in the kernel. */
    reset();
    run(TD_STI, 7, 0, 7, 6);
    CHECK(search() == -1);

    /* The system ticks grew in the first period too: not a clean split. */
    reset();
    run(TD_STI, 7, 4, 1, 6);
    CHECK(search() == -1);

    /* The system ticks did not grow in the second period: not found. */
    reset();
    run(TD_STI, 7, 0, 1, 0);
    CHECK(search() == -1);

    if (failures == 0)
        printf("cpu_load ok (tick counters found at their offset and moved; other growing words not mistaken for them)\n");
    return failures ? 1 : 0;
}
