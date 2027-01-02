// Screenshot tool: compiles the firmware's UI (main/ui.c) against host LVGL,
// feeds it fixed example states and writes one BMP per screen into argv[1].
// The app/web functions ui.c calls are faked here; the screens are the real ones.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../main/ui.c"

// ---- Fake app state -------------------------------------------------------------

static ride_view_t g_view;
static app_status_t g_status;
static settings_t g_settings;
static bool g_web_on;

void app_get_view(ride_view_t *v, app_status_t *st)
{
    *v = g_view;
    *st = g_status;
}
void app_get_settings(settings_t *s) { *s = g_settings; }
void app_post_action(action_t a) {}
bool app_start_workout(const char *path) { return true; }
bool app_start_workout_mem(const workout_t *w) { return true; }
bool app_start_route_mem(const route_t *r) { return true; }
uint32_t app_tour_m(const char *route_name, const char *tour_start) { return 212400; }
static route_t g_route;
static const route_t *g_route_on;  // the ride's route
const route_t *app_route(void) { return g_route_on; }
bool app_read_route(const char *path, route_t *r)
{
    FILE *f = fopen(path, "r");
    route_parser_t p;
    route_parse_begin(&p, r);
    char line[96];
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        route_parse_line(&p, line);
    }
    if (f) {
        fclose(f);
    }
    return route_parse_end(&p);
}
void app_ramp_test(workout_t *w)
{
    const user_t *u = &g_settings.users[g_settings.user];
    w->name[0] = 0;
    workout_ramp_test(w, u->ftp_w, u->weight_kg, u->max_erg_w);
}

bool app_read_workout(const char *path, workout_t *w)
{
    static char xml[ZWO_MAX_BYTES];
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(xml, 1, sizeof(xml), f) : 0;
    if (f) {
        fclose(f);
    }
    return n > 0 && zwo_parse(xml, n, w);
}

static workout_t g_wo;
const workout_t *app_workout(void) { return &g_wo; }
void app_web_start(void) {}
bool app_edit_user(const user_t *u) { return true; }
void app_accept_ftp(void) {}
void app_keep_old_ftp(void) {}
void app_accept_max_hr(void) {}
bool app_select_user(const char *id) { return true; }
bool app_add_user(const char *name) { return true; }
bool app_delete_user(const char *id) { return true; }
bool app_set_tz(const char *posix) { return true; }
bool app_set_gears(const gear_table_t *g)
{
    g_settings.gears = *g;
    return true;
}
bool settings_valid_name(const char *name) { return true; }

void app_web_stop(void) {}
bool web_running(void) { return g_web_on; }
bool web_ota_allowed(void) { return false; }
void web_allow_ota(void) {}
static bool g_upd_on;
static web_update_t g_upd;
bool web_update(web_update_t *u)
{
    *u = g_upd;
    return g_upd_on;
}
static web_link_t g_link = WEB_LINK_JOINED;
static int g_bars = 3;
web_link_t web_link(int *bars)
{
    *bars = g_link == WEB_LINK_JOINED ? g_bars : 0;
    return g_link;
}
void web_status(char *buf, size_t size)
{
    snprintf(buf, size, g_web_on ? "http://trainer.local/\nhttp://192.168.1.42/" : "Wi-Fi off");
}

static void add_user(const char *id, const char *name, uint16_t ftp, uint8_t kg, uint8_t hr)
{
    user_t *u = &g_settings.users[g_settings.n_users++];
    snprintf(u->id, sizeof(u->id), "%s", id);
    snprintf(u->name, sizeof(u->name), "%s", name);
    u->ftp_w = ftp;
    u->ftp_known = true;
    u->max_erg_w = 600;
    u->weight_kg = kg;
    u->max_hr = hr;
}

// ---- Rendering --------------------------------------------------------------------

static uint16_t s_fb[BSP_LCD_W * BSP_LCD_H];
static uint8_t s_draw[BSP_LCD_W * BSP_LCD_H * 2];
static const char *s_out;

static uint32_t tick(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *p = (const uint16_t *)px;
    for (int y = a->y1; y <= a->y2; y++) {
        for (int x = a->x1; x <= a->x2; x++) {
            s_fb[y * BSP_LCD_W + x] = *p++;
        }
    }
    lv_display_flush_ready(d);
}

