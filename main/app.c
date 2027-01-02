#include "app.h"
#include "diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "ble_mgr.h"
#include "ble_srv.h"
#include "bsp.h"
#include "drv_ftms.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "evbus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "input_map.h"
#include "radio.h"
#include "recorder.h"
#include "tz.h"
#include "ui.h"
#include "web.h"

static const char *TAG = "app";

#define TICK_MS 250
#define BEEP_MS 150
#define BEEP_GAP_MS 350
#define CLOCK_VALID_AFTER 1735689600  // 2025-01-01
#define REBROADCAST_MS 1000
// A ride waits this long for a running download/upload, then cuts it (a phone that walked
// out of Wi-Fi range mid-transfer can stall it for a while)
#define START_WAIT_MAX_MS 120000

static SemaphoreHandle_t s_lock;
static ride_t s_ride;
static ride_view_t s_view;
static app_status_t s_status;
static settings_t s_settings;
EXT_RAM_BSS_ATTR static workout_t s_wo;  // PSRAM: internal RAM is tight
EXT_RAM_BSS_ATTR static route_t s_route;  // 80 KB
EXT_RAM_BSS_ATTR static ghost_t s_ghost;  // best earlier ride on s_route, control task only
static input_map_t s_input;
static bool s_finish_pending;
static uint8_t s_beeps_left;
static uint32_t s_next_beep_ms;
static uint8_t s_last_state = RIDE_IDLE;
// Wi-Fi is switched on by this task only, and switched without the lock: web_stop() waits for
// running web requests, and those may be waiting for the lock (deadlock).
static bool s_web_request;               // app_web_start() was called
static bool s_web_off;                   // app_web_stop() was called
static bool s_start_pending;             // a ride starts once Wi-Fi is off
static uint32_t s_start_wait_ms;         // when the start began waiting for a transfer, 0: not yet
static const workout_t *s_start_wo;      // NULL: free ride (or route)
static const route_t *s_start_route;     // NULL: no route
static settings_t s_web_cfg;             // copy for web_start(), task only
static bool s_undated;                   // the last ride started before the clock was set
static int64_t s_unset_off;              // time() - uptime while the clock is not set

static bool s_web_boot;                  // app_web_start_boot() was called
static radio_t s_radio;                  // control task only

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static uint32_t utc_now(void) { return (uint32_t)time(NULL); }

static void lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

static ride_config_t ride_cfg(void)
{
    const user_t *u = settings_user(&s_settings);
    return (ride_config_t){
        .ftp_w = u->ftp_w,
        .max_erg_w = u->max_erg_w,
        .max_hr = u->max_hr,
        .crr = s_settings.crr,
        .cw = s_settings.cw,
        .gears = s_settings.gears,
    };
}

static void apply_settings(void);

// Called with the lock held, after web_stop() (Wi-Fi off while riding: RGB drift, no OTA mid-ride)
static void start_ride(const workout_t *wo, const route_t *route, uint32_t from_m)
{
    if (s_ride.state != RIDE_IDLE) {
        return;
    }
    s_ride.cfg = ride_cfg();  // ride_start re-validates it and keeps live sensor values
    if (route) {
        ride_start_route(&s_ride, route, from_m, now_ms(), utc_now());
    } else {
        ride_start(&s_ride, wo, now_ms(), utc_now());
    }
    const user_t *u = settings_user(&s_settings);
    rec_info_t info = {.ftp_w = u->ftp_w, .weight_kg = u->weight_kg, .max_hr = u->max_hr,
                       .utc_offset_s = tz_offset(s_settings.tz, utc_now())};
    snprintf(info.user_id, sizeof(info.user_id), "%s", u->id);
    snprintf(info.workout, sizeof(info.workout), "%s", wo ? wo->name : route ? route->name : "");
    s_undated = utc_now() <= CLOCK_VALID_AFTER;
    if (!recorder_start(utc_now(), &info)) {
        ESP_LOGE(TAG, "recorder not started: this ride is not saved");
    }
    s_status.ftp_suggest_w = 0;
    s_status.ftp_test = wo && wo->ramp_test;
    s_status.ftp_test_60s_w = -1;
    s_status.ftp_test_w = 0;
    s_status.ftp_prev_w = 0;
    s_status.max_hr_suggest = 0;
    ESP_LOGI(TAG, "ride started (%s)", wo ? wo->name : route ? route->name : "free ride");
}

