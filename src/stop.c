#include "log.h"

#include <stdio.h>
#include <unistd.h>

int wa_stop_requested(void)
{
    static const char *path = WA_DATA_DIR "/stop";
    if (access(path, F_OK) != 0)
        return 0;
    remove(path);
    return 1;
}