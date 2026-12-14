#ifndef WA_COLOR_H
#define WA_COLOR_H

#include "config.h"

void color_apply_order(const wa_config *cfg, uint8_t *rgb, int numLeds);

void color_finish_rgb(const wa_config *cfg, float in[3], uint8_t out[3]);

void color_smooth(float target[3], float current[3], float alpha);

float color_smooth_alpha(float smoothing_ms, float dt_ms);

#endif