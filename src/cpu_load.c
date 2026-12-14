#include "cpu_load.h"

#include <stddef.h>
#include <sys/resource.h>
#include <sys/time.h>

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
}

float wa_cpu_load_percent(void)
{
    float p = g_cpu.display;
    if (p > 100.f)
        p = 100.f;
    return p;
}