static void do_action(uint8_t a)
{
    if (a == ACT_START_FREE || a == ACT_START_WORKOUT || a == ACT_START_ROUTE) {
        if (s_ride.state == RIDE_IDLE) {
            s_start_pending = true;  // the task loop turns Wi-Fi off, then starts the ride
            s_start_wo = a == ACT_START_WORKOUT ? &s_wo : NULL;
            s_start_route = a == ACT_START_ROUTE ? &s_route : NULL;
        }
    } else {
        uint8_t before = s_ride.state;
        ride_action(&s_ride, a);
        if (before != RIDE_DONE && s_ride.state == RIDE_DONE) {
            // Written by the task loop after the trainer got its stop command
            s_finish_pending = true;
            s_status.saving = true;
            s_beeps_left = 1;
        }
    }
}

static void handle(const evt_t *e)
{
    switch (e->type) {
    case EVT_METRICS:
        ride_on_metrics(&s_ride, &e->metrics, e->metrics.t_ms);  // when it arrived, not when it's handled
        break;
    case EVT_DEVICE:
        if (e->device.role != SRC_RECEIVER && (e->device.kind == DEV_CONNECTED || e->device.kind == DEV_LOST)) {
            radio_on_sensor(&s_radio, e->device.kind == DEV_CONNECTED, now_ms());
        }
        if (e->device.role == SRC_TRAINER) {
            s_status.trainer = e->device.kind == DEV_CONNECTED;
        } else if (e->device.role == SRC_HR) {
            s_status.hr = e->device.kind == DEV_CONNECTED;
        } else if (e->device.role == SRC_CONTROLLER) {
            s_status.controller = e->device.kind == DEV_CONNECTED;
        } else if (e->device.role == SRC_RECEIVER) {
            s_status.receivers = e->device.value;
        }
        break;
    case EVT_ACTION:
        do_action(e->action);
        break;
    case EVT_INPUT: {
        int k = input_nav(&s_input, &e->input, now_ms(), s_ride.state);  // before input_map
        if (k >= 0) {
            ui_nav(k);
        }
        int a = input_map(&s_input, &e->input, now_ms(), s_ride.state);
        if (a >= 0) {
            do_action((uint8_t)a);
        }
        break;
    }
    default:
        break;
    }
}

