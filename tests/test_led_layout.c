#include "config.h"
#include "led_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int expect_build(int top, int right, int bottom, int left, const char *corner,
                        const char *dir)
{
    wa_config cfg;
    config_defaults(&cfg);
    cfg.led_count_top = top;
    cfg.led_count_right = right;
    cfg.led_count_bottom = bottom;
    cfg.led_count_left = left;
    snprintf(cfg.led_start_corner, sizeof(cfg.led_start_corner), "%s", corner);
    snprintf(cfg.led_direction, sizeof(cfg.led_direction), "%s", dir);

    wa_led_layout lay;
    char err[128];
    if (led_layout_build(&cfg, &lay, err, sizeof(err)) != 0) {
        fprintf(stderr, "build failed %s %s: %s\n", corner, dir, err);
        return 1;
    }
    int want = top + right + bottom + left;
    if (lay.count != want) {
        fprintf(stderr, "got %d want %d (%s %s)\n", lay.count, want, corner, dir);
        return 1;
    }
    return 0;
}

int main(void)
{
    const char *corners[] = {"top_left",     "top_right",     "bottom_left",
                             "bottom_right", "bottom_center", NULL};
    const char *dirs[] = {"clockwise", "counterclockwise", NULL};
    for (int c = 0; corners[c]; c++) {
        for (int d = 0; dirs[d]; d++) {
            if (expect_build(10, 5, 10, 5, corners[c], dirs[d]) != 0)
                return 1;
        }
    }
    if (expect_build(52, 26, 103, 26, "bottom_center", "clockwise") != 0)
        return 1;
    printf("led_layout ok (all corners x directions)\n");
    return 0;
}