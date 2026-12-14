#ifndef WA_SERVICE_H
#define WA_SERVICE_H

typedef enum wa_service_mode {
    WA_SVC_STOPPED = 0,
    WA_SVC_LAYOUT_TEST,
    WA_SVC_LIVE,
} wa_service_mode;

const char *wa_service_mode_name(wa_service_mode m);

wa_service_mode wa_service_get_mode(void);

/* "live", "test", "layout_test", "stop", or "stopped" */
int wa_service_set_mode_name(const char *name);

#endif