#ifndef WA_CPU_LOAD_H
#define WA_CPU_LOAD_H

#include <stdint.h>

/* CPU time of this process only (getrusage RUSAGE_SELF), not system-wide. */

/* Call about once per second from the main loop for a stable reading. Also
 * reads the main thread's own CPU time (wa_cpu_self_ns). */
void wa_cpu_load_tick(void);

/* Last value from wa_cpu_load_tick (0–100%+, capped at 100 for UI). */
float wa_cpu_load_percent(void);

/* ---- which thread and which step of the work used that CPU time ---- */

/* Threads that measure their own CPU time. */
enum {
    WA_CPU_THREAD_MAIN = 0,
    WA_CPU_THREAD_CAPTURE,
    WA_CPU_THREAD_DECODER,
    WA_CPU_THREAD_WEBUI,
    WA_CPU_THREAD_COUNT
};

/* Steps counted with wa_cpu_stage_add(). The first SL_CPU_CAP_STAGES belong
 * to the capture thread (third_party/glint/glint.h), the rest to the decoder. */
#define WA_CPU_STAGES 8

/* Registers the calling thread under `thread` and looks for a clock that
 * counts its CPU time. Returns 0 when wa_cpu_self_ns(thread) can measure it.
 * The first call spends up to a few hundred ms of CPU time trying clocks; the
 * threads are started after the main thread has made it. */
int wa_cpu_thread_attach(unsigned thread);

/* CPU time of the calling thread, registered under `thread`, in nanoseconds,
 * since it registered. The reading is kept for wa_cpu_thread_ns(). 0 when the
 * thread's CPU time cannot be measured. */
uint64_t wa_cpu_self_ns(unsigned thread);

/* CPU time of the thread registered under `thread` as it last read it itself
 * with wa_cpu_self_ns(). 0 when it cannot be measured or was never read. */
uint64_t wa_cpu_thread_ns(unsigned thread);

/* The system (kernel) part of wa_cpu_thread_ns(thread). Only meaningful when
 * wa_cpu_split_known() is non-zero. */
uint64_t wa_cpu_thread_sys_ns(unsigned thread);

/* Non-zero when the clock tells user and system time apart. */
int wa_cpu_split_known(void);

/* Adds CPU time (ns) that the calling thread spent in one step of its work. */
void wa_cpu_stage_add(unsigned stage, uint64_t ns);

/* CPU time added to a step so far. */
uint64_t wa_cpu_stage_ns(unsigned stage);

/* CPU time (user and system) of the whole process, in nanoseconds. */
uint64_t wa_cpu_process_ns(void);

/* Non-zero when the threads' CPU time can be measured. */
int wa_cpu_threads_measured(void);

/* Why not, when wa_cpu_threads_measured() is 0; NULL otherwise. */
const char *wa_cpu_clock_problem(void);

#endif
