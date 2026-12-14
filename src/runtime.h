#ifndef WA_RUNTIME_H
#define WA_RUNTIME_H

#include "config.h"
#include "led_layout.h"

/* Reload config.ini into cfg and rebuild LED layout rectangles. */
int wa_runtime_reload(const char *path, wa_config *cfg, wa_led_layout *layout, char *err,
                      size_t errlen);

#endif