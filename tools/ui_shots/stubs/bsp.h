// Screenshot tool: stand-in for components/bsp_s3lcd4/include/bsp.h
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#define BSP_LCD_W 480
#define BSP_LCD_H 480
#define BSP_ROTATE_180 1
#ifndef BSP_SD_MOUNT
#error "set BSP_SD_MOUNT"
#endif
static inline void *bsp_panel(void) { return 0; }
static inline void *bsp_touch(void) { return 0; }
static inline bool bsp_sd_space(uint64_t *total, uint64_t *free)
{
    *total = 31914983424ULL;  // a 32 GB card
    *free = 30872141824ULL;
    return true;
}
typedef struct {
    const char *name;
    uint32_t size;
    int64_t mtime;
    bool dir;
} bsp_dirent_t;
static inline bool bsp_sd_list(const char *rel_dir, bool (*cb)(const bsp_dirent_t *e, void *ctx), void *ctx)
{
    char path[512];
    snprintf(path, sizeof(path), BSP_SD_MOUNT "/%s", rel_dir);
    DIR *d = opendir(path);
    struct dirent *e;
    bool go = true;
    while (d && go && (e = readdir(d))) {
        struct stat st;
        snprintf(path, sizeof(path), BSP_SD_MOUNT "/%s/%s", rel_dir, e->d_name);
        if (stat(path, &st) == 0) {
            bsp_dirent_t b = {e->d_name, (uint32_t)st.st_size, st.st_mtime, S_ISDIR(st.st_mode)};
            go = cb(&b, ctx);
        }
    }
    if (d) {
        closedir(d);
    }
    return true;
}
