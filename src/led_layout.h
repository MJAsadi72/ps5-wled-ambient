#ifndef WA_LED_LAYOUT_H
#define WA_LED_LAYOUT_H

#include "config.h"

/* Normalized screen rectangles (0..1), origin top-left, one per physical LED in wire order. */
typedef struct wa_led_layout {
    int   count;
    float u0[WA_MAX_LEDS];
    float v0[WA_MAX_LEDS];
    float u1[WA_MAX_LEDS];
    float v1[WA_MAX_LEDS];
} wa_led_layout;

int led_layout_build(const wa_config *cfg, wa_led_layout *out, char *err, size_t errlen);

#endif