// Control task: owns the ride, feeds the trainer, recorder and UI.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "jr_types.h"
#include "ride.h"
#include "settings.h"

typedef struct {
    bool trainer;
    bool hr;
    bool controller;
    uint8_t receivers;  // watches / bike computers on the re-broadcast
    bool clock_ok;
    bool sd_ok;
    bool saving;  // last ride is being written to the SD card
    bool saved;   // last ride was saved (false: shorter than 1 min or SD error)
    // After a ride: 95 % of its best 20 min if above the user's FTP. 0: nothing to offer.
    uint16_t ftp_suggest_w;
    bool ftp_test;           // the last ride was a ramp test
    int16_t ftp_test_60s_w;  // its best minute, -1 if there's no result (too short, not saved)
    uint16_t ftp_test_w;     // the FTP it gives (75 % of that minute), 0 if no result
    // A test result was applied: the FTP before it (offered as "Keep"), 0 otherwise
    uint16_t ftp_prev_w;
    bool ftp_prev_known;
    // After a ride: its 10 s HR peak if above the user's max HR (HR zones). 0: nothing to offer.
    uint8_t max_hr_suggest;
    // A ride waits for a file transfer over Wi-Fi to finish (then Wi-Fi goes off and it starts)
    bool start_wait;
    uint32_t xfer_done, xfer_total;  // bytes
} app_status_t;

void app_start(void);

// Thread-safe snapshot for the UI
void app_get_view(ride_view_t *v, app_status_t *st);
void app_post_action(action_t a);

// Parse a .zwo from the SD card (no side effects; for previews)
bool app_read_workout(const char *path, workout_t *w);
// Load a .zwo from the SD card and start it. Only while idle.
bool app_start_workout(const char *path);
// Start a workout built in memory (the adaptive quick start). Only while idle.
// A ramp test is rebuilt for the active rider first.
bool app_start_workout_mem(const workout_t *w);
// The FTP ramp test for the active rider (for the preview)
void app_ramp_test(workout_t *w);
// Parse a .route from the SD card (no side effects; for previews)
bool app_read_route(const char *path, route_t *r);
// Start a route ride from a parsed route (copied). Only while idle.
bool app_start_route_mem(const route_t *r);
// Metres the active rider has covered on a tour so far (reads summary.csv)
uint32_t app_tour_m(const char *route_name, const char *tour_start);
// The route of the current ride (NULL if none). Only changes while idle.
const route_t *app_route(void);
// The workout of the current ride. Only changes while idle, so the UI may read
// it without a lock during a ride.
const workout_t *app_workout(void);
// Ask for Wi-Fi on. The control task turns it on unless a ride is running or starting
// (only that task switches Wi-Fi on, so a ride never starts with it on).
void app_web_start(void);
// At power-on, once Bluetooth runs: Wi-Fi on after the sensors had their turn (6..15 s,
// sooner when all are linked; radio.h). app_web_start() doesn't wait.
void app_web_start_boot(void);
// Wi-Fi off, also by the control task: stopping waits for running web requests.
void app_web_stop(void);

// Settings and user changes, only while idle. Saved to the SD card.
void app_get_settings(settings_t *s);
// Users are addressed by id: the web app changes them too, so indexes can move.
// Name and values of user u->id; false (nothing changed) if any value is out of range.
bool app_edit_user(const user_t *u);
// Set the active user's FTP to status.ftp_suggest_w (and mark it known)
void app_accept_ftp(void);
// Undo a ramp test's FTP: back to status.ftp_prev_w
void app_keep_old_ftp(void);
// Set the active user's max HR to status.max_hr_suggest
void app_accept_max_hr(void);
bool app_select_user(const char *id);
bool app_add_user(const char *name);   // also selects it
bool app_delete_user(const char *id);  // never the last
// Time zone for ride names and FIT local time (a POSIX TZ rule, see tz.h)
bool app_set_tz(const char *posix);
// The gear table and the chain's real gear. False: not idle (nothing changed) or not saved
// (used until the next restart).
bool app_set_gears(const gear_table_t *g);
