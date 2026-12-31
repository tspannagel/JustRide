// Ride recording on the SD card: per-second CSV (flushed every 10 s, doubles
// as the crash journal), FIT + summary + bests at the end.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "jr_types.h"
#include "ghost.h"
#include "metrics.h"

#ifndef RIDES_DIR  // host tests use a local folder
#define RIDES_DIR "/sdcard/rides"
#endif
#define RECORDER_MAX_S (8 * 3600)
#define RECORDER_MIN_S 60  // shorter rides are discarded

// Who rode: files go to RIDES_DIR/<user_id>/
typedef struct {
    char user_id[8];
    char workout[48];
    uint16_t ftp_w;
    uint8_t weight_kg;
    uint8_t max_hr;
    int32_t utc_offset_s;  // local time - UTC at the start: ride id and FIT local time
} rec_info_t;

void recorder_init(void);
bool recorder_start(uint32_t start_utc, const rec_info_t *info);
// Writes to the SD card every 10 s (can stall for a moment): call it without the app lock.
void recorder_add(const ride_sample_t *s);
// Writes FIT, summary and bests. Returns false if nothing was saved.
// bests: the ride's best efforts (metrics_bests), also when the SD card failed;
// all -1 if the ride was too short.
bool recorder_finish(int16_t bests[METRICS_N_BESTS]);
// The clock was set after the last ride (recorded without the time): move it by delta_s
// (new name, CSV, FIT, summary and bests rows). Only once, only while its samples are
// still in memory (no ride since, no restart).
bool recorder_redate(int64_t delta_s, int32_t utc_offset_s);
// The rider's fastest earlier ride over a whole route (summary.csv: same name, at least
// len_m), loaded into g. Measures up to RECORDER_GHOST_TRIES rides with the best average
// speed from their per-second CSV. False if there is none.
#define RECORDER_GHOST_TRIES 3
bool recorder_find_ghost(const char *user_id, const char *route_name, uint32_t len_m, ghost_t *g);
// Metres the rider has covered on a tour so far (route.h), from summary.csv
uint32_t recorder_tour_m(const char *user_id, const char *route_name, const char *tour_start);
// At boot: finish a ride that was interrupted by a crash or power loss. If the card can't be
// read, the ride's files stay as they are for another try.
void recorder_recover(void);
// Before a new ride (it takes over the journal): try an unread recovery once more.
void recorder_recover_retry(void);
