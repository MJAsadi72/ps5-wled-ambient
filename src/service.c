#include "service.h"

#include <pthread.h>
#include <string.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static wa_service_mode g_mode = WA_SVC_STOPPED;

const char *wa_service_mode_name(wa_service_mode m)
{
    switch (m) {
    case WA_SVC_LAYOUT_TEST:
        return "layout_test";
    case WA_SVC_LIVE:
        return "live";
    default:
        return "stopped";
    }
}

wa_service_mode wa_service_get_mode(void)
{
    pthread_mutex_lock(&g_lock);
    wa_service_mode m = g_mode;
    pthread_mutex_unlock(&g_lock);
    return m;
}

int wa_service_set_mode_name(const char *name)
{
    if (!name || !*name)
        return -1;
    wa_service_mode next = WA_SVC_STOPPED;
    if (!strcmp(name, "live") || !strcmp(name, "on") || !strcmp(name, "start"))
        next = WA_SVC_LIVE;
    else if (!strcmp(name, "test") || !strcmp(name, "layout_test") || !strcmp(name, "preview"))
        next = WA_SVC_LAYOUT_TEST;
    else if (!strcmp(name, "stop") || !strcmp(name, "stopped") || !strcmp(name, "off"))
        next = WA_SVC_STOPPED;
    else
        return -1;
    pthread_mutex_lock(&g_lock);
    g_mode = next;
    pthread_mutex_unlock(&g_lock);
    return 0;
}