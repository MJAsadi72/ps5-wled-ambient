#include "layout_test.h"

#include <string.h>

/* Same idea as Universal Ambient Light layout test: solid colour per edge. */
void layout_test_frame(const wa_led_layout *layout, uint8_t *rgb, uint64_t now_ms)
{
    (void)now_ms;
    static const uint8_t edge_rgb[4][3] = {
        {255, 0, 0},     /* top — red */
        {0, 255, 0},     /* right — green */
        {0, 0, 255},     /* bottom — blue */
        {255, 255, 0},   /* left — yellow */
    };

    memset(rgb, 0, (size_t)layout->count * 3);
    if (layout->count <= 0)
        return;

    for (int i = 0; i < layout->count; i++) {
        float uc = (layout->u0[i] + layout->u1[i]) * 0.5f;
        float vc = (layout->v0[i] + layout->v1[i]) * 0.5f;
        float dtop = vc;
        float dbot = 1.0f - vc;
        float dleft = uc;
        float dright = 1.0f - uc;

        int edge = 0;
        float best = dtop;
        if (dright < best) {
            best = dright;
            edge = 1;
        }
        if (dbot < best) {
            best = dbot;
            edge = 2;
        }
        if (dleft < best)
            edge = 3;

        rgb[i * 3 + 0] = edge_rgb[edge][0];
        rgb[i * 3 + 1] = edge_rgb[edge][1];
        rgb[i * 3 + 2] = edge_rgb[edge][2];
    }
}