static void task(void *arg)
{
    uint32_t last_tick = now_ms(), last_bcast = last_tick;
    for (;;) {
        evt_t e;
        bool got = evbus_get(&e, pdMS_TO_TICKS(50));
        lock();
        if (got) {
            handle(&e);
        }
        // Wi-Fi back on once a ride is saved (the summary may stay up for hours: the NAS and the
        // web app must reach the device meanwhile), or when asked; never while a ride is about to start
        bool off_bike = s_ride.state == RIDE_IDLE || (s_ride.state == RIDE_DONE && !s_status.saving);
        if (s_web_boot) {  // power-on: sensors first, then Wi-Fi
            s_web_boot = false;
            radio_first_begin(&s_radio, now_ms());
        }
        if (radio_first_done(&s_radio, s_status.trainer && s_status.hr && s_status.controller, now_ms()) && !s_web_off) {
            s_web_request = true;  // dropped below if a ride is starting: Wi-Fi comes on after it
        }
        bool web_on = off_bike && !s_start_pending && (s_last_state != s_ride.state || s_web_request);
        bool web_off = s_web_off;
        s_web_request = s_web_off = false;
        if (web_on) {
            s_web_cfg = s_settings;
        }
        s_last_state = s_ride.state;
        uint32_t now = now_ms();
        ride_sample_t sample;
        bool sampled = false;
        if (now - last_tick >= TICK_MS) {
            last_tick = now;
            uint8_t beeps;
            sampled = ride_tick(&s_ride, now, utc_now(), &sample, &beeps);
            if (beeps) {
                s_beeps_left = beeps;
            }
        }
        if (s_beeps_left && (int32_t)(now - s_next_beep_ms) >= 0) {
            bsp_beep(BEEP_MS);
            s_beeps_left--;
            s_next_beep_ms = now + BEEP_GAP_MS;
        }
        control_cmd_t cmd;
        ride_command(&s_ride, &cmd);
        drv_ftms_set(&cmd);
        ride_view(&s_ride, &s_view);
        if (now - last_bcast >= REBROADCAST_MS) {
            // Power and cadence as shown (3 s power while riding; -1 when stale) to a watch
            last_bcast = now;
            ble_srv_update(s_view.power_w, s_view.cadence_rpm10, now);
        }
        s_status.clock_ok = utc_now() > CLOCK_VALID_AFTER;
        // Clock set (NTP, web app) after a ride recorded without it: the jump dates that ride
        int64_t off = (int64_t)time(NULL) - esp_timer_get_time() / 1000000, jump = 0;
        int32_t utc_offset = 0;
        if (!s_status.clock_ok) {
            s_unset_off = off;
        } else if (s_undated && s_ride.state == RIDE_IDLE && !s_start_pending) {
            s_undated = false;
            jump = off - s_unset_off;
            utc_offset = tz_offset(s_settings.tz, utc_now());
        }
        bool finish = s_finish_pending;
        s_finish_pending = false;
        bool start = s_start_pending;
        unlock();

        if (sampled) {
            recorder_add(&sample);  // SD write + fsync every 10 s: without the lock, the UI keeps running
        }
        if (web_off) {
            web_stop();
        } else if (web_on) {
            web_start(&s_web_cfg);
        }
        web_poll();
        // Wi-Fi and the search for missing sensors share the radio: see radio.h. Joining at
        // -75 dBm kept failing ("no AP found") with the search on, and at -78 dBm a search
        // without pauses cost Wi-Fi 55 % packet loss and 8 s round trips (22 %, 3 s held;
        // 2026-12-16). Riding, Wi-Fi is off: the search never stops.
        radio_wifi_t wifi = !web_running() ? RADIO_WIFI_OFF : web_joining() ? RADIO_WIFI_JOINING : RADIO_WIFI_ON;
        bool hold = radio_hold(&s_radio, wifi, now);
        ble_mgr_scan_hold(hold || diag_scan_held());
        // A transfer running (NAS sync, web app, upload): let it finish, its progress on the
        // screen, no new requests meanwhile; the control loop keeps running
        uint32_t xdone = 0, xtotal = 0;
        bool wait = false;
        if (start) {
            web_closing();
            if (!s_start_wait_ms) {
                s_start_wait_ms = now ? now : 1;
            }
            wait = web_transfer(&xdone, &xtotal) && now - s_start_wait_ms < START_WAIT_MAX_MS;
            lock();
            s_status.start_wait = wait;
            s_status.xfer_done = xdone;
            s_status.xfer_total = xtotal;
            unlock();
        }
        if (start && !wait) {
            s_start_wait_ms = 0;
            web_stop();  // waits for running web requests, which may need the lock
            // A route: race the best earlier ride on it; a tour: go on where the last ride
            // ended. Read from the SD card without the lock (a few CSV files), so the UI
            // keeps running.
            char user[sizeof(s_settings.users[0].id)] = "", route[ROUTE_NAME_LEN] = "", tour[ROUTE_TOUR_LEN] = "";
            uint32_t len_m = 0;
            lock();
            if (s_start_route) {
                snprintf(user, sizeof(user), "%s", settings_user(&s_settings)->id);
                snprintf(route, sizeof(route), "%s", s_start_route->name);
                snprintf(tour, sizeof(tour), "%s", s_start_route->tour);
                len_m = route_length_m(s_start_route);
            }
            unlock();
            recorder_recover_retry();  // the new ride takes over the journal; before the tour is added up
            uint32_t from_m = tour[0] ? recorder_tour_m(user, route, tour) : 0;
            bool race = len_m && !tour[0] && recorder_find_ghost(user, route, len_m, &s_ghost);
            lock();
            s_status.start_wait = false;
            if (s_start_pending) {
                s_start_pending = false;
                start_ride(s_start_wo, s_start_route, from_m);
                if (race && s_ride.route && strcmp(s_ride.route->name, route) == 0) {
                    ride_set_ghost(&s_ride, &s_ghost);
                }
            }
            unlock();
        }

        // Writing the FIT file can take seconds. Do it after the lowest-resistance
        // command went out and without the lock, so the UI keeps running.
        // Only this task touches the recorder and handles ride actions.
        if (finish) {
            int16_t bests[METRICS_N_BESTS];
            bool saved = recorder_finish(bests);
            lock();
            s_status.saving = false;
            s_status.saved = saved;
            s_web_request = true;  // Wi-Fi on while the summary shows (A1, docs/review-2026-11-25.md)
            // Only suggested, never applied: one bad power reading must not raise every ERG target
            uint16_t ftp = settings_user(&s_settings)->ftp_w, est = metrics_ftp_estimate(bests);
            s_status.ftp_suggest_w = est > ftp && est <= RIDE_FTP_MAX ? est : 0;
            // Max HR (HR zones): the best 10 s, so a strap glitch isn't a new max; only offered
            metrics_summary_t sum;
            metrics_summary(&s_ride.m, ftp, &sum);
            uint8_t max_hr = settings_user(&s_settings)->max_hr;
            s_status.max_hr_suggest =
                sum.max_hr_peak > max_hr && sum.max_hr_peak <= RIDE_MAX_HR_MAX ? (uint8_t)sum.max_hr_peak : 0;
            if (s_status.ftp_test && s_ride.ramp_s >= RAMP_MIN_S) {
                // The rider asked for a test: apply it right away (also lower, e.g. against
                // the 200 W default); the summary offers to keep the old value
                est = metrics_ramp_ftp(bests);
                for (int b = 0; b < METRICS_N_BESTS && est; b++) {
                    if (metrics_best_s[b] == 60) {
                        s_status.ftp_test_60s_w = bests[b];
                        s_status.ftp_test_w = est;
                    }
                }
                s_status.ftp_suggest_w = 0;
                user_t *u = settings_user(&s_settings);
                if (est >= RIDE_FTP_MIN && est <= RIDE_FTP_MAX && (est != ftp || !u->ftp_known)) {
                    s_status.ftp_prev_w = est != ftp ? ftp : 0;
                    s_status.ftp_prev_known = u->ftp_known;
                    u->ftp_w = est;
                    u->ftp_known = true;
                    apply_settings();
                    ESP_LOGI(TAG, "FTP test: FTP %u W (was %u W)", est, ftp);
                }
            }
            unlock();
        }
        if (jump) {
            recorder_redate(jump, utc_offset);  // SD writes, without the lock like the finish
        }
    }
}

