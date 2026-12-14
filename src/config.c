#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void config_defaults(wa_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->wled_port = 4048;
    snprintf(cfg->led_start_corner, sizeof(cfg->led_start_corner), "bottom_center");
    snprintf(cfg->led_direction, sizeof(cfg->led_direction), "clockwise");
    cfg->led_count_top = 52;
    cfg->led_count_right = 26;
    cfg->led_count_bottom = 103;
    cfg->led_count_left = 26;
    cfg->led_count_top_left = -1;
    cfg->led_count_top_right = -1;
    cfg->led_count_bottom_left = -1;
    cfg->led_count_bottom_right = -1;
    cfg->led_count_left_top = -1;
    cfg->led_count_left_bottom = -1;
    cfg->led_count_right_top = -1;
    cfg->led_count_right_bottom = -1;
    cfg->scan_depth = 2;
    snprintf(cfg->color_order, sizeof(cfg->color_order), "RGB");
    cfg->brightness = 1.0f;
    cfg->min_brightness = 0.0f;
    cfg->saturation = 1.15f;
    cfg->letterbox = 1;
    cfg->smoothing_ms = 120.0f;
    cfg->update_hz = 20.0f;
#ifdef WA_HAVE_GLINT
    snprintf(cfg->capture, sizeof(cfg->capture), "glint");
#else
    snprintf(cfg->capture, sizeof(cfg->capture), "test");
#endif
    cfg->capture_height = 720;
    cfg->capture_bitrate = 10000000u;
    cfg->decode_threads = 1;
    cfg->sample_hz = 8.0f;
    cfg->capture_audio_drain = 1;
    cfg->hfr_off = 1;
    cfg->idle_timeout_s = 15;
    cfg->webui_enable = 1;
    cfg->webui_port = 8240;
#ifdef WA_PS5
    cfg->auto_start_live = 1;
#else
    cfg->auto_start_live = 0;
#endif
    cfg->config_reload_s = 5;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = 0;
    return s;
}

static int parse_int(const char *v, long *out, long lo, long hi)
{
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (!end || end == v || *trim(end) != 0 || n < lo || n > hi)
        return -1;
    *out = n;
    return 0;
}

static int parse_split_count(const char *v, int *out)
{
    if (!strcmp(v, "-1")) {
        *out = -1;
        return 0;
    }
    long n;
    if (parse_int(v, &n, 0, WA_MAX_LEDS))
        return -1;
    *out = (int)n;
    return 0;
}

static int parse_float(const char *v, float *out, float lo, float hi)
{
    char *end = NULL;
    float f = strtof(v, &end);
    if (!end || end == v || *trim(end) != 0 || f < lo || f > hi)
        return -1;
    *out = f;
    return 0;
}

