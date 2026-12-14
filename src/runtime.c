#include "runtime.h"

#include <string.h>

int wa_runtime_reload(const char *path, wa_config *cfg, wa_led_layout *layout, char *err,
                      size_t errlen)
{
    wa_config fresh;
    config_defaults(&fresh);
    int rc = config_load(path, &fresh, err, errlen);
    if (rc < 0)
        return -1;
    if (config_validate(&fresh, err, errlen) != 0)
        return -1;
    if (led_layout_build(&fresh, layout, err, errlen) != 0)
        return -1;
    *cfg = fresh;
    return 0;
}