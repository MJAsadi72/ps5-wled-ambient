#ifndef WA_LAYOUT_TEST_H
#define WA_LAYOUT_TEST_H

#include "led_layout.h"

#include <stdint.h>

void layout_test_frame(const wa_led_layout *layout, uint8_t *rgb, uint64_t now_ms);

#endif