void app_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_status.sd_ok = bsp_sd_mounted();
    settings_load(&s_settings);
    ride_config_t cfg = ride_cfg();
    ride_init(&s_ride, &cfg);
    ble_mgr_set_user(settings_user(&s_settings)->id);  // before ble_mgr_start
    recorder_init();
    recorder_recover();
    xTaskCreatePinnedToCore(task, "control", 6144, NULL, 5, NULL, 1);
}

void app_get_view(ride_view_t *v, app_status_t *st)
{
    lock();
    *v = s_view;
    *st = s_status;
    unlock();
}

void app_post_action(action_t a)
{
    evt_t e = {.type = EVT_ACTION, .action = (uint8_t)a};
    evbus_post(&e);
}

void app_web_start(void)
{
    lock();
    s_web_request = true;  // the control task starts it if no ride is running or starting
    unlock();
}

void app_web_start_boot(void)
{
    lock();
    s_web_boot = true;
    unlock();
}

void app_web_stop(void)
{
    lock();
    s_web_off = true;
    unlock();
}

static void ramp_test(workout_t *w)
{
    const user_t *u = settings_user(&s_settings);
    workout_ramp_test(w, u->ftp_w, u->weight_kg, u->max_erg_w < RIDE_ERG_CAP_W ? u->max_erg_w : RIDE_ERG_CAP_W);
}