static int apply(wa_config *cfg, const char *key, char *val)
{
    long n;
    if (!strcmp(key, "wled_host")) {
        snprintf(cfg->wled_host, sizeof(cfg->wled_host), "%s", val);
    } else if (!strcmp(key, "wled_port")) {
        if (parse_int(val, &n, 1, 65535))
            return -1;
        cfg->wled_port = (uint16_t)n;
    } else if (!strcmp(key, "led_start_corner")) {
        if (!strcmp(val, "bottom_middle"))
            snprintf(cfg->led_start_corner, sizeof(cfg->led_start_corner), "bottom_center");
        else
            snprintf(cfg->led_start_corner, sizeof(cfg->led_start_corner), "%s", val);
    } else if (!strcmp(key, "led_direction")) {
        snprintf(cfg->led_direction, sizeof(cfg->led_direction), "%s", val);
    } else if (!strcmp(key, "led_count_top")) {
        if (parse_int(val, &n, 0, WA_MAX_LEDS))
            return -1;
        cfg->led_count_top = (int)n;
    } else if (!strcmp(key, "led_count_right")) {
        if (parse_int(val, &n, 0, WA_MAX_LEDS))
            return -1;
        cfg->led_count_right = (int)n;
    } else if (!strcmp(key, "led_count_bottom")) {
        if (parse_int(val, &n, 0, WA_MAX_LEDS))
            return -1;
        cfg->led_count_bottom = (int)n;
    } else if (!strcmp(key, "led_count_left")) {
        if (parse_int(val, &n, 0, WA_MAX_LEDS))
            return -1;
        cfg->led_count_left = (int)n;
    } else if (!strcmp(key, "led_count_top_left")) {
        if (parse_split_count(val, &cfg->led_count_top_left))
            return -1;
    } else if (!strcmp(key, "led_count_top_right")) {
        if (parse_split_count(val, &cfg->led_count_top_right))
            return -1;
    } else if (!strcmp(key, "led_count_bottom_left")) {
        if (parse_split_count(val, &cfg->led_count_bottom_left))
            return -1;
    } else if (!strcmp(key, "led_count_bottom_right")) {
        if (parse_split_count(val, &cfg->led_count_bottom_right))
            return -1;
    } else if (!strcmp(key, "led_count_left_top")) {
        if (parse_split_count(val, &cfg->led_count_left_top))
            return -1;
    } else if (!strcmp(key, "led_count_left_bottom")) {
        if (parse_split_count(val, &cfg->led_count_left_bottom))
            return -1;
    } else if (!strcmp(key, "led_count_right_top")) {
        if (parse_split_count(val, &cfg->led_count_right_top))
            return -1;
    } else if (!strcmp(key, "led_count_right_bottom")) {
        if (parse_split_count(val, &cfg->led_count_right_bottom))
            return -1;
    } else if (!strcmp(key, "led_offset")) {
        if (parse_int(val, &n, -WA_MAX_LEDS, WA_MAX_LEDS))
            return -1;
        cfg->led_offset = (int)n;
    } else if (!strcmp(key, "scan_depth")) {
        if (parse_int(val, &n, 1, 32))
            return -1;
        cfg->scan_depth = (int)n;
    } else if (!strcmp(key, "color_order")) {
        snprintf(cfg->color_order, sizeof(cfg->color_order), "%s", val);
    } else if (!strcmp(key, "brightness")) {
        if (parse_float(val, &cfg->brightness, 0.0f, 1.0f))
            return -1;
    } else if (!strcmp(key, "min_brightness")) {
        if (parse_float(val, &cfg->min_brightness, 0.0f, 1.0f))
            return -1;
    } else if (!strcmp(key, "saturation")) {
        if (parse_float(val, &cfg->saturation, 0.0f, 3.0f))
            return -1;
    } else if (!strcmp(key, "letterbox")) {
        if (parse_int(val, &n, 0, 1))
            return -1;
        cfg->letterbox = (int)n;
    } else if (!strcmp(key, "smoothing_ms")) {
        if (parse_float(val, &cfg->smoothing_ms, 0.0f, 2000.0f))
            return -1;
    } else if (!strcmp(key, "update_frequency_hz")) {
        if (parse_float(val, &cfg->update_hz, 1.0f, 60.0f))
            return -1;
    } else if (!strcmp(key, "auto_start_live")) {
        if (parse_int(val, &n, 0, 1))
            return -1;
        cfg->auto_start_live = (int)n;
    } else if (!strcmp(key, "capture")) {
        snprintf(cfg->capture, sizeof(cfg->capture), "%s", val);
    } else if (!strcmp(key, "capture_file")) {
        snprintf(cfg->capture_file, sizeof(cfg->capture_file), "%s", val);
    } else if (!strcmp(key, "capture_height")) {
        if (parse_int(val, &n, 720, 1440))
            return -1;
        if (n != 720 && n != 1080 && n != 1440)
            return -1;
        cfg->capture_height = (int)n;
    } else if (!strcmp(key, "capture_bitrate")) {
        if (parse_int(val, &n, 1000000, 100000000))
            return -1;
        cfg->capture_bitrate = (uint32_t)n;
    } else if (!strcmp(key, "decode_threads")) {
        if (parse_int(val, &n, 1, 4))
            return -1;
        cfg->decode_threads = (int)n;
    } else if (!strcmp(key, "sample_hz")) {
        if (parse_float(val, &cfg->sample_hz, 1.0f, 60.0f))
            return -1;
    } else if (!strcmp(key, "capture_audio_drain")) {
        if (parse_int(val, &n, 0, 600))
            return -1;
        cfg->capture_audio_drain = (int)n;
    } else if (!strcmp(key, "hfr_off")) {
        if (parse_int(val, &n, 0, 1))
            return -1;
        cfg->hfr_off = (int)n;
    } else if (!strcmp(key, "idle_timeout_s")) {
        if (parse_int(val, &n, 1, 600))
            return -1;
        cfg->idle_timeout_s = (int)n;
    } else if (!strcmp(key, "webui_enable")) {
        if (parse_int(val, &n, 0, 1))
            return -1;
        cfg->webui_enable = (int)n;
    } else if (!strcmp(key, "webui_port")) {
        if (parse_int(val, &n, 1024, 65535))
            return -1;
        cfg->webui_port = (uint16_t)n;
    } else if (!strcmp(key, "config_reload_check_seconds")) {
        if (parse_int(val, &n, 0, 300))
            return -1;
        cfg->config_reload_s = (int)n;
    } else {
        return 1;
    }
    return 0;
}

int config_load(const char *path, wa_config *cfg, char *err, size_t errlen)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 1;
    char line[512];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        char *s = line;
        if (lineno == 1 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
            (unsigned char)s[2] == 0xBF)
            s += 3;
        s = trim(s);
        if (!*s || *s == '#' || *s == ';')
            continue;
        if (*s == '[')
            continue;
        char *eq = strchr(s, '=');
        if (!eq) {
            snprintf(err, errlen, "%s:%d: expected key = value", path, lineno);
            fclose(f);
            return -1;
        }
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);
        int rc = apply(cfg, key, val);
        if (rc < 0) {
            snprintf(err, errlen, "%s:%d: bad value for %s", path, lineno, key);
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    return 0;
}

static int legacy_center_split(int total, int *a, int *b)
{
    if (total <= 0) {
        *a = *b = 0;
        return 0;
    }
    int center = total / 2;
    *a = center + 1;
    *b = total - center - 1;
    return total;
}

