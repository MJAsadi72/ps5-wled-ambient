#ifndef WA_DDP_H
#define WA_DDP_H

#include "../src/config.h"

#include <stdint.h>
#include <stdbool.h>

#define DDP_HEADER_SIZE 10
#define DDP_MAX_LEDS    WA_MAX_LEDS

bool ddp_send_rgb(const char *host, uint16_t port, const uint8_t *rgb, int numLeds);

void ddp_close(void);

#endif