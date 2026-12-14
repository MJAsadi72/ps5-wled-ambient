#include "capture.h"

#include <stddef.h>
#include <string.h>

const wa_capture *capture_by_name(const char *name)
{
#ifdef WA_HAVE_GLINT
    if (!strcmp(name, "glint")) return &wa_capture_glint;
#endif
#ifdef WA_HAVE_DECODER
    if (!strcmp(name, "file")) return &wa_capture_file;
#endif
    if (!strcmp(name, "test")) return &wa_capture_test;
    return NULL;
}

int h264_has_idr(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i + 4 < len; i++) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1) {
            if ((data[i + 4] & 0x1f) == 5) return 1;
            i += 3;
            continue;
        }
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            if ((data[i + 3] & 0x1f) == 5) return 1;
            i += 2;
        }
    }
    return 0;
}
