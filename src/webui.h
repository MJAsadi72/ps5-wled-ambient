#ifndef WA_WEBUI_H
#define WA_WEBUI_H

#include "config.h"
#include "led_layout.h"

/* Starts background HTTP server if cfg->webui_enable. Returns 0 on success. */
int webui_start(wa_config *cfg, wa_led_layout *layout, const char *config_path);

void webui_stop(void);

/* Set by POST /api/layout-test; main clears after sending one frame. */
int webui_take_layout_test_request(void);

#endif