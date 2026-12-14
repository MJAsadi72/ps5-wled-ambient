#ifndef WA_CONFIG_H
#define WA_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#define WA_VERSION      "1.0.0"
#define WA_MAX_LEDS     512

typedef struct wa_config {
    char     wled_host[64];
    uint16_t wled_port;

    char led_start_corner[32];
    char led_direction[20]; /* "counterclockwise" + NUL */
    int  led_count_top;
    int  led_count_right;
    int  led_count_bottom;
    int  led_count_left;
    /* Half-edge counts when LED 0 starts at the middle of that side (-1 = unused). */
    int  led_count_top_left;
    int  led_count_top_right;
    int  led_count_bottom_left;
    int  led_count_bottom_right;
    int  led_count_left_top;
    int  led_count_left_bottom;
    int  led_count_right_top;
    int  led_count_right_bottom;
    int  led_offset;
    int  scan_depth;

    char color_order[8];

    float brightness;
    float min_brightness;
    float saturation;
    int   letterbox;
    float smoothing_ms;
    float update_hz;

    char     capture[16];
    char     capture_file[256];
    int      capture_height;   /* encoder height: 720, 1080, or 1440 (experimental) */
    uint32_t capture_bitrate;
    int      decode_threads;
    float    sample_hz;
    int      capture_audio_drain; /* drain the encoder's audio every N video frames; 0 = never */
    int      hfr_off;
    int      idle_timeout_s;

    int      webui_enable;
    uint16_t webui_port;
    int      auto_start_live;

    int      config_reload_s;
} wa_config;

void config_defaults(wa_config *cfg);

/* 0 ok, 1 missing file, -1 parse error */
int config_load(const char *path, wa_config *cfg, char *err, size_t errlen);

int config_save(const char *path, const wa_config *cfg, char *err, size_t errlen);

int config_total_leds(const wa_config *cfg);

int config_capture_width(const wa_config *cfg);

int config_validate(const wa_config *cfg, char *err, size_t errlen);

#endif