bool app_read_workout(const char *path, workout_t *w)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    char *xml = malloc(ZWO_MAX_BYTES);
    size_t n = xml ? fread(xml, 1, ZWO_MAX_BYTES, f) : 0;
    fclose(f);
    bool ok = xml && zwo_parse(xml, n, w);
    free(xml);
    if (ok && w->name[0] == 0) {
        const char *base = strrchr(path, '/');
        snprintf(w->name, sizeof(w->name), "%s", base ? base + 1 : path);
    }
    if (ok && w->ramp_test) {
        lock();
        ramp_test(w);  // the device's own steps for this rider, as the ride will have them
        unlock();
    }
    return ok;
}

void app_ramp_test(workout_t *w)
{
    w->name[0] = 0;
    lock();
    ramp_test(w);
    unlock();
}

bool app_start_workout_mem(const workout_t *w)
{
    lock();
    bool ok = (w->n > 0 || w->ramp_test) && s_ride.state == RIDE_IDLE;
    if (ok) {
        s_wo = *w;
        if (s_wo.ramp_test) {
            ramp_test(&s_wo);  // targets for the current FTP, weight and Max ERG
        }
    }
    unlock();
    if (ok) {
        app_post_action(ACT_START_WORKOUT);
    }
    return ok;
}

bool app_start_workout(const char *path)
{
    workout_t *w = malloc(sizeof(*w));
    bool ok = w && app_read_workout(path, w) && app_start_workout_mem(w);
    free(w);
    return ok;
}

const workout_t *app_workout(void) { return &s_wo; }

bool app_read_route(const char *path, route_t *r)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    route_parser_t p;
    route_parse_begin(&p, r);
    char line[96];
    size_t bytes = 0;
    bool ok = true;
    while (ok && fgets(line, sizeof(line), f)) {
        bytes += strlen(line);
        line[strcspn(line, "\n")] = 0;
        ok = bytes <= ROUTE_MAX_BYTES && route_parse_line(&p, line);
    }
    fclose(f);
    ok = ok && route_parse_end(&p);
    if (ok && r->name[0] == 0) {
        const char *base = strrchr(path, '/');
        snprintf(r->name, sizeof(r->name), "%.*s", (int)strcspn(base ? base + 1 : path, "."), base ? base + 1 : path);
    }
    return ok;
}

bool app_start_route_mem(const route_t *r)
{
    lock();
    bool ok = route_length_m(r) > 0 && s_ride.state == RIDE_IDLE;
    if (ok) {
        s_route = *r;
    }
    unlock();
    if (ok) {
        app_post_action(ACT_START_ROUTE);
    }
    return ok;
}

uint32_t app_tour_m(const char *route_name, const char *tour_start)
{
    char user[sizeof(s_settings.users[0].id)];
    lock();
    snprintf(user, sizeof(user), "%s", settings_user(&s_settings)->id);
    unlock();
    return recorder_tour_m(user, route_name, tour_start);
}

const route_t *app_route(void) { return s_ride.route; }

void app_get_settings(settings_t *s)
{
    lock();
    *s = s_settings;
    unlock();
}

static void apply_settings(void)
{
    if (s_ride.state == RIDE_IDLE) {
        ride_config_t cfg = ride_cfg();
        ride_init(&s_ride, &cfg);
    }
    settings_save(&s_settings);
}

bool app_edit_user(const user_t *u)
{
    bool ok = u->ftp_w >= RIDE_FTP_MIN && u->ftp_w <= RIDE_FTP_MAX && u->max_erg_w >= 100 &&
              u->max_erg_w <= RIDE_ERG_CAP_W && u->weight_kg >= 30 && u->weight_kg <= 200 && u->max_hr >= 100 &&
              u->max_hr <= 230 && settings_valid_name(u->name);
    lock();
    int idx = settings_find_user(&s_settings, u->id);
    ok = ok && s_ride.state == RIDE_IDLE && idx >= 0;
    if (ok) {
        user_t *cur = &s_settings.users[idx];
        if (u->max_hr != cur->max_hr && idx == s_settings.user) {
            s_status.max_hr_suggest = 0;
        }
        if (u->ftp_w != cur->ftp_w) {
            cur->ftp_known = true;  // entered by hand
            if (idx == s_settings.user) {
                s_status.ftp_suggest_w = 0;
                s_status.ftp_prev_w = 0;
            }
        }
        memcpy(cur->name, u->name, sizeof(cur->name));
        cur->ftp_w = u->ftp_w;
        cur->max_erg_w = u->max_erg_w;
        cur->weight_kg = u->weight_kg;
        cur->max_hr = u->max_hr;
        apply_settings();
    }
    unlock();
    return ok;
}

