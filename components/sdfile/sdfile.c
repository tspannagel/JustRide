#include "sdfile.h"

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

bool sdfile_replace(const char *tmp, const char *path)
{
    if (remove(path) != 0 && errno != ENOENT) {
        remove(tmp);
        return false;
    }
    return rename(tmp, path) == 0;
}

void sdfile_restore(const char *path)
{
    char tmp[160];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
        return;
    }
    struct stat st;
    if (stat(tmp, &st) != 0) {
        return;
    }
    if (stat(path, &st) == 0) {
        remove(tmp);
    } else if (errno == ENOENT) {  // any other error: the card can't be read, touch nothing
        rename(tmp, path);
    }
}
