#ifndef WA_SAMPLER_H
#define WA_SAMPLER_H

#include "capture.h"
#include "config.h"
#include "led_layout.h"

void sampler_measure(const wa_config *cfg, const wa_led_layout *layout, const wa_frame *f,
                     float rgb[][3]);

void sampler_last_crop(float *top, float *bottom);

#endif