static int side_total(const wa_config *cfg, const char *center_corner, int whole,
                      int half_a, int half_b)
{
    if (!strcmp(cfg->led_start_corner, center_corner) && half_a >= 0 && half_b >= 0)
        return half_a + half_b;
    if (!strcmp(cfg->led_start_corner, center_corner)) {
        int a, b;
        legacy_center_split(whole, &a, &b);
        return a + b;
    }
    return whole;
}

int config_total_leds(const wa_config *cfg)
{
    int top = side_total(cfg, "top_center", cfg->led_count_top, cfg->led_count_top_left,
                         cfg->led_count_top_right);
    int right = side_total(cfg, "right_center", cfg->led_count_right, cfg->led_count_right_top,
                           cfg->led_count_right_bottom);
    int bottom =
        side_total(cfg, "bottom_center", cfg->led_count_bottom, cfg->led_count_bottom_left,
                   cfg->led_count_bottom_right);
    int left = side_total(cfg, "left_center", cfg->led_count_left, cfg->led_count_left_top,
                          cfg->led_count_left_bottom);
    return top + right + bottom + left;
}

int config_capture_width(const wa_config *cfg)
{
    switch (cfg->capture_height) {
    case 720: return 1280;
    case 1440: return 2560;
    default: return 1920;
    }
}

int config_validate(const wa_config *cfg, char *err, size_t errlen)
{
    int total = config_total_leds(cfg);
    if (total <= 0) {
        snprintf(err, errlen, "layout LED counts sum to zero");
        return -1;
    }
    if (total > WA_MAX_LEDS) {
        snprintf(err, errlen, "layout has %d LEDs, max is %d", total, WA_MAX_LEDS);
        return -1;
    }
    /* Allow empty WLED IP when the Web UI is on — first boot can be configured in the browser. */
    if (!cfg->wled_host[0] && !cfg->webui_enable) {
        snprintf(err, errlen, "set wled_host in config.ini (or enable webui)");
        return -1;
    }
    return 0;
}

int config_save(const char *path, const wa_config *cfg, char *err, size_t errlen)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        snprintf(err, errlen, "cannot write %s", path);
        return -1;
    }
    fprintf(f,
            "# ps5-wled-ambient — edit here or use the Web UI at http://<ps5-ip>:%u/\n\n"
            "[network]\n"
            "wled_host=%s\n"
            "wled_port=%u\n\n"
            "[layout]\n"
            "led_start_corner=%s\n"
            "led_direction=%s\n"
            "led_count_top=%d\n"
            "led_count_right=%d\n"
            "led_count_bottom=%d\n"
            "led_count_left=%d\n"
            "led_count_top_left=%d\n"
            "led_count_top_right=%d\n"
            "led_count_bottom_left=%d\n"
            "led_count_bottom_right=%d\n"
            "led_count_left_top=%d\n"
            "led_count_left_bottom=%d\n"
            "led_count_right_top=%d\n"
            "led_count_right_bottom=%d\n"
            "led_offset=%d\n"
            "scan_depth=%d\n\n"
            "[color]\n"
            "color_order=%s\n"
            "brightness=%.3f\n"
            "min_brightness=%.3f\n"
            "saturation=%.3f\n"
            "letterbox=%d\n\n"
            "[timing]\n"
            "update_frequency_hz=%.1f\n"
            "smoothing_ms=%.0f\n"
            "config_reload_check_seconds=%d\n\n"
            "[capture]\n"
            "capture=%s\n"
            "capture_file=%s\n"
            "capture_height=%d\n"
            "capture_bitrate=%u\n"
            "decode_threads=%d\n"
            "sample_hz=%.1f\n"
            "capture_audio_drain=%d\n"
            "hfr_off=%d\n"
            "idle_timeout_s=%d\n\n"
            "[webui]\n"
            "webui_enable=%d\n"
            "webui_port=%u\n"
            "auto_start_live=%d\n",
            (unsigned)cfg->webui_port, cfg->wled_host, (unsigned)cfg->wled_port,
            cfg->led_start_corner, cfg->led_direction, cfg->led_count_top, cfg->led_count_right,
            cfg->led_count_bottom, cfg->led_count_left, cfg->led_count_top_left,
            cfg->led_count_top_right, cfg->led_count_bottom_left, cfg->led_count_bottom_right,
            cfg->led_count_left_top, cfg->led_count_left_bottom, cfg->led_count_right_top,
            cfg->led_count_right_bottom, cfg->led_offset, cfg->scan_depth,
            cfg->color_order, cfg->brightness, cfg->min_brightness, cfg->saturation, cfg->letterbox,
            cfg->update_hz, cfg->smoothing_ms, cfg->config_reload_s, cfg->capture, cfg->capture_file,
            cfg->capture_height, (unsigned)cfg->capture_bitrate, cfg->decode_threads, cfg->sample_hz,
            cfg->capture_audio_drain, cfg->hfr_off,
            cfg->idle_timeout_s, cfg->webui_enable, (unsigned)cfg->webui_port, cfg->auto_start_live);
    fclose(f);
    (void)err;
    (void)errlen;
    return 0;
}