void app_accept_ftp(void)
{
    lock();
    if (s_ride.state != RIDE_RUNNING && s_ride.state != RIDE_PAUSED && s_status.ftp_suggest_w) {
        settings_user(&s_settings)->ftp_w = s_status.ftp_suggest_w;
        settings_user(&s_settings)->ftp_known = true;
        s_status.ftp_suggest_w = 0;
        apply_settings();
    }
    unlock();
}

void app_accept_max_hr(void)
{
    lock();
    if (s_ride.state != RIDE_RUNNING && s_ride.state != RIDE_PAUSED && s_status.max_hr_suggest) {
        settings_user(&s_settings)->max_hr = s_status.max_hr_suggest;
        s_status.max_hr_suggest = 0;
        apply_settings();
    }
    unlock();
}

void app_keep_old_ftp(void)
{
    lock();
    if (s_ride.state != RIDE_RUNNING && s_ride.state != RIDE_PAUSED && s_status.ftp_prev_w) {
        settings_user(&s_settings)->ftp_w = s_status.ftp_prev_w;
        settings_user(&s_settings)->ftp_known = s_status.ftp_prev_known;
        s_status.ftp_prev_w = 0;
        apply_settings();
    }
    unlock();
}

bool app_set_gears(const gear_table_t *g)
{
    lock();
    bool ok = s_ride.state == RIDE_IDLE;
    if (ok) {
        s_settings.gears = *g;
        ride_config_t cfg = ride_cfg();
        ride_init(&s_ride, &cfg);
        ok = settings_save_gears(&s_settings);
    }
    unlock();
    return ok;
}

bool app_set_tz(const char *posix)
{
    lock();
    bool ok = s_ride.state == RIDE_IDLE && tz_valid(posix);
    if (ok && strcmp(posix, s_settings.tz) != 0) {
        snprintf(s_settings.tz, sizeof(s_settings.tz), "%s", posix);
        settings_save(&s_settings);
    }
    unlock();
    return ok;
}

// Called with the lock held, after s_settings.user changed
static void user_changed(void)
{
    s_status.ftp_suggest_w = 0;
    s_status.ftp_prev_w = 0;  // "Keep" would write the old FTP onto another rider
    s_status.max_hr_suggest = 0;
    apply_settings();
    ble_mgr_set_user(settings_user(&s_settings)->id);  // reconnects to this user's HR strap
}

bool app_select_user(const char *id)
{
    lock();
    int idx = settings_find_user(&s_settings, id);
    bool ok = s_ride.state == RIDE_IDLE && idx >= 0;
    if (ok && idx != s_settings.user) {
        s_settings.user = (uint8_t)idx;
        user_changed();
    }
    unlock();
    return ok;
}

bool app_add_user(const char *name)
{
    lock();
    bool ok = s_ride.state == RIDE_IDLE && settings_add_user(&s_settings, name);
    if (ok) {
        user_changed();
    }
    unlock();
    return ok;
}

bool app_delete_user(const char *id)
{
    lock();
    char active[sizeof(s_settings.users[0].id)];
    memcpy(active, settings_user(&s_settings)->id, sizeof(active));
    bool ok = s_ride.state == RIDE_IDLE && settings_delete_user(&s_settings, settings_find_user(&s_settings, id));
    if (ok && strcmp(active, settings_user(&s_settings)->id) != 0) {
        user_changed();
    } else if (ok) {
        apply_settings();
    }
    unlock();
    return ok;
}