// 24-bit BMP (shots.sh converts to PNG)
static void save(const char *name)
{
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.bmp", s_out, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return;
    }
    const int w = BSP_LCD_W, h = BSP_LCD_H, row = w * 3, size = 54 + row * h;
    uint8_t hdr[54] = {'B', 'M'};
    memcpy(hdr + 2, &size, 4);
    hdr[10] = 54;
    hdr[14] = 40;
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    hdr[26] = 1;
    hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            uint16_t c = s_fb[y * w + x];
            uint8_t bgr[3] = {(uint8_t)((c & 0x1F) << 3), (uint8_t)((c >> 5 & 0x3F) << 2), (uint8_t)((c >> 11) << 3)};
            fwrite(bgr, 1, 3, f);
        }
    }
    fclose(f);
    printf("%s\n", path);
}

// ---- Example states ---------------------------------------------------------------

static void ride_common(void)
{
    memset(&g_view, 0, sizeof(g_view));
    g_view.state = RIDE_RUNNING;
    g_view.timer_s = 1534;
    g_view.cadence_rpm10 = 912;
    g_view.speed_kmh100 = 3240;
    g_view.hr_bpm = 148;
    g_view.gears = 24;
    g_view.intensity = 100;
    g_view.sum = (metrics_summary_t){.avg_w = 212, .np_w = 224, .kj = 325, .distance_m = 14260};
    g_view.zone = 3;
    g_view.zone_s = 412;
    g_view.hr_zone = 2;
    g_view.hr_zone_s = 655;
    g_view.hr_goal_zone = -1;
}

