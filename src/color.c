#include "color.h"

#include <math.h>
#include <string.h>

static void swap_bytes(uint8_t *a, uint8_t *b)
{
    uint8_t t = *a;
    *a = *b;
    *b = t;
}

void color_apply_order(const wa_config *cfg, uint8_t *rgb, int numLeds)
{
    const char *o = cfg->color_order;
    if (!strcmp(o, "RGB"))
        return;
    if (!strcmp(o, "GRB")) {
        for (int i = 0; i < numLeds; i++)
            swap_bytes(rgb + i * 3, rgb + i * 3 + 1);
        return;
    }
    for (int i = 0; i < numLeds; i++) {
        uint8_t *p = rgb + i * 3;
        if (!strcmp(o, "RBG"))
            swap_bytes(p + 1, p + 2);
        else if (!strcmp(o, "BRG"))
            swap_bytes(p + 0, p + 2);
        else if (!strcmp(o, "BGR"))
            swap_bytes(p + 0, p + 2), swap_bytes(p + 0, p + 1);
        else if (!strcmp(o, "GBR"))
            swap_bytes(p + 0, p + 1), swap_bytes(p + 1, p + 2);
    }
}

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

void color_finish_rgb(const wa_config *cfg, float in[3], uint8_t out[3])
{
    float r = in[0], g = in[1], b = in[2];
    float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    r = clamp01(l + (r - l) * cfg->saturation);
    g = clamp01(l + (g - l) * cfg->saturation);
    b = clamp01(l + (b - l) * cfg->saturation);
    r *= cfg->brightness;
    g *= cfg->brightness;
    b *= cfg->brightness;
    float mx = fmaxf(r, fmaxf(g, b));
    if (mx < cfg->min_brightness) {
        if (mx > 0.001f) {
            float k = cfg->min_brightness / mx;
            r *= k;
            g *= k;
            b *= k;
        } else {
            r = g = b = cfg->min_brightness;
        }
    }
    out[0] = (uint8_t)lrintf(clamp01(r) * 255.0f);
    out[1] = (uint8_t)lrintf(clamp01(g) * 255.0f);
    out[2] = (uint8_t)lrintf(clamp01(b) * 255.0f);
}

void color_smooth(float target[3], float current[3], float alpha)
{
    for (int c = 0; c < 3; c++)
        current[c] += (target[c] - current[c]) * alpha;
}

float color_smooth_alpha(float smoothing_ms, float dt_ms)
{
    if (smoothing_ms <= 0.0f || dt_ms <= 0.0f)
        return 1.0f;
    return 1.0f - expf(-dt_ms / smoothing_ms);
}