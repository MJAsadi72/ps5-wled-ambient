#ifndef WA_CPU_LOAD_H
#define WA_CPU_LOAD_H

/* CPU time of this process only (getrusage RUSAGE_SELF), not system-wide. */

/* Call about once per second from the main loop for a stable reading. */
void wa_cpu_load_tick(void);

/* Last value from wa_cpu_load_tick (0–100%+, capped at 100 for UI). */
float wa_cpu_load_percent(void);

#endif