int main(int argc, char **argv)
{
    s_out = argc > 1 ? argv[1] : ".";
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *disp = lv_display_create(BSP_LCD_W, BSP_LCD_H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, s_draw, NULL, sizeof(s_draw), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, flush);
    build_all(disp);  // same theme and screens as ui_start()

    vshift_default(&g_settings.gears);
    add_user("u1", "Sam", 250, 75, 185);
    add_user("u3", "Anna", 190, 62, 178);
    snprintf(g_settings.tz, sizeof(g_settings.tz), "%s", "CET-1CEST,M3.5.0,M10.5.0/3");
    g_status = (app_status_t){.trainer = true, .hr = true, .controller = true, .receivers = 1, .clock_ok = true, .sd_ok = true};

    // The web app's plan files: Sam's today and tomorrow, Anna's today (only Sam's today is listed)
    char today[11], plan[3][160];
    today_key(&g_settings, today);
    time_t tomorrow = time(NULL) + 86400 + tz_offset(g_settings.tz, (uint32_t)time(NULL));
    char day2[11];
    strftime(day2, sizeof(day2), "%Y-%m-%d", gmtime(&tomorrow));
    snprintf(plan[0], sizeof(plan[0]), BSP_SD_MOUNT "/workouts/Plan %s Sam - Sweet spot.zwo", today);
    snprintf(plan[1], sizeof(plan[1]), BSP_SD_MOUNT "/workouts/Plan %s Sam - Endurance.zwo", day2);
    snprintf(plan[2], sizeof(plan[2]), BSP_SD_MOUNT "/workouts/Plan %s Anna - VO2max.zwo", today);
    for (int i = 0; i < 3; i++) {
        static char xml[ZWO_MAX_BYTES];
        FILE *in = fopen(BSP_SD_MOUNT "/workouts/sweet_spot_3x10.zwo", "rb"), *out = fopen(plan[i], "wb");
        size_t len = in ? fread(xml, 1, sizeof(xml), in) : 0;
        if (out) {
            fwrite(xml, 1, len, out);
            fclose(out);
        }
        if (in) {
            fclose(in);
        }
    }
    // Sam's week so far: rides on Monday, Wednesday and yesterday (summary.csv, as the recorder writes it)
    mkdir(BSP_SD_MOUNT "/rides", 0755);
    mkdir(BSP_SD_MOUNT "/rides/u1", 0755);
    FILE *sum = fopen(BSP_SD_MOUNT "/rides/u1/summary.csv", "w");
    if (sum) {
        fputs(CSV_SUMMARY_HEADER, sum);
        time_t now = time(NULL);
        int64_t day = ((int64_t)now + tz_offset(g_settings.tz, (uint32_t)now)) / 86400, wd = (day + 3) % 7;
        static const struct { int back; uint32_t tss10; } r[] = {{1, 612}, {3, 784}, {5, 525}};
        for (int i = 0; i < 3; i++) {
            if (r[i].back > wd) {
                continue;  // early in the week: only the days so far
            }
            metrics_summary_t m = {.duration_s = 3600, .tss10 = r[i].tss10};
            char row[256], id[16];
            uint32_t start = (uint32_t)((day - r[i].back) * 86400 + 16 * 3600);
            csv_ride_id(id, start);
            csv_format_summary(row, sizeof(row), id, start, "Endurance", 250, &m, "dev", 75, 185);
            fputs(row, sum);
        }
        fclose(sum);
    }
    go(scr_home);
    refresh(NULL);
    save("home");

    g_status = (app_status_t){.sd_ok = true};  // first start: nothing paired, clock not set
    g_settings.users[0].ftp_known = false;    // and no FTP test yet
    g_link = WEB_LINK_CONNECTING;
    refresh(NULL);
    save("home-first-start");
    g_link = WEB_LINK_JOINED;
    g_settings.users[0].ftp_known = true;
    g_status = (app_status_t){.trainer = true, .hr = true, .controller = true, .receivers = 1, .clock_ok = true, .sd_ok = true};

    open_users(NULL);
    save("riders");

    open_name(true);
    lv_textarea_set_text(name_ta, "Anna");
    save("rider-name");

    open_workouts(NULL);
    save("workouts");
    on_plan_more(NULL);
    save("workouts-plan-days");
    s_plan_more = false;

    open_adapt(NULL);
    save("adaptive-setup");

    open_preview(BSP_SD_MOUNT "/workouts/sweet_spot_3x10.zwo");
    save("workout-preview");

    open_ramp_test(NULL);
    save("ftp-test-preview");

    open_settings(NULL);
    save("settings");

    open_gears(NULL);
    save("gears");

    g_web_on = true;
    open_wifi(NULL);
    save("wifi");

    ride_common();
    g_view.mode = MODE_ERG;  // free ride: the rider's own target, set with the shift buttons
    g_view.free_erg = true;
    g_view.power_w = 172;
    g_view.target_w = 170;
    refresh(NULL);
    save("ride-free");
    g_view.free_erg = false;

    ride_common();
    g_view.mode = MODE_ERG;
    g_view.power_w = 247;
    g_view.target_w = 250;
    g_view.cadence_target = 90;
    app_read_workout(BSP_SD_MOUNT "/workouts/sweet_spot_3x10.zwo", &g_wo);
    g_view.has_workout = true;
    g_view.seg_idx = 3;
    g_view.seg_count = g_wo.n;
    g_view.seg_left_s = 412;
    refresh(NULL);
    save("ride-workout");

    // An interval just ended
    g_view.last_blk = (ride_last_block_t){.kind = BLOCK_INTERVAL, .no = 3, .s = 600, .avg_w = 251, .avg_hr = 156};
    refresh(NULL);
    save("ride-interval-done");
    g_view.last_blk.kind = BLOCK_NONE;

    g_view.state = RIDE_PAUSED;
    refresh(NULL);
    save("ride-paused");

    g_view.auto_paused = true;
    refresh(NULL);
    save("ride-auto-paused");
    g_view.auto_paused = false;

    // Route ride, 3.1 km into the sample climb
    open_route_preview(BSP_SD_MOUNT "/workouts/Sample climb.route");
    save("route-preview");
    app_read_route(BSP_SD_MOUNT "/workouts/Sample climb.route", &g_route);
    g_route_on = &g_route;
    ride_common();
    g_view.mode = MODE_FREE;
    g_view.power_w = 262;
    g_view.gear = 9;
    g_view.route = true;
    g_view.route_len_m = route_length_m(&g_route);
    g_view.route_dist_m = 3120;
    g_view.base_grade = route_grade(&g_route, 3120);
    g_view.grade = g_view.base_grade - 40;
    g_view.race = true;
    g_view.race_gap_s = 14;
    refresh(NULL);
    save("ride-route");

    // A tour of 612 km in stages, 212 km ridden before today
    char path[128];
    snprintf(path, sizeof(path), "%s/tour.route", s_out);
    FILE *f = fopen(path, "w");
    fprintf(f, "JustRide route 1\nname=Berlin - Munich\nstep_m=50\ntour=2026-12-30T10:00:00Z\n");
    for (int i = 0; i <= 612000 / 50; i++) {
        double x = i * 0.05;  // km
        fprintf(f, "%d\n", (int)(100 * (60 + 0.75 * x + 130 * sin(x / 31) * sin(x / 31) + 25 * sin(x / 1.9) + 9 * sin(x / 0.5))));
    }
    fclose(f);
    open_route_preview(path);
    save("tour-preview");
    app_read_route(path, &g_route);
    g_view.tour = true;
    g_view.race = false;
    g_view.route_len_m = route_length_m(&g_route);
    g_view.route_dist_m = 212400 + 18300;
    g_view.sum.distance_m = 18300;
    g_view.base_grade = route_grade(&g_route, g_view.route_dist_m);
    g_view.grade = g_view.base_grade - 40;
    refresh(NULL);
    save("ride-tour");
    g_route_on = NULL;

    // Zone ride, HR zone 2: HR above it (orange), the target was lowered
    open_adapt(NULL);
    on_adapt_next(NULL);
    g_wo = s_preview;
    ride_common();
    g_view.mode = MODE_ERG;
    g_view.power_w = 156;
    g_view.target_w = 155;
    g_view.has_workout = true;
    g_view.seg_idx = 1;
    g_view.seg_count = g_wo.n;
    g_view.seg_left_s = 1712;
    g_view.adaptive = true;
    g_view.hr_lo = 111;
    g_view.hr_hi = 130;
    g_view.hr_goal_zone = 1;
    g_view.hr_bpm = 134;
    g_view.hr_cue = 1;
    refresh(NULL);
    save("ride-adaptive");

    // FTP ramp test, step 9
    app_ramp_test(&g_wo);
    ride_common();
    g_view.mode = MODE_ERG;
    g_view.power_w = 278;
    g_view.target_w = 275;
    g_view.cadence_rpm10 = 880;
    g_view.has_workout = true;
    g_view.seg_idx = g_wo.ramp_first + 8;
    g_view.seg_count = g_wo.n;
    g_view.seg_left_s = 34;
    g_view.ramp_test = true;
    g_view.ramp_step = 9;
    refresh(NULL);
    save("ride-ftp-test");

    memset(&g_view, 0, sizeof(g_view));
    g_view.state = RIDE_DONE;
    g_view.sum = (metrics_summary_t){.duration_s = 3725, .avg_w = 214, .np_w = 236, .max_w = 612, .tss10 = 905, .if_1000 = 944,
                                     .kj = 797, .avg_hr = 151, .distance_m = 33420};
    g_status.saved = true;
    g_status.ftp_suggest_w = 262;
    g_status.max_hr_suggest = 191;
    refresh(NULL);
    save("summary");
    g_status.max_hr_suggest = 0;

    g_view.sum = (metrics_summary_t){.duration_s = 1342, .avg_w = 178, .np_w = 214, .max_w = 341, .tss10 = 189, .if_1000 = 856,
                                     .kj = 239, .avg_hr = 158, .distance_m = 10870};
    g_status.ftp_test = true;
    g_status.ftp_test_60s_w = 316;
    g_status.ftp_test_w = 237;
    g_status.ftp_suggest_w = 0;
    g_status.ftp_prev_w = 200;
    refresh(NULL);
    save("summary-ftp-test");

    // A route, faster than the best earlier ride on it
    g_status.ftp_test = false;
    g_status.ftp_prev_w = 0;
    g_view.route = true;
    g_view.route_done = true;
    g_view.race = true;
    g_view.race_gap_s = 23;
    refresh(NULL);
    save("summary-route");
    g_view.race = false;
    g_view.route_done = false;
    g_view.tour = true;
    g_view.route_len_m = 612000;
    g_view.route_dist_m = 212400 + 33420;
    refresh(NULL);
    save("summary-tour");

    // Start pressed while the NAS pulls a ride file: it finishes first
    g_view = (ride_view_t){.state = RIDE_IDLE};
    g_status.start_wait = true;
    g_status.xfer_done = 1450 * 1024;
    g_status.xfer_total = 2300 * 1024;
    refresh(NULL);
    save("start-wait");
    g_status.start_wait = false;
    refresh(NULL);

    // A firmware upload from the web app: progress, then how it ended
    g_upd_on = true;
    g_upd = (web_update_t){.kind = WEB_UPD_FIRMWARE, .state = WEB_UPD_RUNNING, .done = 1300 * 1024, .total = 2100 * 1024};
    refresh(NULL);
    save("update-firmware");
    g_upd.state = WEB_UPD_DONE;
    g_upd.done = g_upd.total;
    refresh(NULL);
    save("update-firmware-done");
    g_upd = (web_update_t){.kind = WEB_UPD_FIRMWARE, .state = WEB_UPD_FAILED, .done = 0, .total = 2100 * 1024};
    snprintf(g_upd.err, sizeof(g_upd.err), "not a JustRide firmware");
    refresh(NULL);
    save("update-firmware-failed");
    g_upd = (web_update_t){.kind = WEB_UPD_WEBAPP, .state = WEB_UPD_RUNNING, .done = 40 * 1024, .total = 96 * 1024, .files = 6};
    refresh(NULL);
    save("update-webapp");
    g_upd_on = false;
    refresh(NULL);

    for (int i = 0; i < 3; i++) {
        remove(plan[i]);
    }
    remove(BSP_SD_MOUNT "/rides/u1/summary.csv");
    rmdir(BSP_SD_MOUNT "/rides/u1");
    rmdir(BSP_SD_MOUNT "/rides");
    return 0;
}
