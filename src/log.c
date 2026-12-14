#include "log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static FILE *g_log;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

#ifdef WA_PS5
typedef struct notify_request {
    char reserved[45];
    char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int device, notify_request_t *request, size_t size, int blocking);
#endif

void wa_log_open(const char *path)
{
    pthread_mutex_lock(&g_log_lock);
    if (g_log) fclose(g_log);
    g_log = fopen(path, "w");
    pthread_mutex_unlock(&g_log_lock);
}

void wa_log_close(void)
{
    pthread_mutex_lock(&g_log_lock);
    if (g_log) fclose(g_log);
    g_log = NULL;
    pthread_mutex_unlock(&g_log_lock);
}

static void log_line(const char *text)
{
    uint64_t ms = wa_now_ms();
    pthread_mutex_lock(&g_log_lock);
    fprintf(stderr, "[wled-ambient %6llu.%03llu] %s\n",
            (unsigned long long)(ms / 1000), (unsigned long long)(ms % 1000), text);
    if (g_log) {
        fprintf(g_log, "[%6llu.%03llu] %s\n",
                (unsigned long long)(ms / 1000), (unsigned long long)(ms % 1000), text);
        fflush(g_log);
    }
    pthread_mutex_unlock(&g_log_lock);
}

void wa_log(const char *fmt, ...)
{
    char text[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    log_line(text);
}

void wa_notify(const char *fmt, ...)
{
    char text[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    log_line(text);
#ifdef WA_PS5
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", text);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
#endif
}

uint64_t wa_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

void wa_sleep_ms(unsigned ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
}
