#include "sampler.h"

#include "log.h"

#include <math.h>
#include <string.h>

static float g_crop_top, g_crop_bottom;

void sampler_last_crop(float *top, float *bottom)
{
    *top = g_crop_top;
    *bottom = g_crop_bottom;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void find_picture_rows(const wa_frame *f, int *top, int *bottom)
{
    int black = f->full_range ? 12 : 26;
    int step_x = f->width / 64 > 0 ? f->width / 64 : 1;
    int limit = f->height / 4;
    *top = 0;
    *bottom = f->height;
    for (int y = 0; y < limit; y += 2) {
        const uint8_t *row = f->y + (size_t)y * (size_t)f->y_stride;
        int bright = 0, n = 0;
        for (int x = step_x / 2; x < f->width; x += step_x, n++)
            bright += row[x] > black;
        if (bright * 20 > n)
            break;
        *top = y + 2;
    }
    for (int y = f->height - 1; y >= f->height - limit; y -= 2) {
        const uint8_t *row = f->y + (size_t)y * (size_t)f->y_stride;
        int bright = 0, n = 0;
        for (int x = step_x / 2; x < f->width; x += step_x, n++)
            bright += row[x] > black;
        if (bright * 20 > n)
            break;
        *bottom = y - 1;
    }
    if (*bottom - *top < f->height / 4) {
        *top = 0;
        *bottom = f->height;
    }
}

void sampler_measure(const wa_config *cfg, const wa_led_layout *layout, const wa_frame *f,
                     float rgb[][3])
{
    int top = 0, bottom = f->height;
    if (cfg->letterbox) {
        static int cache_h, cache_top, cache_bottom;
        static uint64_t cache_ms;
        uint64_t now = wa_now_ms();
        if (f->height != cache_h || now - cache_ms > 400u) {
            find_picture_rows(f, &top, &bottom);
            cache_h = f->height;
            cache_top = top;
            cache_bottom = bottom;
            cache_ms = now;
        } else {
            top = cache_top;
            bottom = cache_bottom;
        }
    }
    g_crop_top = (float)top / (float)f->height;
    g_crop_bottom = (float)bottom / (float)f->height;
    float rows = (float)(bottom - top);

    int step = f->width / 96;
    if (step < 4)
        step = 4;
    step &= ~1;

    const float ky = f->full_range ? 1.0f : 255.0f / 219.0f;
    const float kc = f->full_range ? 1.0f : 255.0f / 224.0f;
    const float yoff = f->full_range ? 0.0f : 16.0f;

    for (int i = 0; i < layout->count; i++) {
        int x0 = (int)(layout->u0[i] * (float)f->width);
        int x1 = (int)(layout->u1[i] * (float)f->width);
        int y0 = top + (int)(layout->v0[i] * rows);
        int y1 = top + (int)(layout->v1[i] * rows);
        x0 &= ~1;
        y0 &= ~1;
        if (x1 <= x0)
            x1 = x0 + 2;
        if (y1 <= y0)
            y1 = y0 + 2;

        double sr = 0, sg = 0, sb = 0, sw = 0;
        for (int y = y0; y < y1; y += step) {
            const uint8_t *yr = f->y + (size_t)y * (size_t)f->y_stride;
            const uint8_t *ur = f->u + (size_t)(y / 2) * (size_t)f->u_stride;
            const uint8_t *vr = f->v + (size_t)(y / 2) * (size_t)f->v_stride;
            for (int x = x0; x < x1; x += step) {
                float Y = ((float)yr[x] - yoff) * ky;
                float U = ((float)ur[x / 2] - 128.0f) * kc;
                float V = ((float)vr[x / 2] - 128.0f) * kc;
                float r = clampf((Y + 1.5748f * V) / 255.0f, 0, 1);
                float g = clampf((Y - 0.1873f * U - 0.4681f * V) / 255.0f, 0, 1);
                float b = clampf((Y + 1.8556f * U) / 255.0f, 0, 1);
                float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
                float w = 0.25f + (mx - mn);
                sr += r * w;
                sg += g * w;
                sb += b * w;
                sw += w;
            }
        }
        if (sw > 0) {
            rgb[i][0] = (float)(sr / sw);
            rgb[i][1] = (float)(sg / sw);
            rgb[i][2] = (float)(sb / sw);
        } else {
            rgb[i][0] = rgb[i][1] = rgb[i][2] = 0;
        }
    }
}