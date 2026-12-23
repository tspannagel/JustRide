// Replacing files on the SD card without ever losing both copies. Pure C (stdio only).
// FAT's rename doesn't replace, so there is a moment with only "<path>.tmp" on the card.
#pragma once

#include <stdbool.h>

// tmp (complete and closed) becomes path. False: path is unchanged and tmp removed (e.g. path
// is being read, FATFS_FS_LOCK), or, if only the rename failed, tmp is left for sdfile_restore().
bool sdfile_replace(const char *tmp, const char *path);

// At start-up, after a power cut inside sdfile_replace(): "<path>.tmp" becomes path if path is
// missing; otherwise a left-over .tmp (maybe incomplete) is removed.
void sdfile_restore(const char *path);
