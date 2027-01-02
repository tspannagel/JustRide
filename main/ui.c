// Touch UI: home, riders, workouts, settings, Wi-Fi, ride, summary. LVGL 9.
// Everything here runs in the LVGL task; ride state comes from app_get_view().
// Look ("Instrument", same as the web app): black ground, solid grey surfaces without borders,
// colour only for data (metrics, zones, status), the primary action white with black text.

#include "ui.h"

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "app.h"
#include "ble_mgr.h"
#include "bsp.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "input_map.h"
#include "rec_csv.h"
#include "tz.h"
#include "web.h"

static const char *TAG = "ui";

#define WORKOUT_DIR BSP_SD_MOUNT "/workouts"
#define MAX_LIST 40
#define UI_DRAW_LINES 48 // LVGL draw buffer height (two buffers in PSRAM)
#define PAD 12
#define GAP 10

// Palette (the web app's www/stats/style.css tokens, greys rounded for the panel)
// No gradients: RGB565 has too few dark steps, they band. Greys are multiples of 8 so red,
// green and blue stay equal in RGB565 (green has one bit more: #1C1C1E turns greenish).
#define C_BG 0x000000
#define C_CARD 0x202020      // surfaces: cards and buttons, no borders
#define C_BTN 0x202020
#define C_RAISED 0x303030    // a button on a card
#define C_LINE 0x303030      // hairline above a value
#define C_TEXT 0xFFFFFF
#define C_MUTED 0x909090
#define C_DIM 0x484848       // off / not connected
#define C_ACCENT 0xFFFFFF    // primary action: white, black text
#define C_ACCENT_INK 0x000000
#define C_FOCUS 0x0A84FF     // controller highlight (and the LVGL theme's widgets)
#define C_OK 0x30D158
#define C_WARN 0xFF9F0A
#define C_DANGER 0xFF453A
#define C_DANGER_BG 0x2A1110 // hold-to buttons: dark red, red text
#define C_DANGER_TEXT 0xFF6961
#define C_POWER 0xFFB340     // metrics
#define C_HR 0xFF375F
#define C_CAD 0x40C8E0
#define C_SPEED 0x409CFF     // speed and distance
#define C_LOAD 0x30D158      // TSS, IF
#define C_TIME 0xA8A8A8

// Montserrat Medium 100 px, only "-0123456789" (generated with lv_font_conv, see font_digits_100.c)
LV_FONT_DECLARE(font_digits_100);
// Font Awesome 5 glyphs at 18 px (font_icons_18.c); only these exist in it
LV_FONT_DECLARE(font_icons_18);
#define I_BOLT "\xEF\x83\xA7"
#define I_HEART "\xEF\x80\x84"
#define I_CADENCE "\xEF\x8B\xB1"
#define I_SPEED "\xEF\x8F\xBD"
#define I_TIME "\xEF\x8B\xB2"
#define I_ROAD "\xEF\x80\x98"
#define I_FIRE "\xEF\x81\xAD"
#define I_BARS "\xEF\x82\x80"
#define I_PERCENT "\xEF\x8A\x95"
#define I_LINE "\xEF\x88\x81"
#define I_BIKE "\xEF\x88\x86"
#define I_GAMEPAD "\xEF\x84\x9B"

static lv_style_t st_screen, st_card, st_btn, st_primary, st_danger, st_focus;

static lv_obj_t *scr_home, *scr_users, *scr_name, *scr_workouts, *scr_adapt, *scr_preview, *scr_settings, *scr_gears, *scr_wifi, *scr_ride,
    *scr_summary;

static lv_obj_t *home_user, *home_clock, *home_date, *home_dev[4], *home_dot[4], *home_wifi, *home_warn, *home_test;
static lv_obj_t *home_plan, *home_plan_when, *home_plan_meta, *home_plan_title, *home_week, *home_week_sum, *home_bar[7],
    *home_day[7];
static lv_obj_t *users_list, *users_msg;
static lv_obj_t *name_title, *name_ta;
static bool s_name_add;  // name screen: add a rider (true) or rename the active one
static lv_obj_t *wo_list, *wo_msg;
static lv_obj_t *pv_title, *pv_profile, *pv_val[4], *pv_cap[4], *pv_icon[4], *pv_note, *pv_msg, *pv_start;
EXT_RAM_BSS_ATTR static workout_t s_preview;  // workout shown on the preview screen (PSRAM)
EXT_RAM_BSS_ATTR static route_t s_route_pv;   // route shown there instead (s_pv_route)
static bool s_pv_route;
static bool s_pv_arrived;                     // ... a tour ridden to its end: nothing to start
static const char *s_preview_path;   // points into s_files; NULL: built in memory (adaptive ride, FTP test)
static lv_obj_t *s_preview_from;     // screen the preview's back button returns to
static lv_obj_t *ad_dur, *ad_power, *ad_hr, *ad_avg_label;
static struct {
    int min, watts, hr_zone;  // hr_zone 1..5 (% of max HR, metrics_hr_zone_pct), 0: no HR goal
    bool hold_avg;
} s_adapt;
static lv_obj_t *set_title, *set_ftp, *set_erg, *set_weight, *set_hr, *set_info;
static lv_obj_t *gr_real_cap, *gr_front, *gr_rear, *gr_n, *gr_low, *gr_high, *gr_note;
static lv_obj_t *wifi_status, *wifi_btn, *wifi_btn_label, *wifi_ota_btn, *wifi_ota_label, *wifi_tz, *wifi_time;
static lv_obj_t *r_profile;
static lv_obj_t *r_time, *r_info, *r_power_card, *r_power_cap, *r_power, *r_target, *r_cad, *r_hr, *r_hr_cap, *r_speed,
    *r_stats;
static lv_obj_t *r_pause_label, *r_grade_minus, *r_grade_plus, *r_skip;
static lv_obj_t *sum_saved, *sum_note, *sum_val[9], *sum_ftp_btn, *sum_ftp_label, *sum_hr_btn, *sum_hr_label;

// The files behind the workout list, sorted: folder entries, so no stat() per file
typedef struct {
    char path[80];  // first: cmp_workout() and on_workout() take it as a string
    uint32_t size;
    int64_t mtime;
} wo_file_t;
EXT_RAM_BSS_ATTR static wo_file_t s_files[MAX_LIST];

// ---- Helpers ------------------------------------------------------------------

static lv_color_t rgb(uint32_t c) { return lv_color_hex(c); }

static void styles_init(void)
{
    lv_style_init(&st_screen);
    lv_style_set_bg_color(&st_screen, rgb(C_BG));
    lv_style_set_text_color(&st_screen, rgb(C_TEXT));
    lv_style_set_pad_all(&st_screen, PAD);
    lv_style_set_pad_row(&st_screen, GAP);

    lv_style_init(&st_card);
    lv_style_set_bg_color(&st_card, rgb(C_CARD));
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_radius(&st_card, 20);
    lv_style_set_pad_all(&st_card, 12);
    lv_style_set_pad_row(&st_card, 4);
    lv_style_set_pad_column(&st_card, 8);
    lv_style_set_border_width(&st_card, 0);

    lv_style_init(&st_btn);
    lv_style_set_bg_color(&st_btn, rgb(C_BTN));
    lv_style_set_radius(&st_btn, 14);
    lv_style_set_shadow_width(&st_btn, 0);
    lv_style_set_border_width(&st_btn, 0);
    lv_style_set_text_color(&st_btn, rgb(C_TEXT));

    lv_style_init(&st_primary);
    lv_style_set_bg_color(&st_primary, rgb(C_ACCENT));
    lv_style_set_text_color(&st_primary, rgb(C_ACCENT_INK));
    lv_style_set_border_width(&st_primary, 0);

    lv_style_init(&st_danger);
    lv_style_set_bg_color(&st_danger, rgb(C_DANGER_BG));
    lv_style_set_text_color(&st_danger, rgb(C_DANGER_TEXT));
    lv_style_set_border_width(&st_danger, 0);

    // Controller highlight (LV_STATE_FOCUS_KEY): blue fill plus outline, white text (also on a white primary)
    lv_style_init(&st_focus);
    lv_style_set_bg_color(&st_focus, rgb(C_FOCUS));
    lv_style_set_bg_opa(&st_focus, LV_OPA_COVER);
    lv_style_set_text_color(&st_focus, rgb(C_TEXT));
    lv_style_set_outline_color(&st_focus, rgb(C_TEXT));
    lv_style_set_outline_width(&st_focus, 3);
    lv_style_set_outline_pad(&st_focus, 3);
}

// Object flags for controller navigation
#define NAV_ITEM LV_OBJ_FLAG_USER_1   // can be highlighted and pressed with A
#define NAV_START LV_OBJ_FLAG_USER_2  // starts a ride: only a held A presses it

static void navigable(lv_obj_t *o)
{
    lv_obj_add_flag(o, NAV_ITEM);
    lv_obj_add_style(o, &st_focus, LV_STATE_FOCUS_KEY);
}

static lv_obj_t *screen(const char *title, bool back);

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_label_set_text(l, text);
    return l;
}

// Small upper-case label above a value
static lv_obj_t *caption(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *l = label(parent, &lv_font_montserrat_14, text);
    lv_obj_set_style_text_color(l, rgb(color), 0);
    lv_obj_set_style_text_letter_space(l, 1, 0);
    return l;
}

static lv_obj_t *muted(lv_obj_t *parent, const lv_font_t *font, const char *text)
{
    lv_obj_t *l = label(parent, font, text);
    lv_obj_set_style_text_color(l, rgb(C_MUTED), 0);
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, int w, int h, lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_add_style(b, &st_btn, 0);
    lv_obj_set_size(b, w, h);
    lv_obj_t *l = label(b, &lv_font_montserrat_20, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    navigable(b);
    return b;
}

static lv_obj_t *primary(lv_obj_t *b)
{
    lv_obj_add_style(b, &st_primary, 0);
    return b;
}

static lv_obj_t *danger(lv_obj_t *b)
{
    lv_obj_add_style(b, &st_danger, 0);
    return b;
}

// Fires only after a long press: for actions that must not happen by accident
static lv_obj_t *hold_button(lv_obj_t *parent, const char *text, int w, int h, lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = danger(button(parent, text, w, h, cb, data));
    lv_obj_remove_event_cb(b, cb);
    lv_obj_add_event_cb(b, cb, LV_EVENT_LONG_PRESSED, data);
    return b;
}

static lv_obj_t *grow(lv_obj_t *o)
{
    lv_obj_set_flex_grow(o, 1);
    return o;
}

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_column(o, GAP, 0);
    lv_obj_set_style_pad_row(o, 4, 0);
    return o;
}

// Children side by side, vertically centred
static lv_obj_t *row(lv_obj_t *parent)
{
    lv_obj_t *r = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

static lv_obj_t *card(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *c = box(parent, flow);
    lv_obj_add_style(c, &st_card, 0);
    return c;
}

// Icon + caption in one colour; returns the caption label
static lv_obj_t *icon_caption(lv_obj_t *parent, const char *icon, const char *name, uint32_t color)
{
    lv_obj_t *r = row(parent);
    lv_obj_set_size(r, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_column(r, 6, 0);
    lv_obj_t *i = label(r, &font_icons_18, icon);
    lv_obj_set_style_text_color(i, rgb(color), 0);
    return caption(r, name, color);
}

// Card with an icon, a coloured caption and a value + unit: returns the value label
static lv_obj_t *metric_font(lv_obj_t *parent, const char *icon, const char *name, uint32_t color, const char *unit,
                             const lv_font_t *font)
{
    // A flat cell: hairline on top, coloured icon + caption, white value (no box around it)
    lv_obj_t *c = grow(box(parent, LV_FLEX_FLOW_COLUMN));
    lv_obj_set_width(c, 0);  // with grow: equal widths
    lv_obj_set_style_border_side(c, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, rgb(C_LINE), 0);
    lv_obj_set_style_pad_top(c, 8, 0);
    lv_obj_set_style_pad_row(c, 2, 0);
    icon_caption(c, icon, name, color);
    lv_obj_t *r = row(c);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(r, 4, 0);
    lv_obj_t *v = label(r, font, "-");
    if (unit) {
        lv_obj_set_style_pad_bottom(muted(r, &lv_font_montserrat_14, unit), 4, 0);
    }
    return v;
}

static lv_obj_t *metric(lv_obj_t *parent, const char *icon, const char *name, uint32_t color, const char *unit)
{
    return metric_font(parent, icon, name, color, unit, &lv_font_montserrat_28);
}

// ---- Workout profile ------------------------------------------------------------

// Zone colours by % of FTP, same zones and colours as the web app; the last one is
// for free-ride parts in the workout list
static const uint32_t ZONE_RGB[8] = {C_MUTED, 0x0A84FF, 0x30D158, 0xFFD60A, 0xFF9F0A, 0xFF453A, 0xFFFFFF, C_DIM};
#define ZONE_FREE 7

static uint8_t zone_of(uint16_t pm)
{
    return pm < 550 ? 0 : pm < 750 ? 1 : pm < 900 ? 2 : pm < 1050 ? 3 : pm < 1200 ? 4 : pm < 1500 ? 5 : 6;
}

static uint32_t zone_color(uint16_t pm) { return ZONE_RGB[zone_of(pm)]; }

typedef struct {
    const workout_t *w;
    int32_t pos_s;  // workout time to mark, < 0: none
    const route_t *route;  // instead of w: the route's elevation
    int32_t pos_m;         // distance to mark, < 0: none
    uint32_t from_m, to_m; // the part shown (to_m 0: all of it)
    int32_t lo, hi;        // lowest and highest point of that part (route_profile)
} profile_t;

static profile_t s_pv_prof, s_ride_prof;

#define TOUR_VIEW_M 30000  // the ride screen shows this much of a longer tour

// "412.3 km"
static void fmt_km(char *buf, size_t n, uint32_t m)
{
    snprintf(buf, n, "%lu.%lu km", (unsigned long)(m / 1000), (unsigned long)(m % 1000 / 100));
}

static void fill(lv_layer_t *layer, int x1, int y1, int x2, int y2, uint32_t color, lv_opa_t opa)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = rgb(color);
    d.bg_opa = opa;
    lv_area_t a = {x1, y1, x2, y2};
    lv_draw_rect(layer, &d, &a);
}

// Two box blurs: steps become a short S-curve, ramps stay straight
static void blur(const int16_t *in, int16_t *out, int n, int r)
{
    for (int x = 0; x < n; x++) {
        int32_t sum = 0;
        for (int k = x - r; k <= x + r; k++) {
            sum += in[k < 0 ? 0 : k >= n ? n - 1 : k];
        }
        out[x] = (int16_t)(sum / (2 * r + 1));
    }
}

// Gradient colours for routes, the web app's ramp: < 2, 4, 6, 8, 10 %, steeper
// (the zone colours from blue on)
static uint8_t grade_zone(int16_t g)
{
    return g < 200 ? 1 : g < 400 ? 2 : g < 600 ? 3 : g < 800 ? 4 : g < 1000 ? 5 : 6;
}

static uint32_t grade_color(int16_t g) { return ZONE_RGB[grade_zone(g)]; }

// The part from_m..to_m (to_m 0: all of it). Looks at its points (up to 20000) here, not on
// each redraw
static profile_t route_profile(const route_t *r, int32_t pos_m, uint32_t from_m, uint32_t to_m)
{
    uint32_t to = to_m ? to_m : route_length_m(r);
    int32_t lo = route_ele_cm(r, from_m), hi = lo;
    for (uint32_t i = from_m / r->step_m; i < r->n && i * r->step_m <= to; i++) {
        lo = r->ele_cm[i] < lo ? r->ele_cm[i] : lo;
        hi = r->ele_cm[i] > hi ? r->ele_cm[i] : hi;
    }
    return (profile_t){.route = r, .pos_m = pos_m, .from_m = from_m, .to_m = to_m, .lo = lo, .hi = hi};
}

// Column of the position marker: a profile is only redrawn when this changes
static int marker_x(int32_t pos, uint32_t total, int width)
{
    return pos < 0 || total == 0 ? -1 : (int)((uint64_t)((uint32_t)pos > total ? total : (uint32_t)pos) * width / total);
}

// A route's elevation, one column per pixel coloured by gradient; done part dimmed,
// marker at pos_m. Solid fills (no gradients on the dark surface: RGB565 bands).
static void draw_route(lv_obj_t *o, lv_layer_t *layer, const profile_t *p)
{
    const route_t *r = p->route;
    lv_area_t a;
    lv_obj_get_content_coords(o, &a);
    int width = lv_area_get_width(&a), height = lv_area_get_height(&a);
    uint32_t from = p->to_m ? p->from_m : 0, to = p->to_m ? p->to_m : route_length_m(r);
    if (width <= 0 || width > BSP_LCD_W || height <= 0 || to <= from) {
        return;
    }
    uint32_t len = to - from;
    int32_t lo = p->lo, hi = p->hi;
    int32_t range = hi - lo < 5000 ? 5000 : hi - lo;  // at least 50 m: flat routes stay flat
    int marker = marker_x(p->pos_m < 0 ? -1 : (uint32_t)p->pos_m < from ? 0 : p->pos_m - (int32_t)from, len, width);
    for (int x = 0; x < width; x++) {
        uint32_t d = from + (uint32_t)(((2ULL * x + 1) * len) / (2ULL * width));
        int y = a.y2 - (int)((int64_t)(route_ele_cm(r, d) - lo) * (height - 2) / range);
        bool done = x < marker;
        fill(layer, a.x1 + x, y, a.x1 + x, a.y2, grade_color(route_grade(r, d)), done ? LV_OPA_20 : LV_OPA_60);
        fill(layer, a.x1 + x, y, a.x1 + x, y + 1, C_TEXT, done ? LV_OPA_30 : LV_OPA_80);
    }
    if (marker >= 0) {
        fill(layer, a.x1 + marker - 1, a.y1, a.x1 + marker, a.y2, C_TEXT, LV_OPA_COVER);
    }
}

// The workout as one continuous curve, as in the web app: one column per pixel,
// softened at steps, zone colours blended at zone changes, fading towards the
// floor, with a light line along the top. Free segments are grey. Done part
// dimmed, marker at pos_s. Routes: draw_route.
static void draw_profile(lv_event_t *e)
{
    const profile_t *p = lv_event_get_user_data(e);
    if (p->route) {
        draw_route(lv_event_get_target_obj(e), lv_event_get_layer(e), p);
        return;
    }
    const workout_t *w = p->w;
    if (!w || w->total_s == 0) {
        return;
    }
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_content_coords(o, &a);
    int width = lv_area_get_width(&a), height = lv_area_get_height(&a);
    if (width <= 0 || width > BSP_LCD_W || height <= 0) {
        return;
    }
    static int16_t col[BSP_LCD_W], tmp[BSP_LCD_W], y[BSP_LCD_W];
    static uint8_t rgb3[3][BSP_LCD_W];
    int top = 1000;
    for (int x = 0; x < width; x++) {
        uint32_t t = (uint32_t)(((2ULL * x + 1) * w->total_s) / (2ULL * width));
        workout_pos_t pos;
        workout_at(w, t, &pos);
        col[x] = (int16_t)workout_profile_at(w, t);
        uint32_t c = pos.kind == SEG_FREE ? C_MUTED : zone_color((uint16_t)col[x]);
        rgb3[0][x] = c >> 16;
        rgb3[1][x] = c >> 8;
        rgb3[2][x] = c;
        top = col[x] > top ? col[x] : top;
    }
    top = top + top / 10;  // headroom
    int r = width >= 200 ? 2 : 1;
    blur(col, tmp, width, r);
    blur(tmp, col, width, r);
    for (int x = 0; x < width; x++) {
        y[x] = (int16_t)(a.y2 - col[x] * (height - 2) / top);
    }
    // Blend colours over a few pixels at zone changes
    for (int c = 0; c < 3; c++) {
        for (int x = 0; x < width; x++) {
            tmp[x] = rgb3[c][x];
        }
        blur(tmp, col, width, 3);
        for (int x = 0; x < width; x++) {
            rgb3[c][x] = (uint8_t)col[x];
        }
    }
    int marker = marker_x(p->pos_s, w->total_s, width);
    lv_draw_rect_dsc_t d;
    for (int x = 0; x < width; x++) {
        lv_color_t c = lv_color_make(rgb3[0][x], rgb3[1][x], rgb3[2][x]);
        lv_opa_t opa = x < marker ? LV_OPA_40 : LV_OPA_COVER;
        lv_draw_rect_dsc_init(&d);
        d.bg_opa = opa;
        d.bg_grad.dir = LV_GRAD_DIR_VER;
        d.bg_grad.stops_count = 2;
        // Fade by screen row, not per column: start at this column's share of the full fade
        lv_opa_t top_opa = (lv_opa_t)(LV_OPA_10 + (LV_OPA_90 - LV_OPA_10) * (a.y2 - y[x]) / height);
        d.bg_grad.stops[0] = (lv_grad_stop_t){.color = c, .opa = top_opa, .frac = 0};
        d.bg_grad.stops[1] = (lv_grad_stop_t){.color = c, .opa = LV_OPA_10, .frac = 255};
        lv_area_t col_a = {a.x1 + x, y[x], a.x1 + x, a.y2};
        lv_draw_rect(layer, &d, &col_a);
        // Top line, joined to the neighbour so steep steps have no holes
        int y1 = y[x], y2 = y[x] + 1;
        if (x > 0) {
            y1 = LV_MIN(y1, y[x - 1] + 1);
            y2 = LV_MAX(y2, y[x - 1]);
        }
        lv_draw_rect_dsc_init(&d);
        d.bg_color = lv_color_mix(lv_color_white(), c, 90);
        d.bg_opa = opa;
        col_a = (lv_area_t){a.x1 + x, y1, a.x1 + x, y2};
        lv_draw_rect(layer, &d, &col_a);
    }
    int ftp_y = a.y2 - 1000 * (height - 2) / top;  // 100 % FTP line
    fill(layer, a.x1, ftp_y, a.x2, ftp_y, C_TEXT, LV_OPA_20);
    if (marker >= 0) {
        fill(layer, a.x1 + marker - 1, a.y1, a.x1 + marker, a.y2, C_TEXT, LV_OPA_COVER);
    }
}

static lv_obj_t *profile(lv_obj_t *parent, profile_t *p, int h)
{
    lv_obj_t *o = card(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_height(o, h);
    lv_obj_set_style_pad_all(o, 6, 0);
    lv_obj_add_event_cb(o, draw_profile, LV_EVENT_DRAW_MAIN_END, p);
    return o;
}

static void fmt_time(char *buf, size_t n, uint32_t s)
{
    snprintf(buf, n, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
}

static void show(lv_obj_t *o, bool on)
{
    if (on) {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

// For everything the refresh timer calls four times a second. LVGL redraws a label or style that
// is set, also to the value it already has, and drawing into PSRAM is the CPU's biggest job.
static void set_text(lv_obj_t *l, const char *text)
{
    if (strcmp(lv_label_get_text(l), text) != 0) {
        lv_label_set_text(l, text);
    }
}

__attribute__((format(printf, 2, 3))) static void set_textf(lv_obj_t *l, const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    set_text(l, buf);
}

static void set_color(lv_obj_t *o, uint32_t c)
{
    if (!lv_color_eq(lv_obj_get_style_text_color(o, 0), rgb(c))) {
        lv_obj_set_style_text_color(o, rgb(c), 0);
    }
}

static void set_bg(lv_obj_t *o, uint32_t c, lv_part_t part)
{
    if (!lv_color_eq(lv_obj_get_style_bg_color(o, part), rgb(c))) {
        lv_obj_set_style_bg_color(o, rgb(c), part);
    }
}

static void nav_clear(void);

static void home_load(void);

static void go(lv_obj_t *scr)
{
    nav_clear();
    if (scr == scr_home) {
        home_load();  // rides or plan files may have changed meanwhile
    }
    lv_screen_load(scr);
}

static void on_back(lv_event_t *e) { go(scr_home); }

static void on_action(lv_event_t *e) { app_post_action((action_t)(intptr_t)lv_event_get_user_data(e)); }

// ---- Home ---------------------------------------------------------------------

static void open_users(lv_event_t *e);
static void open_workouts(lv_event_t *e);
static void open_settings(lv_event_t *e);
static void open_wifi(lv_event_t *e);
static void open_preview(const char *path);
static bool plan_file(const char *file, const settings_t *s, char date[11], const char **what);
static void load_ridden_plans(const settings_t *s);
static bool plan_ridden(const char *file);
static void today_key(const settings_t *s, char out[11]);
static void day_label(char *out, size_t n, const char *date, const char *today);
static void open_ramp_test(lv_event_t *e);

// Top bar: rider, clock, connections (trainer, HR strap, controller, re-broadcast receivers)
// and Wi-Fi. Below: the active rider's next plan session (the web app's plan files), this
// week's rides (summary.csv) and three tiles. home_load() reads the SD card: when home opens
// and when the rider or the day changes, never on the refresh tick.

static profile_t s_home_prof;
EXT_RAM_BSS_ATTR static workout_t s_home_wo;  // the next plan session (PSRAM)
static char s_home_path[80];                   // its file; empty: none
static char s_home_key[24];                    // rider id + local date the cards were loaded for
static bool s_week_ok;                         // week strip loaded (needs the clock)
static web_link_t s_wifi_link;
static int s_wifi_bars;

// Tile: icon top left, name bottom left
static lv_obj_t *tile(lv_obj_t *parent, const char *icon, const char *text, lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = grow(button(parent, "", 0, LV_PCT(100), cb, data));
    lv_obj_clean(b);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(b, 14, 0);
    lv_obj_set_style_radius(b, 20, 0);
    label(b, &lv_font_montserrat_20, icon);
    label(b, &lv_font_montserrat_20, text);
    return b;
}

// Connection icon with a status dot at its lower right
static void dev_icon(lv_obj_t *parent, const lv_font_t *font, const char *glyph, int i)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, 26, 26);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    home_dev[i] = label(o, font, glyph);
    lv_obj_center(home_dev[i]);
    home_dot[i] = lv_obj_create(o);
    lv_obj_remove_style_all(home_dot[i]);
    lv_obj_set_size(home_dot[i], 10, 10);
    lv_obj_set_style_radius(home_dot[i], LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(home_dot[i], LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(home_dot[i], 2, 0);
    lv_obj_set_style_border_color(home_dot[i], rgb(C_BG), 0);
    lv_obj_align(home_dot[i], LV_ALIGN_BOTTOM_RIGHT, 3, 3);
}

// Wi-Fi icon: three arcs and a dot. Joined: lit arcs = signal; own access point: all
// orange; connecting: the dot only; off: grey with a red slash.
static void draw_wifi(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2 + 8;
    int lit = s_wifi_link == WEB_LINK_JOINED ? s_wifi_bars : s_wifi_link == WEB_LINK_AP ? 3 : 0;
    uint32_t on = s_wifi_link == WEB_LINK_AP ? C_WARN : C_TEXT;
    for (int i = 0; i < 3; i++) {
        lv_draw_arc_dsc_t d;
        lv_draw_arc_dsc_init(&d);
        d.center.x = cx;
        d.center.y = cy;
        d.radius = (uint16_t)(8 + 6 * i);
        d.start_angle = 225;
        d.end_angle = 315;
        d.width = 3;
        d.rounded = 1;
        d.color = rgb(i < lit ? on : C_DIM);
        lv_draw_arc(layer, &d);
    }
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.bg_color = rgb(s_wifi_link == WEB_LINK_OFF ? C_DIM : on);
    dot.radius = LV_RADIUS_CIRCLE;
    lv_area_t da = {cx - 2, cy - 3, cx + 2, cy + 1};
    lv_draw_rect(layer, &dot, &da);
    if (s_wifi_link == WEB_LINK_OFF) {
        lv_draw_line_dsc_t l;
        lv_draw_line_dsc_init(&l);
        l.p1.x = cx - 12;
        l.p1.y = cy - 21;
        l.p2.x = cx + 12;
        l.p2.y = cy + 3;
        l.width = 3;
        l.round_start = l.round_end = 1;
        l.color = rgb(C_DANGER);
        lv_draw_line(layer, &l);
    }
}

static void on_home_start(lv_event_t *e)
{
    if (s_home_path[0] && !app_start_workout(s_home_path)) {
        ESP_LOGW(TAG, "could not start %s", s_home_path);
    }
}

static void on_home_preview(lv_event_t *e)
{
    if (s_home_path[0]) {
        open_preview(s_home_path);
        s_preview_from = scr_home;
    }
}

static void build_home(void)
{
    scr_home = screen(NULL, false);
    lv_obj_t *top = row(scr_home);
    lv_obj_t *u = button(top, "", LV_SIZE_CONTENT, 44, open_users, NULL);
    lv_obj_set_style_pad_hor(u, 16, 0);
    lv_obj_set_style_radius(u, 22, 0);
    home_user = lv_obj_get_child(u, 0);
    lv_label_set_long_mode(home_user, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(home_user, 130, 0);

    lv_obj_t *clk = grow(box(top, LV_FLEX_FLOW_COLUMN));
    lv_obj_set_flex_align(clk, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(clk, 0, 0);
    home_clock = label(clk, &lv_font_montserrat_20, "");
    home_date = muted(clk, &lv_font_montserrat_14, "");

    lv_obj_t *dev = row(top);
    lv_obj_set_size(dev, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_column(dev, 10, 0);
    dev_icon(dev, &font_icons_18, I_BIKE, 0);
    dev_icon(dev, &font_icons_18, I_HEART, 1);
    dev_icon(dev, &font_icons_18, I_GAMEPAD, 2);
    dev_icon(dev, &lv_font_montserrat_16, LV_SYMBOL_BLUETOOTH, 3);  // watch / bike computer receiving
    lv_obj_t *sep = lv_obj_create(top);
    lv_obj_remove_style_all(sep);
    lv_obj_set_size(sep, 1, 24);
    lv_obj_set_style_bg_color(sep, rgb(C_LINE), 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    home_wifi = button(top, "", 44, 44, open_wifi, NULL);
    lv_obj_clean(home_wifi);
    lv_obj_set_style_bg_opa(home_wifi, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(home_wifi, LV_OPA_COVER, LV_STATE_FOCUS_KEY);
    lv_obj_add_event_cb(home_wifi, draw_wifi, LV_EVENT_DRAW_MAIN_END, NULL);

    home_warn = label(scr_home, &lv_font_montserrat_16, "");
    lv_obj_set_style_text_color(home_warn, rgb(C_WARN), 0);
    // New riders: FTP is only a guess until the first test
    home_test = button(scr_home, LV_SYMBOL_CHARGE "  FTP not tested yet: take the ramp test", LV_PCT(100), 52, open_ramp_test, NULL);

    // Next plan session
    home_plan = card(scr_home, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(home_plan, 14, 0);
    lv_obj_set_style_pad_row(home_plan, 6, 0);
    lv_obj_t *h = row(home_plan);
    home_plan_when = grow(caption(h, "", C_MUTED));
    home_plan_meta = muted(h, &lv_font_montserrat_14, "");
    home_plan_title = label(home_plan, &lv_font_montserrat_20, "");
    lv_obj_set_width(home_plan_title, LV_PCT(100));
    lv_label_set_long_mode(home_plan_title, LV_LABEL_LONG_DOT);
    lv_obj_t *prof = profile(home_plan, &s_home_prof, 30);
    lv_obj_set_style_bg_opa(prof, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(prof, 0, 0);
    lv_obj_t *b = row(home_plan);
    lv_obj_add_flag(primary(grow(button(b, LV_SYMBOL_PLAY "  Start", 0, 48, on_home_start, NULL))), NAV_START);
    lv_obj_set_style_bg_color(button(b, "Preview", 116, 48, on_home_preview, NULL), rgb(C_RAISED), 0);

    // This week, Monday first: white = ridden (height = TSS), outline = planned, line = nothing
    home_week = card(scr_home, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(home_week, 14, 0);
    lv_obj_set_style_pad_row(home_week, 6, 0);
    h = row(home_week);
    grow(caption(h, "THIS WEEK", C_MUTED));
    home_week_sum = muted(h, &lv_font_montserrat_14, "");
    lv_obj_t *days = row(home_week);
    lv_obj_set_flex_align(days, LV_FLEX_ALIGN_SPACE_AROUND, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    static const char *const dn[7] = {"M", "T", "W", "T", "F", "S", "S"};
    for (int i = 0; i < 7; i++) {
        lv_obj_t *col = box(days, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(col, 28, 62);  // fixed: tallest bar 40 + gap + day letter
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        home_bar[i] = lv_obj_create(col);
        lv_obj_remove_style_all(home_bar[i]);
        lv_obj_set_size(home_bar[i], 20, 3);
        lv_obj_set_style_radius(home_bar[i], 4, 0);
        home_day[i] = label(col, &lv_font_montserrat_14, dn[i]);
    }

    lv_obj_t *t = grow(row(scr_home));  // tiles fill the rest of the screen
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(tile(t, LV_SYMBOL_PLAY, "Free ride", on_action, (void *)ACT_START_FREE), NAV_START);
    tile(t, LV_SYMBOL_LIST, "Workouts", open_workouts, NULL);
    tile(t, LV_SYMBOL_SETTINGS, "Settings", open_settings, NULL);
}

static void home_load(void)
{
    settings_t s;
    app_get_settings(&s);
    if (s.n_users == 0) {
        return;
    }
    char today[11];
    today_key(&s, today);
    snprintf(s_home_key, sizeof(s_home_key), "%s %s", settings_user(&s)->id, today);

    // This week's local dates, Monday first (needs the clock)
    char days[7][11] = {{0}};
    int today_i = -1;
    int64_t first = 0;
    if (today[0]) {
        time_t now = time(NULL);
        int64_t day = ((int64_t)now + tz_offset(s.tz, (uint32_t)now)) / 86400;
        today_i = (int)((day + 3) % 7);  // 1970-01-01 was a Thursday
        first = day - today_i;
        for (int i = 0; i < 7; i++) {
            time_t t = (time_t)((first + i) * 86400);
            struct tm tm;
            gmtime_r(&t, &tm);
            strftime(days[i], sizeof(days[i]), "%Y-%m-%d", &tm);
        }
    }

    // The next plan session (today or later) and the planned days left this week
    bool planned[7] = {false};
    char best[11] = "";
    s_home_path[0] = 0;
    load_ridden_plans(&s);
    DIR *dir = opendir(WORKOUT_DIR);
    struct dirent *e;
    while (dir && (e = readdir(dir))) {
        char date[11];
        const char *what;
        if (!plan_file(e->d_name, &s, date, &what) || (today[0] && strcmp(date, today) < 0) || plan_ridden(e->d_name) ||
            strlen(e->d_name) + sizeof(WORKOUT_DIR) + 1 > sizeof(s_home_path)) {
            continue;
        }
        for (int i = 0; i < 7; i++) {
            planned[i] |= strcmp(date, days[i]) == 0;
        }
        int c = best[0] ? strcmp(date, best) : -1;
        if (c < 0 || (c == 0 && strcmp(e->d_name, strrchr(s_home_path, '/') + 1) < 0)) {
            memcpy(best, date, sizeof(best));
            snprintf(s_home_path, sizeof(s_home_path), WORKOUT_DIR "/%s", e->d_name);
        }
    }
    if (dir) {
        closedir(dir);
    }
    bool plan = s_home_path[0] && app_read_workout(s_home_path, &s_home_wo);
    if (plan) {
        char when[24];
        day_label(when, sizeof(when), best, today);
        for (char *c = when; *c; c++) {
            *c = (char)toupper((unsigned char)*c);
        }
        lv_label_set_text_fmt(home_plan_when, "%s  -  TRAINING PLAN", when);
        workout_est_t est;
        workout_estimate(&s_home_wo, &est);
        lv_label_set_text_fmt(home_plan_meta, "%lu min  -  TSS %u", (unsigned long)((est.total_s + 30) / 60),
                              (est.tss10 + 5) / 10);
        lv_label_set_text(home_plan_title, s_home_wo.name[0] ? s_home_wo.name : "Plan session");
        s_home_prof = (profile_t){.w = &s_home_wo, .pos_s = -1};
        lv_obj_invalidate(home_plan);
    } else {
        s_home_path[0] = 0;
    }
    show(home_plan, plan);

    // The week's rides from summary.csv, by local start day
    s_week_ok = today[0] != 0;
    if (!s_week_ok) {
        return;
    }
    uint32_t tss10[7] = {0}, sum10 = 0, top = 1;
    bool rode[7] = {false};
    int rides = 0, left = 0;
    char path[64], line[256];
    snprintf(path, sizeof(path), BSP_SD_MOUNT "/rides/%s/summary.csv", settings_user(&s)->id);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof(line), f)) {
        uint32_t start;
        uint16_t t;
        if (!csv_parse_summary(line, &start, &t)) {
            continue;
        }
        int64_t d = ((int64_t)start + tz_offset(s.tz, start)) / 86400 - first;
        if (d >= 0 && d < 7) {
            tss10[d] += t;
            sum10 += t;
            rode[d] = true;
            rides++;
        }
    }
    if (f) {
        fclose(f);
    }
    for (int i = 0; i < 7; i++) {
        top = tss10[i] > top ? tss10[i] : top;
    }
    for (int i = 0; i < 7; i++) {
        bool plan_left = planned[i] && !rode[i] && i >= today_i;
        left += plan_left;
        lv_obj_t *bar = home_bar[i];
        lv_obj_set_height(bar, rode[i] ? 6 + (int)(34 * tss10[i] / top) : plan_left ? 24 : 3);
        lv_obj_set_style_bg_opa(bar, plan_left ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bar, rgb(rode[i] ? C_TEXT : C_DIM), 0);
        lv_obj_set_style_border_width(bar, plan_left ? 2 : 0, 0);
        lv_obj_set_style_border_color(bar, rgb(i == today_i ? C_TEXT : C_MUTED), 0);
        lv_obj_set_style_text_color(home_day[i], rgb(i == today_i ? C_TEXT : C_MUTED), 0);
    }
    if (left) {
        lv_label_set_text_fmt(home_week_sum, "%d %s  -  %lu TSS  -  %d planned", rides, rides == 1 ? "ride" : "rides",
                              (unsigned long)((sum10 + 5) / 10), left);
    } else {
        lv_label_set_text_fmt(home_week_sum, "%d %s  -  %lu TSS", rides, rides == 1 ? "ride" : "rides",
                              (unsigned long)((sum10 + 5) / 10));
    }
}

static void update_home(const ride_view_t *v, const app_status_t *st)
{
    settings_t s;
    app_get_settings(&s);
    if (s.n_users == 0) {
        return;
    }
    const user_t *u = settings_user(&s);
    set_textf(home_user, "%s  " LV_SYMBOL_DOWN, u->name);

    char today[11], key[24];
    today_key(&s, today);
    if (today[0]) {
        static const char *const wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        static const char *const mo[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        time_t now = time(NULL);
        time_t local = now + tz_offset(s.tz, (uint32_t)now);
        struct tm tm;
        gmtime_r(&local, &tm);
        set_textf(home_clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
        set_textf(home_date, "%s %d %s", wd[tm.tm_wday], tm.tm_mday, mo[tm.tm_mon]);
    } else {
        set_text(home_clock, "--:--");
        set_text(home_date, "");
    }

    const bool on[4] = {st->trainer, st->hr, st->controller, st->receivers > 0};
    for (int i = 0; i < 4; i++) {
        set_color(home_dev[i], on[i] ? C_TEXT : C_DIM);
        set_bg(home_dot[i], on[i] ? C_OK : C_DIM, 0);
    }
    int bars;
    web_link_t link = web_link(&bars);
    if (link != s_wifi_link || bars != s_wifi_bars) {
        s_wifi_link = link;
        s_wifi_bars = bars;
        lv_obj_invalidate(home_wifi);
    }

    set_textf(home_warn, "%s%s%s", st->sd_ok ? "" : LV_SYMBOL_WARNING " No SD card: rides are not saved",
                          !st->sd_ok && !st->clock_ok ? "\n" : "",
                          st->clock_ok ? "" : LV_SYMBOL_WARNING " Clock not set: waiting for Wi-Fi");
    bool warn = !st->sd_ok || !st->clock_ok, test = !u->ftp_known;
    show(home_warn, warn);
    show(home_test, test);

    snprintf(key, sizeof(key), "%s %s", u->id, today);
    if (strcmp(key, s_home_key) != 0) {
        home_load();  // other rider or a new day
    }
    // The week strip gives way to warnings and the test button (one screen, no scrolling)
    show(home_week, s_week_ok && !warn && !test);
}

// ---- Riders -------------------------------------------------------------------

static lv_obj_t *list_item(lv_obj_t *l, const char *icon, const char *text, lv_event_cb_t cb, void *data);

static char s_user_ids[SETTINGS_MAX_USERS][8];  // ids behind the riders list

static void on_user(lv_event_t *e)
{
    app_select_user(s_user_ids[(int)(intptr_t)lv_event_get_user_data(e)]);
    go(scr_home);
}

static void open_users(lv_event_t *e)
{
    settings_t s;
    app_get_settings(&s);
    lv_obj_clean(users_list);
    lv_label_set_text(users_msg, "");
    for (int i = 0; i < s.n_users; i++) {
        const user_t *u = &s.users[i];
        memcpy(s_user_ids[i], u->id, sizeof(s_user_ids[i]));
        char text[48];
        snprintf(text, sizeof(text), "%s\nFTP %u W  -  %u kg", u->name, u->ftp_w, u->weight_kg);
        list_item(users_list, i == s.user ? LV_SYMBOL_OK : " ", text, on_user, (void *)(intptr_t)i);
    }
    go(scr_users);
}

static void open_name(bool add)
{
    settings_t s;
    app_get_settings(&s);
    s_name_add = add;
    lv_label_set_text(name_title, add ? "New rider name" : "Rename rider");
    lv_textarea_set_text(name_ta, add ? "" : settings_user(&s)->name);
    go(scr_name);
}

static void on_add_user(lv_event_t *e)
{
    settings_t s;
    app_get_settings(&s);
    if (s.n_users >= SETTINGS_MAX_USERS) {
        lv_label_set_text_fmt(users_msg, "At most %d riders", SETTINGS_MAX_USERS);
        return;
    }
    open_name(true);
}

static void on_rename_user(lv_event_t *e) { open_name(false); }

static void on_delete_user(lv_event_t *e)
{
    settings_t s;
    app_get_settings(&s);
    if (!app_delete_user(settings_user(&s)->id)) {
        lv_label_set_text(users_msg, "The last rider can't be deleted");
        return;
    }
    open_users(NULL);
    lv_label_set_text(users_msg, "Deleted. Their rides stay on the SD card.");
}

static lv_obj_t *list(lv_obj_t *parent, int h)
{
    lv_obj_t *l = lv_list_create(parent);
    lv_obj_add_style(l, &st_card, 0);
    lv_obj_set_style_pad_all(l, 8, 0);
    lv_obj_set_style_pad_row(l, 8, 0);
    lv_obj_set_size(l, LV_PCT(100), h);
    return l;
}

// List row styled like a button, white icon
static lv_obj_t *list_item(lv_obj_t *l, const char *icon, const char *text, lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = lv_list_add_button(l, icon, text);
    lv_obj_add_style(b, &st_btn, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), rgb(C_TEXT), 0);  // the icon
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    navigable(b);
    return b;
}

static void build_users(void)
{
    scr_users = screen("Riders", true);
    users_list = list(scr_users, 268);
    lv_obj_t *r = row(scr_users);
    lv_obj_set_flex_grow(primary(button(r, LV_SYMBOL_PLUS " Add", 0, 60, on_add_user, NULL)), 3);
    lv_obj_set_flex_grow(button(r, "Rename", 0, 60, on_rename_user, NULL), 3);
    // Deleting a rider (and their paired HR strap) by accident would be annoying
    lv_obj_set_flex_grow(hold_button(r, "Hold to delete", 0, 60, on_delete_user, NULL), 4);
    users_msg = muted(scr_users, &lv_font_montserrat_16, "");
}

static void on_name_done(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_READY) {
        settings_t s;
        app_get_settings(&s);
        user_t u = *settings_user(&s);
        const char *name = lv_textarea_get_text(name_ta);
        bool ok = settings_valid_name(name);
        if (ok && s_name_add) {
            ok = app_add_user(name);
        } else if (ok) {
            snprintf(u.name, sizeof(u.name), "%s", name);
            ok = app_edit_user(&u);
        }
        if (!ok) {
            lv_label_set_text(name_title, "Use 1-15 letters, digits or spaces");
            return;
        }
    }
    open_users(NULL);
}

static void build_name(void)
{
    scr_name = screen(NULL, false);
    name_title = label(scr_name, &lv_font_montserrat_20, "");
    name_ta = lv_textarea_create(scr_name);
    lv_obj_add_style(name_ta, &st_card, 0);
    lv_obj_set_style_text_font(name_ta, &lv_font_montserrat_28, 0);
    lv_textarea_set_one_line(name_ta, true);
    lv_textarea_set_max_length(name_ta, SETTINGS_NAME_LEN - 1);
    lv_obj_set_width(name_ta, LV_PCT(100));
    lv_obj_t *kb = lv_keyboard_create(scr_name);
    lv_obj_set_size(kb, LV_PCT(100), 300);
    lv_obj_set_style_bg_opa(kb, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(kb, 0, 0);
    lv_keyboard_set_textarea(kb, name_ta);
    // The keyboard's OK and close keys send READY / CANCEL
    lv_obj_add_event_cb(kb, on_name_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_name_done, LV_EVENT_CANCEL, NULL);
}

// ---- Workouts -----------------------------------------------------------------

static void show_preview(void);
static void open_adapt(lv_event_t *e);

static void open_preview(const char *path)
{
    if (!app_read_workout(path, &s_preview)) {
        lv_label_set_text(wo_msg, "Could not load this workout");
        return;
    }
    s_preview_path = path;
    s_preview_from = scr_workouts;
    show_preview();
}

static void open_ramp_test(lv_event_t *e)
{
    app_ramp_test(&s_preview);
    s_preview_path = NULL;
    s_preview_from = lv_screen_active();
    show_preview();
}

static void preview_captions(const char *const names[4], const char *const icons[4], const uint32_t colors[4],
                             const char *start)
{
    for (int i = 0; i < 4; i++) {
        lv_label_set_text(pv_cap[i], names[i]);
        lv_label_set_text(pv_icon[i], icons[i]);
        lv_obj_set_style_text_color(pv_cap[i], rgb(colors[i]), 0);
        lv_obj_set_style_text_color(pv_icon[i], rgb(colors[i]), 0);
    }
    lv_label_set_text(pv_start, start);
}

static const char *const PV_NAMES[4] = {"TIME", "AVG", "IF", "TSS"};
static const char *const PV_ICONS[4] = {I_TIME, I_BOLT, I_PERCENT, I_BARS};
static const uint32_t PV_COLORS[4] = {C_TIME, C_POWER, C_LOAD, C_LOAD};

// A .route: elevation profile, distance, climbing, steepest 100 m, highest point
static void open_route_preview(const char *path)
{
    if (!app_read_route(path, &s_route_pv)) {
        lv_label_set_text(wo_msg, "Could not load this route");
        return;
    }
    static const char *const names[4] = {"DISTANCE", "CLIMBING", "STEEPEST", "HIGHEST"};
    static const char *const icons[4] = {I_ROAD, I_LINE, I_PERCENT, I_BARS};
    static const uint32_t colors[4] = {C_SPEED, C_SPEED, C_SPEED, C_SPEED};  // all distance/elevation
    preview_captions(names, icons, colors, LV_SYMBOL_PLAY " Start route");
    route_info_t i;
    route_info(&s_route_pv, &i);
    lv_label_set_text(pv_title, s_route_pv.name);
    lv_label_set_text_fmt(pv_val[0], "%lu.%lu km", (unsigned long)(i.length_m / 1000), (unsigned long)(i.length_m % 1000 / 100));
    lv_label_set_text_fmt(pv_val[1], "%lu m", (unsigned long)i.climb_m);
    lv_label_set_text_fmt(pv_val[2], "%d.%d %%", i.max_grade / 100, i.max_grade % 100 / 10);
    lv_label_set_text_fmt(pv_val[3], "%ld m", (long)(i.max_cm / 100));
    lv_label_set_text(pv_note, "Free ride along the route: the trainer follows its gradient by distance "
                               "(-10 to +20 %), your virtual gears work as usual. Flat road after the end.");
    lv_label_set_text(pv_msg, "");
    uint32_t done = 0;
    s_pv_arrived = false;
    if (s_route_pv.tour[0]) {
        done = app_tour_m(s_route_pv.name, s_route_pv.tour);
        s_pv_arrived = done >= i.length_m;
        char a[16], b[16];
        fmt_km(a, sizeof(a), done);
        fmt_km(b, sizeof(b), i.length_m - (s_pv_arrived ? i.length_m : done));
        if (s_pv_arrived) {
            lv_label_set_text(pv_note, "You have arrived! To ride this tour again, tap \"Start again\" under Routes "
                                       "in the web app.");
        } else if (done) {
            lv_label_set_text_fmt(pv_note, "%s ridden, %s to go. Ride as far as you like today: the next ride goes on "
                                           "where you stop.", a, b);
        } else {
            lv_label_set_text(pv_note, "A tour in stages: ride as far as you like today, the next ride goes on where "
                                       "you stop. Your virtual gears work as on any route.");
        }
        lv_label_set_text(pv_start, s_pv_arrived ? LV_SYMBOL_OK " Arrived"
                                    : done       ? LV_SYMBOL_PLAY " Continue tour"
                                                 : LV_SYMBOL_PLAY " Start tour");
    }
    s_pv_route = true;
    s_preview_path = path;
    s_preview_from = scr_workouts;
    s_pv_prof = route_profile(&s_route_pv, done ? (int32_t)(s_pv_arrived ? i.length_m : done) : -1, 0, 0);
    lv_obj_invalidate(pv_profile);
    go(scr_preview);
}

// Fills the preview screen from s_preview and shows it
static void show_preview(void)
{
    s_pv_route = false;
    preview_captions(PV_NAMES, PV_ICONS, PV_COLORS, LV_SYMBOL_PLAY " Start workout");
    settings_t s;
    app_get_settings(&s);
    uint32_t ftp = settings_user(&s)->ftp_w;
    workout_est_t est;
    workout_estimate(&s_preview, &est);
    char t[16];
    fmt_time(t, sizeof(t), est.total_s);
    lv_label_set_text(pv_title, s_preview.name);
    lv_label_set_text(pv_val[0], t);
    lv_label_set_text_fmt(pv_val[1], "%lu W", (unsigned long)((ftp * est.avg_pm + 500) / 1000));
    lv_label_set_text_fmt(pv_val[2], "%u.%02u", est.if_pm / 1000, est.if_pm % 1000 / 10);
    lv_label_set_text_fmt(pv_val[3], "%u", (est.tss10 + 5) / 10);
    lv_label_set_text_fmt(pv_note, "%s, FTP %lu W  -  %u intervals  -  peak %lu W", settings_user(&s)->name,
                          (unsigned long)ftp, s_preview.n, (unsigned long)((ftp * est.max_pm + 500) / 1000));
    if (s_preview.ramp_test) {
        // Nobody rides it to the end: no average, IF or TSS
        uint16_t start, step;
        workout_ramp_steps(settings_user(&s)->weight_kg, &start, &step);
        for (int i = 1; i < 4; i++) {
            lv_label_set_text(pv_val[i], "-");
        }
        lv_label_set_text_fmt(pv_note, "From %u W, +%u W every minute until you can't hold it. "
                                       "FTP = 75 %% of your best minute. Based on %u kg.",
                              start, step, settings_user(&s)->weight_kg);
    }
    lv_label_set_text(pv_msg, "");
    s_pv_prof = (profile_t){.w = &s_preview, .pos_s = -1};
    lv_obj_invalidate(pv_profile);
    go(scr_preview);
}

static bool is_route(const char *path)
{
    size_t len = strlen(path);
    return len > 6 && strcasecmp(path + len - 6, ".route") == 0;
}

static void on_workout(lv_event_t *e)
{
    const char *path = lv_event_get_user_data(e);
    if (is_route(path)) {
        open_route_preview(path);
    } else {
        open_preview(path);
    }
}

static void on_preview_start(lv_event_t *e)
{
    if (s_pv_route) {
        if (s_pv_arrived) {
            return;
        }
        if (!app_start_route_mem(&s_route_pv)) {
            lv_label_set_text(pv_msg, "Could not start this route");
        }
    } else if (s_preview_path ? !app_start_workout(s_preview_path) : !app_start_workout_mem(&s_preview)) {
        lv_label_set_text(pv_msg, "Could not start this workout");
    }
}

static void on_preview_back(lv_event_t *e) { go(s_preview_from); }

static void build_preview(void)
{
    scr_preview = screen(NULL, false);
    lv_obj_t *top = row(scr_preview);
    lv_obj_set_user_data(scr_preview, button(top, LV_SYMBOL_LEFT, 56, 44, on_preview_back, NULL));
    pv_title = grow(label(top, &lv_font_montserrat_20, ""));
    lv_label_set_long_mode(pv_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(pv_title, 0);
    pv_profile = profile(scr_preview, &s_pv_prof, 190);
    lv_obj_t *r = row(scr_preview);
    for (int i = 0; i < 4; i++) {
        pv_val[i] = metric_font(r, PV_ICONS[i], PV_NAMES[i], PV_COLORS[i], NULL, &lv_font_montserrat_20);
        // Card: icon + caption row, then the value row (metric_font)
        lv_obj_t *cap_row = lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(pv_val[i])), 0);
        pv_icon[i] = lv_obj_get_child(cap_row, 0);
        pv_cap[i] = lv_obj_get_child(cap_row, 1);
    }
    pv_note = muted(scr_preview, &lv_font_montserrat_14, "");
    lv_obj_set_width(pv_note, LV_PCT(100));
    lv_label_set_long_mode(pv_note, LV_LABEL_LONG_WRAP);
    pv_msg = label(scr_preview, &lv_font_montserrat_16, "");
    lv_obj_set_style_text_color(pv_msg, rgb(C_DANGER), 0);
    lv_obj_t *start = primary(button(scr_preview, LV_SYMBOL_PLAY " Start workout", LV_PCT(100), 64, on_preview_start, NULL));
    lv_obj_add_flag(start, NAV_START);
    pv_start = lv_obj_get_child(start, 0);
}

// Training-plan workouts ("Plan 2026-11-02 ...", written by the web app) first, by date; then A-Z
static int cmp_workout(const void *a, const void *b)
{
    const char *x = strrchr(a, '/') + 1, *y = strrchr(b, '/') + 1;
    bool px = strncmp(x, "Plan ", 5) == 0, py = strncmp(y, "Plan ", 5) == 0;
    return px != py ? py - px : strcasecmp(x, y);
}

// The web app writes the plan's next 7 days as "Plan <YYYY-MM-DD> [<rider> - ]<session>.zwo".
// The list shows the active rider's next one in its own section, the coming days behind "More
// plan days" (to ride one early); earlier days and other riders' plans are left out.

// A rider's name as the web app puts it into file names: only A-Z a-z 0-9 space . _ -, single
// spaces, trimmed
static void file_label(char *out, size_t n, const char *name)
{
    size_t j = 0;
    for (const char *c = name; *c && j + 1 < n; c++) {
        bool ok = isalnum((unsigned char)*c) || *c == ' ' || *c == '.' || *c == '_' || *c == '-';
        if (ok && !(*c == ' ' && (j == 0 || out[j - 1] == ' '))) {
            out[j++] = *c;
        }
    }
    while (j > 0 && out[j - 1] == ' ') {
        j--;
    }
    out[j] = 0;
}

static bool is_plan(const char *file)
{
    return strncmp(file, "Plan ", 5) == 0 && strlen(file) > 16 && isdigit((unsigned char)file[5]) && file[9] == '-' &&
           file[12] == '-' && file[15] == ' ';
}

// file: a plan workout of the active rider? Then its day in date and the session ("Sweet spot.zwo")
// in *what. A file without a rider name was written while there was only one rider: ours.
static bool plan_file(const char *file, const settings_t *s, char date[11], const char **what)
{
    if (!is_plan(file)) {
        return false;
    }
    memcpy(date, file + 5, 10);
    date[10] = 0;
    *what = file + 16;
    char lab[SETTINGS_NAME_LEN];
    for (int i = 0; s->n_users > 1 && i < s->n_users; i++) {
        file_label(lab, sizeof(lab), s->users[i].name);
        size_t n = strlen(lab);
        if (n && strncmp(*what, lab, n) == 0 && strncmp(*what + n, " - ", 3) == 0) {
            *what += n + 3;
            return i == s->user;
        }
    }
    return true;
}

// Plan workouts the active rider has ridden for at least 10 min (the web app's rule): that
// session is done, even while the web app hasn't been opened to remove its file. The newest
// PLAN_RIDDEN_MAX rows are enough: only today's and later files are shown.
#define PLAN_RIDDEN_MAX 16
#define PLAN_RIDE_MIN_S 600
EXT_RAM_BSS_ATTR static char s_ridden[PLAN_RIDDEN_MAX][64];
static int s_n_ridden;

static void load_ridden_plans(const settings_t *s)
{
    s_n_ridden = 0;
    char path[64], line[256], name[64];
    snprintf(path, sizeof(path), BSP_SD_MOUNT "/rides/%s/summary.csv", s->users[s->user].id);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof(line), f)) {
        uint32_t dur;
        if (csv_summary_workout(line, &dur, name, sizeof(name)) && dur >= PLAN_RIDE_MIN_S && is_plan(name)) {
            memcpy(s_ridden[s_n_ridden++ % PLAN_RIDDEN_MAX], name, sizeof(name));
        }
    }
    if (f) {
        fclose(f);
    }
}

// file: "Plan 2026-11-08 Tim - Endurance.zwo"; the ride's workout name is the file name without .zwo
static bool plan_ridden(const char *file)
{
    for (int i = 0; i < s_n_ridden && i < PLAN_RIDDEN_MAX; i++) {
        size_t n = strlen(s_ridden[i]);
        if (strncmp(file, s_ridden[i], n) == 0 && strcasecmp(file + n, ".zwo") == 0) {
            return true;
        }
    }
    return false;
}

// Local date as YYYY-MM-DD; empty while the clock isn't set (then every plan day is coming)
static void today_key(const settings_t *s, char out[11])
{
    time_t now = time(NULL);
    out[0] = 0;
    if (now > 1735689600) {
        time_t local = now + tz_offset(s->tz, (uint32_t)now);
        struct tm tm;
        gmtime_r(&local, &tm);
        strftime(out, 11, "%Y-%m-%d", &tm);
    }
}

// "Today" or "Wed 4" for a YYYY-MM-DD
static void day_label(char *out, size_t n, const char *date, const char *today)
{
    static const char *const wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    int y = atoi(date), m = atoi(date + 5), d = atoi(date + 8);
    if (strcmp(date, today) == 0 || m < 1 || m > 12) {
        snprintf(out, n, "Today");
        return;
    }
    y -= m < 3;
    snprintf(out, n, "%s %d", wd[(y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7], d);  // Sakamoto
}

// One row of the workout list: name, length and a small profile in zone colours
// (routes: distance, climbing and the elevation in gradient colours).
#define MINI_W 104
#define MINI_H 40

typedef struct {
    char file[64];     // cache key: file name, size and time
    long size;         // -1: never reused (ramp tests depend on the rider)
    time_t mtime;
    bool ok;
    char info[40];     // "45 min  -  TSS 52", "12.4 km  -  350 m up"
    char tour[ROUTE_TOUR_LEN];  // tours: start time, name and length, for the rider's progress
    char name[ROUTE_NAME_LEN];
    uint32_t len_m;
    uint8_t h[MINI_W]; // column heights, 0..255 of the graphic
    uint8_t c[MINI_W]; // ZONE_RGB index
} wo_item_t;

// s_items: the rows on screen (index as s_files; MAX_LIST: built-in ramp test).
// s_cache: the previous list, so unchanged files aren't read again. Both in PSRAM.
EXT_RAM_BSS_ATTR static wo_item_t s_items[MAX_LIST + 1], s_cache[MAX_LIST];
static int s_n_cache;

static void fmt_len(char *buf, size_t n, uint32_t s)
{
    unsigned min = (unsigned)((s + 30) / 60);
    if (min < 60) {
        snprintf(buf, n, "%u min", min);
    } else {
        snprintf(buf, n, "%u:%02u h", min / 60, min % 60);
    }
}

static void mini_workout(wo_item_t *it, const workout_t *w)
{
    if (w->total_s == 0) {
        return;
    }
    uint16_t pm[MINI_W];
    uint32_t top = 1000;
    for (int x = 0; x < MINI_W; x++) {
        uint32_t t = (uint32_t)(((2ULL * x + 1) * w->total_s) / (2ULL * MINI_W));
        workout_pos_t pos;
        workout_at(w, t, &pos);
        pm[x] = workout_profile_at(w, t);
        it->c[x] = pos.kind == SEG_FREE ? ZONE_FREE : zone_of(pm[x]);
        top = pm[x] > top ? pm[x] : top;
    }
    top += top / 10;  // headroom, as in the big profile
    for (int x = 0; x < MINI_W; x++) {
        it->h[x] = (uint8_t)(pm[x] * 255U / top);
    }
    char len[16];
    fmt_len(len, sizeof(len), w->total_s);
    if (w->ramp_test) {
        // Nobody rides it to the end: the steps instead of a length
        settings_t s;
        app_get_settings(&s);
        uint16_t start, step;
        workout_ramp_steps(settings_user(&s)->weight_kg, &start, &step);
        snprintf(it->info, sizeof(it->info), "From %u W, +%u W every minute", start, step);
    } else {
        workout_est_t est;
        workout_estimate(w, &est);
        snprintf(it->info, sizeof(it->info), "%s  -  TSS %u", len, (est.tss10 + 5) / 10);
    }
}

static void mini_route(wo_item_t *it, const route_t *r)
{
    uint32_t len = route_length_m(r);
    if (len == 0) {
        return;
    }
    int32_t lo = r->ele_cm[0], hi = r->ele_cm[0];
    for (uint32_t i = 1; i < r->n; i++) {
        lo = r->ele_cm[i] < lo ? r->ele_cm[i] : lo;
        hi = r->ele_cm[i] > hi ? r->ele_cm[i] : hi;
    }
    int32_t range = hi - lo < 5000 ? 5000 : hi - lo;  // at least 50 m: flat routes stay flat
    for (int x = 0; x < MINI_W; x++) {
        uint32_t d = (uint32_t)(((2ULL * x + 1) * len) / (2ULL * MINI_W));
        it->h[x] = (uint8_t)(40 + (int64_t)(route_ele_cm(r, d) - lo) * 215 / range);  // a floor under the line
        it->c[x] = grade_zone(route_grade(r, d));
    }
    route_info_t i;
    route_info(r, &i);
    snprintf(it->info, sizeof(it->info), "%lu.%lu km  -  %lu m up", (unsigned long)(i.length_m / 1000),
             (unsigned long)(i.length_m % 1000 / 100), (unsigned long)i.climb_m);
    memcpy(it->tour, r->tour, sizeof(it->tour));
    memcpy(it->name, r->name, sizeof(it->name));
    it->len_m = len;
}

// A tour's info line is the active rider's progress, so it isn't cached with the row
static void tour_info(char *buf, size_t n, const wo_item_t *it)
{
    uint32_t done = app_tour_m(it->name, it->tour);
    char b[16];
    fmt_km(b, sizeof(b), it->len_m > done ? it->len_m - done : 0);
    if (done >= it->len_m) {
        snprintf(buf, n, "Tour  -  arrived");
    } else if (done) {
        snprintf(buf, n, "Tour  -  %s to go", b);
    } else {
        snprintf(buf, n, "Tour  -  %s", b);
    }
}

// Reads one file for its row, or takes the row from the previous list if the file is unchanged.
// s_preview and s_route_pv are free while the list is built: used as scratch.
static void load_item(wo_item_t *it, const wo_file_t *f)
{
    const char *path = f->path;
    const char *file = strrchr(path, '/') + 1;
    for (int i = 0; i < s_n_cache; i++) {
        if (s_cache[i].size == (long)f->size && s_cache[i].mtime == f->mtime && strcmp(s_cache[i].file, file) == 0) {
            *it = s_cache[i];
            return;
        }
    }
    memset(it, 0, sizeof(*it));
    snprintf(it->file, sizeof(it->file), "%s", file);
    it->size = (long)f->size;
    it->mtime = (time_t)f->mtime;
    if (is_route(path)) {
        it->ok = app_read_route(path, &s_route_pv);
        if (it->ok) {
            mini_route(it, &s_route_pv);
        }
    } else {
        it->ok = app_read_workout(path, &s_preview);
        if (it->ok) {
            mini_workout(it, &s_preview);
            if (s_preview.ramp_test) {
                it->size = -1;
            }
        }
    }
    if (!it->ok) {
        snprintf(it->info, sizeof(it->info), "Can't read this file");
    }
}

// Solid columns (no gradients on the dark surface: RGB565 bands), a full-colour top pixel.
// Neighbouring columns of the same height and colour are one rectangle: every rectangle is a
// draw task, redrawn for each strip of the screen while the list scrolls.
static void draw_mini(lv_event_t *e)
{
    const wo_item_t *it = lv_event_get_user_data(e);
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_content_coords(o, &a);
    int width = lv_area_get_width(&a), height = lv_area_get_height(&a);
    if (width <= 0 || height <= 1) {
        return;
    }
    int x = 0, i = 0, y = a.y2 - (it->h[0] * (height - 1) + 127) / 255;
    while (x < width) {
        int end = x, j = i, yj = y;
        while (++end < width) {
            j = end * MINI_W / width;
            yj = a.y2 - (it->h[j] * (height - 1) + 127) / 255;
            if (yj != y || it->c[j] != it->c[i]) {
                break;
            }
        }
        fill(layer, a.x1 + x, y, a.x1 + end - 1, a.y2, ZONE_RGB[it->c[i]], LV_OPA_50);
        fill(layer, a.x1 + x, y, a.x1 + end - 1, y, ZONE_RGB[it->c[i]], LV_OPA_COVER);
        x = end, i = j, y = yj;
    }
}

// List row: icon, name over an info line, and the profile (it: NULL for none)
static void wo_row(const char *icon, const char *name, const char *info, const wo_item_t *it, lv_event_cb_t cb,
                   void *data)
{
    lv_obj_t *b = list_item(wo_list, icon, NULL, cb, data);
    lv_obj_set_style_pad_column(b, 10, 0);
    // Not clickable: a tap anywhere on the row goes to the button
    lv_obj_t *col = grow(box(b, LV_FLEX_FLOW_COLUMN));
    lv_obj_set_width(col, 0);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = label(col, &lv_font_montserrat_20, name);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    l = muted(col, &lv_font_montserrat_14, info);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    if (it && it->ok) {
        lv_obj_t *g = lv_obj_create(b);
        lv_obj_remove_style_all(g);
        lv_obj_remove_flag(g, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(g, MINI_W, MINI_H);
        lv_obj_add_event_cb(g, draw_mini, LV_EVENT_DRAW_MAIN_END, (void *)it);
    }
}

// "More plan days": the list again with every coming plan day, until the screen is opened anew
static bool s_plan_more;
static void on_plan_more(lv_event_t *e)
{
    s_plan_more = true;
    open_workouts(NULL);
}

typedef struct {
    const settings_t *s;
    const char *today;
    int n;     // in s_files
    int more;  // found but not shown: the list is full
} wo_scan_t;

// One folder entry: into s_files, which keeps the first MAX_LIST of the sorted list
static bool scan_workout(const bsp_dirent_t *e, void *ctx)
{
    wo_scan_t *sc = ctx;
    size_t len = strlen(e->name);
    // Longer names would be cut off in s_files (and are refused by the upload page too)
    bool zwo = len >= 5 && strcasecmp(e->name + len - 4, ".zwo") == 0;
    if (e->dir || e->name[0] == '.' || len > 60 || !(zwo || is_route(e->name))) {
        return true;
    }
    char date[11];
    const char *what;
    if (is_plan(e->name) &&
        (!plan_file(e->name, sc->s, date, &what) || strcmp(date, sc->today) < 0 || plan_ridden(e->name))) {
        return true;  // past, ridden, or another rider's
    }
    wo_file_t f = {.size = e->size, .mtime = e->mtime};
    snprintf(f.path, sizeof(f.path), WORKOUT_DIR "/%.60s", e->name);
    int i = sc->n;
    if (i == MAX_LIST) {
        sc->more++;
        if (cmp_workout(&f, &s_files[i - 1]) >= 0) {
            return true;
        }
        i--;  // the last one makes room
    } else {
        sc->n++;
    }
    for (; i > 0 && cmp_workout(&f, &s_files[i - 1]) < 0; i--) {
        s_files[i] = s_files[i - 1];
    }
    s_files[i] = f;
    return true;
}

static void open_workouts(lv_event_t *e)
{
    if (e) {
        s_plan_more = false;
    }
    lv_obj_clean(wo_list);
    lv_label_set_text(wo_msg, "");
    settings_t s;
    app_get_settings(&s);
    char today[11], date[11];
    today_key(&s, today);
    load_ridden_plans(&s);
    wo_scan_t scan = {.s = &s, .today = today};
    bool read = bsp_sd_list("workouts", scan_workout, &scan);
    int n = scan.n;
    const char *what;
    bool shown[MAX_LIST] = {false};
    char more[40] = "";  // the days behind "More plan days"
    int n_plan = 0;
    for (int i = 0; i < n; i++) {
        if (!plan_file(strrchr(s_files[i].path, '/') + 1, &s, date, &what)) {
            continue;
        }
        char day[12], name[80];
        day_label(day, sizeof(day), date, today);
        if (n_plan++ && !s_plan_more) {
            size_t k = strlen(more);
            snprintf(more + k, sizeof(more) - k, "%s%s", k ? ", " : "", day);
            continue;
        }
        if (n_plan == 1) {
            caption(wo_list, "TRAINING PLAN", C_MUTED);
        }
        load_item(&s_items[i], &s_files[i]);
        snprintf(name, sizeof(name), "%s: %s", day, what);
        name[strlen(name) - 4] = 0;  // without ".zwo"
        wo_row(LV_SYMBOL_PLAY, name, s_items[i].info, &s_items[i], on_workout, s_files[i].path);
        shown[i] = true;
    }
    if (more[0]) {
        wo_row(LV_SYMBOL_DOWN, "More plan days", more, NULL, on_plan_more, NULL);
    }
    if (n_plan) {
        caption(wo_list, "WORKOUTS", C_MUTED);
    }

    wo_item_t *ramp = &s_items[MAX_LIST];
    memset(ramp, 0, sizeof(*ramp));
    app_ramp_test(&s_preview);  // this rider's steps
    ramp->ok = true;
    mini_workout(ramp, &s_preview);
    wo_row(LV_SYMBOL_CHARGE, "FTP ramp test", ramp->info, ramp, open_ramp_test, NULL);
    wo_row(LV_SYMBOL_SHUFFLE, "Zone ride", "HR zone, power or average: you choose", NULL, open_adapt, NULL);
    for (int i = 0; i < n; i++) {
        if (is_plan(strrchr(s_files[i].path, '/') + 1)) {  // the next one is above, the others hidden
            if (!shown[i]) {
                memset(&s_items[i], 0, sizeof(s_items[i]));  // not read: nothing for the cache
            }
            continue;
        }
        load_item(&s_items[i], &s_files[i]);
        char name[64];
        snprintf(name, sizeof(name), "%s", strrchr(s_files[i].path, '/') + 1);
        bool route = is_route(name);
        name[strlen(name) - (route ? 6 : 4)] = 0;  // without ".zwo" / ".route"
        for (char *c = name; *c; c++) {
            *c = *c == '_' ? ' ' : *c;
        }
        char info[40];
        if (s_items[i].tour[0]) {
            tour_info(info, sizeof(info), &s_items[i]);
        } else {
            memcpy(info, s_items[i].info, sizeof(info));
        }
        wo_row(route ? LV_SYMBOL_GPS : LV_SYMBOL_PLAY, name, info, &s_items[i], on_workout, s_files[i].path);
    }
    memcpy(s_cache, s_items, (size_t)n * sizeof(s_items[0]));
    s_n_cache = n;
    if (!read) {
        lv_label_set_text(wo_msg, LV_SYMBOL_WARNING " The SD card can't be read");
    } else if (n == 0) {
        lv_label_set_text(wo_msg, "No workouts or routes in /workouts on the SD card yet");
    } else if (scan.more) {
        lv_label_set_text_fmt(wo_msg, "%d more files on the SD card. The list shows %d.", scan.more, MAX_LIST);
    }
    go(scr_workouts);
}

static void build_workouts(void)
{
    scr_workouts = screen("Workouts", true);
    wo_list = list(scr_workouts, 340);
    wo_msg = muted(scr_workouts, &lv_font_montserrat_16, "");
}

// ---- Settings -----------------------------------------------------------------

static void update_settings(void)
{
    settings_t s;
    app_get_settings(&s);
    const user_t *u = settings_user(&s);
    lv_label_set_text_fmt(set_title, "Settings: %s", u->name);
    lv_label_set_text_fmt(set_ftp, "%u W", u->ftp_w);
    lv_label_set_text_fmt(set_erg, "%u W", u->max_erg_w);
    lv_label_set_text_fmt(set_weight, "%u kg", u->weight_kg);
    lv_label_set_text_fmt(set_hr, "%u bpm", u->max_hr);
    // Firmware version and free space on the card (GB as printed on cards, one decimal)
    uint64_t total, free;
    if (bsp_sd_space(&total, &free)) {
        unsigned f = (unsigned)(free / 100000000), t = (unsigned)(total / 100000000);
        lv_label_set_text_fmt(set_info, "%s\nSD %u.%u of %u.%u GB free", esp_app_get_description()->version, f / 10,
                              f % 10, t / 10, t % 10);
    } else {
        lv_label_set_text_fmt(set_info, "%s\nNo SD card", esp_app_get_description()->version);
    }
}

// One handler for all +/- buttons: user data = field * 1000 + 500 + step
enum { F_FTP, F_ERG, F_WEIGHT, F_HR };
#define STEP(field, step) ((void *)(intptr_t)((field) * 1000 + 500 + (step)))

static void on_step(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    int field = v / 1000, step = v % 1000 - 500;
    settings_t s;
    app_get_settings(&s);
    user_t u = *settings_user(&s);
    if (field == F_FTP) {
        u.ftp_w = (uint16_t)(u.ftp_w + step);
    } else if (field == F_ERG) {
        u.max_erg_w = (uint16_t)(u.max_erg_w + step);
    } else if (field == F_WEIGHT) {
        u.weight_kg = (uint8_t)(u.weight_kg + step);
    } else {
        u.max_hr = (uint8_t)(u.max_hr + step);
    }
    app_edit_user(&u);  // refuses values out of range
    update_settings();
}

// Card: caption + value on the left, - and + on the right. Returns the caption.
static lv_obj_t *stepper(lv_obj_t *parent, lv_obj_t **value, const char *name, lv_event_cb_t cb, int field, int step)
{
    lv_obj_t *c = card(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(c, 6, 0);
    lv_obj_t *col = grow(box(c, LV_FLEX_FLOW_COLUMN));
    lv_obj_set_style_pad_row(col, 0, 0);
    lv_obj_t *cap = caption(col, name, C_MUTED);
    *value = label(col, &lv_font_montserrat_28, "");
    button(c, LV_SYMBOL_MINUS, 76, 52, cb, STEP(field, -step));
    button(c, LV_SYMBOL_PLUS, 76, 52, cb, STEP(field, step));
    return cap;
}

// ---- Gears: the chain's real gear and the virtual gears (routes, free segments) ----

enum { G_FRONT, G_REAR, G_N, G_LOW, G_HIGH };

static void gear_value(lv_obj_t *l, uint16_t ratio100)
{
    unsigned kmh = (ratio100 * 90u * 2105u * 6 + 5000000) / 10000000;  // 90 rpm, 2.105 m wheel
    lv_label_set_text_fmt(l, "%u.%02u   %u km/h", ratio100 / 100, ratio100 % 100, kmh);
}

static void update_gears(bool saved)
{
    settings_t s;
    app_get_settings(&s);
    const gear_table_t *g = &s.gears;
    int front, rear;
    vshift_teeth(g, &front, &rear);
    lv_label_set_text_fmt(gr_real_cap, "REAL CHAINRING  -  RATIO %u.%02u", g->real_ratio100 / 100, g->real_ratio100 % 100);
    lv_label_set_text_fmt(gr_front, "%d teeth", front);
    lv_label_set_text_fmt(gr_rear, "%d teeth", rear);
    lv_label_set_text_fmt(gr_n, "%u", g->n);
    gear_value(gr_low, g->ratio100[0]);
    gear_value(gr_high, g->ratio100[g->n - 1]);
    if (saved) {
        // From the middle of the table, where a hand-made one is usually even
        unsigned a = g->ratio100[g->n / 2 - 1], b = g->ratio100[g->n / 2];
        lv_label_set_text_fmt(gr_note, "Each gear is about %u %% higher. For routes and free segments.",
                              ((b - a) * 100 + a / 2) / a);
    } else {
        lv_label_set_text(gr_note, LV_SYMBOL_WARNING " Not saved to the SD card");
    }
}

static void on_gear_step(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    int field = v / 1000, step = v % 1000 - 500;
    settings_t s;
    app_get_settings(&s);
    gear_table_t *g = &s.gears;
    if (field == G_FRONT || field == G_REAR) {
        int front, rear;
        vshift_teeth(g, &front, &rear);
        if (!vshift_set_real(g, front + (field == G_FRONT ? step : 0), rear + (field == G_REAR ? step : 0))) {
            return;  // out of range
        }
    } else {
        vshift_set_range(g, g->n + (field == G_N ? step : 0), g->ratio100[0] + (field == G_LOW ? step : 0),
                         g->ratio100[g->n - 1] + (field == G_HIGH ? step : 0));
    }
    update_gears(app_set_gears(g));
}

static void on_gears_reset(lv_event_t *e)
{
    gear_table_t g;
    vshift_default(&g);
    update_gears(app_set_gears(&g));
}

static void open_gears(lv_event_t *e)
{
    update_gears(true);
    go(scr_gears);
}

static void open_settings(lv_event_t *e);

static void build_gears(void)
{
    scr_gears = screen(NULL, false);
    lv_obj_t *top = row(scr_gears);
    lv_obj_set_user_data(scr_gears, button(top, LV_SYMBOL_LEFT, 56, 44, open_settings, NULL));
    grow(label(top, &lv_font_montserrat_28, "Gears"));
    button(top, "Reset", 100, 44, on_gears_reset, NULL);
    gr_real_cap = stepper(scr_gears, &gr_front, "", on_gear_step, G_FRONT, 1);
    stepper(scr_gears, &gr_rear, "REAL COG", on_gear_step, G_REAR, 1);
    stepper(scr_gears, &gr_n, "VIRTUAL GEARS", on_gear_step, G_N, 1);
    stepper(scr_gears, &gr_low, "LIGHTEST  -  AT 90 RPM", on_gear_step, G_LOW, 5);
    stepper(scr_gears, &gr_high, "HEAVIEST  -  AT 90 RPM", on_gear_step, G_HIGH, 25);
    gr_note = muted(scr_gears, &lv_font_montserrat_14, "");
}

static void on_forget(lv_event_t *e)
{
    ble_mgr_forget();
    lv_label_set_text(lv_obj_get_child(lv_event_get_target(e), 0), "Forgotten");
}

static void open_settings(lv_event_t *e)
{
    update_settings();
    go(scr_settings);
}

static void build_settings(void)
{
    scr_settings = screen(NULL, true);
    set_title = label(lv_obj_get_child(scr_settings, 0), &lv_font_montserrat_28, "");
    stepper(scr_settings, &set_ftp, "FTP", on_step, F_FTP, 5);
    stepper(scr_settings, &set_erg, "MAX ERG", on_step, F_ERG, 50);
    stepper(scr_settings, &set_weight, "WEIGHT", on_step, F_WEIGHT, 1);
    stepper(scr_settings, &set_hr, "MAX HEART RATE", on_step, F_HR, 1);
    lv_obj_t *r = row(scr_settings);
    button(r, "Gears", 100, 52, open_gears, NULL);
    grow(button(r, "Forget devices", 0, 52, on_forget, NULL));
    set_info = muted(r, &lv_font_montserrat_14, "");
    lv_obj_set_style_text_align(set_info, LV_TEXT_ALIGN_RIGHT, 0);
}

// ---- Zone ride (adaptive quick start) ---------------------------------------------
// Warm-up, one adaptive part with these goals, cool-down. "Next" shows it on the
// preview screen, which starts it. The ride steers the power (ride.c, goal_t). The
// HR zone is stored as % of max HR, so it follows the rider's max HR.

enum { AD_DUR, AD_POWER, AD_HR };

static void update_adapt(void)
{
    settings_t s;
    app_get_settings(&s);
    const user_t *u = settings_user(&s);
    lv_label_set_text_fmt(ad_dur, "%d min", s_adapt.min);
    lv_label_set_text_fmt(ad_power, "%d W  Z%d", s_adapt.watts, metrics_zone(s_adapt.watts, u->ftp_w) + 1);
    if (s_adapt.hr_zone) {
        uint8_t lo, hi;
        metrics_hr_zone_pct(s_adapt.hr_zone - 1, &lo, &hi);
        lv_label_set_text_fmt(ad_hr, "Z%d  %u-%u bpm", s_adapt.hr_zone, metrics_hr_of_pct(lo, u->max_hr),
                              metrics_hr_of_pct(hi, u->max_hr));
    } else {
        lv_label_set_text(ad_hr, "Off");
    }
    lv_label_set_text(ad_avg_label, s_adapt.hold_avg ? LV_SYMBOL_OK " Hold average" : "Hold average: off");
}

static void on_adapt_step(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    int field = v / 1000, step = v % 1000 - 500;
    if (field == AD_DUR) {
        s_adapt.min = LV_CLAMP(20, s_adapt.min + step, 180);
    } else if (field == AD_POWER) {
        s_adapt.watts = LV_CLAMP(50, s_adapt.watts + step, RIDE_ERG_CAP_W);  // Max ERG still applies in the ride
    } else {
        s_adapt.hr_zone = LV_CLAMP(0, s_adapt.hr_zone + (step > 0 ? 1 : -1), METRICS_N_HR_ZONES);  // 0: off
    }
    update_adapt();
}

static void on_adapt_avg(lv_event_t *e)
{
    s_adapt.hold_avg = !s_adapt.hold_avg;
    update_adapt();
}

static void open_adapt(lv_event_t *e)
{
    if (s_adapt.min == 0) {
        settings_t s;
        app_get_settings(&s);
        const user_t *u = settings_user(&s);
        s_adapt.min = 60;
        s_adapt.watts = (u->ftp_w * 65 / 100 + 2) / 5 * 5;    // endurance
        s_adapt.hr_zone = 2;                                   // 60-70 % of max HR
    }
    update_adapt();
    go(scr_adapt);
}

static void on_adapt_next(lv_event_t *e)
{
    settings_t s;
    app_get_settings(&s);
    uint32_t ftp = settings_user(&s)->ftp_w;
    uint16_t pm = (uint16_t)LV_MIN(s_adapt.watts * 1000 / ftp, 3000);
    workout_t *w = &s_preview;
    memset(w, 0, sizeof(*w));
    if (s_adapt.hr_zone) {
        snprintf(w->name, sizeof(w->name), "HR zone %d, %d min", s_adapt.hr_zone, s_adapt.min);
    } else {
        snprintf(w->name, sizeof(w->name), "Zone %d, %d min", metrics_zone(s_adapt.watts, (uint16_t)ftp) + 1,
                 s_adapt.min);
    }
    uint8_t hr_lo = 0, hr_hi = 0;
    if (s_adapt.hr_zone) {
        metrics_hr_zone_pct(s_adapt.hr_zone - 1, &hr_lo, &hr_hi);
    }
    uint16_t easy = (uint16_t)LV_MIN(450, pm * 7 / 10);
    // 5 min warm-up, the adaptive part, 5 min cool-down
    w->seg[0] = (segment_t){.dur_s = 300, .p_start = easy, .p_end = pm, .kind = SEG_ERG};
    w->seg[1] = (segment_t){.dur_s = (uint16_t)((s_adapt.min - 10) * 60), .p_start = pm, .p_end = pm, .kind = SEG_ERG};
    w->seg[1].goal = workout_add_goal(w, pm, (goal_t){.hr_lo = hr_lo, .hr_hi = hr_hi, .hr_pct = true,
                                                      .hold_avg = s_adapt.hold_avg});
    w->seg[2] = (segment_t){.dur_s = 300, .p_start = pm, .p_end = easy, .kind = SEG_ERG};
    w->n = 3;
    w->total_s = 300 + w->seg[1].dur_s + 300;
    s_preview_path = NULL;
    s_preview_from = scr_adapt;
    show_preview();
}

static void on_adapt_back(lv_event_t *e) { go(scr_workouts); }

static void build_adapt(void)
{
    scr_adapt = screen(NULL, false);
    lv_obj_t *top = row(scr_adapt);
    lv_obj_set_user_data(scr_adapt, button(top, LV_SYMBOL_LEFT, 56, 44, on_adapt_back, NULL));
    label(top, &lv_font_montserrat_28, "Zone ride");
    stepper(scr_adapt, &ad_dur, "DURATION", on_adapt_step, AD_DUR, 5);
    stepper(scr_adapt, &ad_power, "POWER", on_adapt_step, AD_POWER, 5);
    stepper(scr_adapt, &ad_hr, "HEART-RATE ZONE", on_adapt_step, AD_HR, 1);
    lv_obj_t *r = row(scr_adapt);
    ad_avg_label = lv_obj_get_child(grow(button(r, "", 0, 56, on_adapt_avg, NULL)), 0);
    primary(grow(button(r, "Next " LV_SYMBOL_RIGHT, 0, 56, on_adapt_next, NULL)));
    lv_obj_t *note = muted(scr_adapt, &lv_font_montserrat_14,
                           "HR zones are % of your max HR. HR steers the power slowly, within -30 / +15 % "
                           "of it. Hold average makes up for easier minutes later. Max ERG always applies.");
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
}

// ---- Wi-Fi --------------------------------------------------------------------

static void update_wifi(void)
{
    char buf[160];
    web_status(buf, sizeof(buf));
    set_text(wifi_status, buf);
    bool on = web_running();
    set_text(wifi_btn_label, on ? LV_SYMBOL_CLOSE " Turn off" : LV_SYMBOL_WIFI " Turn on");
    static int shown = -1;  // the button's look; on every tick it would be redrawn
    if (shown != on) {
        shown = on;
        if (on) {
            lv_obj_remove_style(wifi_btn, &st_primary, 0);
        } else {
            primary(wifi_btn);
        }
    }
    show(wifi_ota_btn, on);
    set_text(wifi_ota_label, web_ota_allowed() ? LV_SYMBOL_OK " Update allowed (5 min)"
                                                        : LV_SYMBOL_DOWNLOAD " Allow firmware update");
}

// Time zone: only used for ride file names and the FIT file's local time
static void update_tz(void)
{
    settings_t s;
    app_get_settings(&s);
    int i = tz_preset_index(s.tz);
    lv_label_set_text(wifi_tz, i >= 0 ? tz_presets[i].name : s.tz);
    time_t now = time(NULL);
    if (now > 1735689600) {  // clock set
        int64_t local = (int64_t)now + tz_offset(s.tz, (uint32_t)now);
        lv_label_set_text_fmt(wifi_time, "Local time %02d:%02d", (int)(local / 3600 % 24), (int)(local / 60 % 60));
    } else {
        lv_label_set_text(wifi_time, "Clock not set yet");
    }
}

static void on_tz(lv_event_t *e)
{
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    settings_t s;
    app_get_settings(&s);
    int i = tz_preset_index(s.tz);
    i = i < 0 ? 0 : (i + step + tz_n_presets) % tz_n_presets;
    app_set_tz(tz_presets[i].posix);
    update_tz();
}

static void on_allow_ota(lv_event_t *e)
{
    web_allow_ota();
    update_wifi();
}

static void on_wifi_toggle(lv_event_t *e)
{
    if (web_running()) {
        app_web_stop();
    } else {
        app_web_start();
    }
    update_wifi();
}

static void open_wifi(lv_event_t *e)
{
    update_wifi();
    update_tz();
    go(scr_wifi);
}

static void build_wifi(void)
{
    scr_wifi = screen("Wi-Fi and time", true);
    lv_obj_t *c = card(scr_wifi, LV_FLEX_FLOW_COLUMN);
    caption(c, "STATUS", C_MUTED);
    wifi_status = label(c, &lv_font_montserrat_20, "");
    wifi_btn = button(scr_wifi, "", LV_PCT(100), 64, on_wifi_toggle, NULL);
    wifi_btn_label = lv_obj_get_child(wifi_btn, 0);
    wifi_ota_btn = button(scr_wifi, "", LV_PCT(100), 64, on_allow_ota, NULL);
    wifi_ota_label = lv_obj_get_child(wifi_ota_btn, 0);
    muted(scr_wifi, &lv_font_montserrat_16, "Wi-Fi turns off automatically when a ride starts.");

    lv_obj_t *t = card(scr_wifi, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(t, 6, 0);
    lv_obj_t *col = grow(box(t, LV_FLEX_FLOW_COLUMN));
    lv_obj_set_style_pad_row(col, 0, 0);
    caption(col, "TIME ZONE", C_MUTED);
    wifi_tz = label(col, &lv_font_montserrat_20, "");
    lv_label_set_long_mode(wifi_tz, LV_LABEL_LONG_DOT);
    lv_obj_set_width(wifi_tz, LV_PCT(100));
    wifi_time = muted(col, &lv_font_montserrat_14, "");
    button(t, LV_SYMBOL_LEFT, 76, 52, on_tz, (void *)(intptr_t)-1);
    button(t, LV_SYMBOL_RIGHT, 76, 52, on_tz, (void *)(intptr_t)1);
}

// ---- Ride ---------------------------------------------------------------------

static void build_ride(void)
{
    scr_ride = screen(NULL, false);
    lv_obj_set_style_pad_row(scr_ride, 8, 0);  // tighter: everything must fit with the workout strip
    lv_obj_set_style_pad_top(scr_ride, 8, 0);
    lv_obj_set_style_pad_bottom(scr_ride, 8, 0);
    lv_obj_t *top = row(scr_ride);
    r_time = grow(label(top, &lv_font_montserrat_28, ""));
    r_info = muted(top, &lv_font_montserrat_20, "");
    r_profile = profile(scr_ride, &s_ride_prof, 34);  // workouts only

    // Power: the number that matters most, on its own card
    r_power_card = card(scr_ride, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(r_power_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    r_power_cap = icon_caption(r_power_card, I_BOLT, "", C_POWER);
    lv_obj_t *pr = row(r_power_card);
    lv_obj_set_size(pr, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(pr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(pr, 6, 0);
    r_power = label(pr, &font_digits_100, "");
    lv_obj_set_style_pad_bottom(muted(pr, &lv_font_montserrat_28, "W"), 16, 0);
    r_target = muted(r_power_card, &lv_font_montserrat_20, "");
    lv_obj_set_style_pad_ver(r_power_card, 6, 0);
    lv_obj_set_style_pad_row(r_power_card, 2, 0);
    lv_obj_set_style_border_width(r_power_card, 0, 0);
    lv_obj_set_style_border_color(r_power_card, rgb(C_WARN), 0);
    lv_obj_set_style_bg_opa(r_power_card, LV_OPA_TRANSP, 0);  // the hero number stands on the black ground

    lv_obj_t *mid = row(scr_ride);
    r_cad = metric(mid, I_CADENCE, "CADENCE", C_CAD, "rpm");
    r_hr = metric(mid, I_HEART, "HEART RATE", C_HR, "bpm");
    r_hr_cap = lv_obj_get_child(lv_obj_get_child(lv_obj_get_parent(lv_obj_get_parent(r_hr)), 0), 1);
    r_speed = metric(mid, I_SPEED, "SPEED", C_SPEED, "km/h");

    r_stats = muted(scr_ride, &lv_font_montserrat_16, "");
    lv_obj_set_width(r_stats, LV_PCT(100));
    lv_obj_set_style_text_align(r_stats, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *b1 = row(scr_ride);
    grow(button(b1, LV_SYMBOL_MINUS, 0, 60, on_action, (void *)ACT_MINUS));
    lv_obj_t *pause = primary(grow(button(b1, "", 0, 60, on_action, (void *)ACT_PAUSE_TOGGLE)));
    lv_obj_set_flex_grow(pause, 2);
    r_pause_label = lv_obj_get_child(pause, 0);
    grow(button(b1, "Lap", 0, 60, on_action, (void *)ACT_LAP));
    grow(button(b1, LV_SYMBOL_PLUS, 0, 60, on_action, (void *)ACT_PLUS));

    lv_obj_t *b2 = row(scr_ride);
    r_grade_minus = grow(button(b2, LV_SYMBOL_DOWN " Grade", 0, 56, on_action, (void *)ACT_GRADE_MINUS));
    r_skip = grow(button(b2, LV_SYMBOL_NEXT " Skip", 0, 56, on_action, (void *)ACT_SKIP));
    // Stop needs a long press so it can't be hit by accident mid-interval
    lv_obj_set_flex_grow(hold_button(b2, "Hold to stop", 0, 56, on_action, (void *)ACT_STOP), 2);
    r_grade_plus = grow(button(b2, LV_SYMBOL_UP " Grade", 0, 56, on_action, (void *)ACT_GRADE_PLUS));
}

// "12 s ahead of your best", "1:05 behind your best"; finished: "23 s faster than your best"
static void race_text(char *buf, size_t n, const ride_view_t *v)
{
    int32_t s = v->race_gap_s < 0 ? -v->race_gap_s : v->race_gap_s;
    char t[16];
    if (s < 60) {
        snprintf(t, sizeof(t), "%ld s", (long)s);
    } else {
        snprintf(t, sizeof(t), "%ld:%02ld", (long)(s / 60), (long)(s % 60));
    }
    if (v->race_gap_s == 0) {
        snprintf(buf, n, v->route_done ? "as fast as your best" : "level with your best");
    } else if (v->route_done) {
        snprintf(buf, n, "%s %s than your best", t, v->race_gap_s > 0 ? "faster" : "slower");
    } else {
        snprintf(buf, n, "%s %s your best", t, v->race_gap_s > 0 ? "ahead of" : "behind");
    }
}

static void update_ride(const ride_view_t *v)
{
    char t[16];
    fmt_time(t, sizeof(t), v->timer_s);
    set_text(r_time, t);

    bool erg = v->mode == MODE_ERG;
    bool paused = v->state == RIDE_PAUSED;
    bool in_workout = v->has_workout && !v->wo_done;
    show(r_profile, in_workout || v->route);
    int width = lv_obj_get_content_width(r_profile);
    if (v->route) {
        const route_t *rt = app_route();
        int32_t pos = (int32_t)v->route_dist_m;
        uint32_t from = 0, to = 0, len = v->route_len_m;
        if (v->tour && len > TOUR_VIEW_M && width > 0) {
            // Hundreds of km on 460 pixels show nothing: the road around the rider. The road
            // moves under the marker, a pixel at a time
            uint32_t back = TOUR_VIEW_M / 6, max = len - TOUR_VIEW_M, px = TOUR_VIEW_M / (uint32_t)width;
            from = v->route_dist_m > back ? (v->route_dist_m - back) / px * px : 0;
            from = from < max ? from : max;
            to = from + TOUR_VIEW_M;
            len = TOUR_VIEW_M;
        }
        if (rt && (s_ride_prof.route != rt || s_ride_prof.from_m != from || s_ride_prof.to_m != to)) {
            s_ride_prof = route_profile(rt, pos, from, to);
            lv_obj_invalidate(r_profile);
        } else if (rt && marker_x(pos - (int32_t)from, len, width) != marker_x(s_ride_prof.pos_m - (int32_t)from, len, width)) {
            s_ride_prof.pos_m = pos;
            lv_obj_invalidate(r_profile);
        }
    } else if (in_workout) {
        // Workout time from the segment position (Skip jumps ahead of the ride timer)
        const workout_t *w = app_workout();
        int32_t pos = v->seg_idx < w->n ? (int32_t)(workout_seg_start(w, v->seg_idx) + w->seg[v->seg_idx].dur_s -
                                                    v->seg_left_s)
                                        : -1;
        if (s_ride_prof.w != w || marker_x(pos, w->total_s, width) != marker_x(s_ride_prof.pos_s, w->total_s, width)) {
            s_ride_prof = (profile_t){.w = w, .pos_s = pos};
            lv_obj_invalidate(r_profile);
        }
    }
    if (in_workout && v->ramp_step) {
        set_textf(r_info, "FTP test  -  step %u", v->ramp_step);
    } else if (in_workout) {
        char left[16];
        fmt_time(left, sizeof(left), v->seg_left_s);
        set_textf(r_info, "Interval %d/%d  %s", v->seg_idx + 1, v->seg_count, left);
    } else if (v->route && !v->route_done) {
        uint32_t left = v->route_len_m > v->route_dist_m ? v->route_len_m - v->route_dist_m : 0;
        set_textf(r_info, "Gear %u/%u  -  %lu.%lu km to go", v->gear, v->gears, (unsigned long)(left / 1000),
                              (unsigned long)(left % 1000 / 100));
    } else if (v->route) {
        set_textf(r_info, "Gear %u/%u  -  route done", v->gear, v->gears);
    } else if (v->free_erg) {
        set_text(r_info, "Free ride  -  shift: +/- 10 W");
    } else {
        set_textf(r_info, "Gear %u/%u", v->gear, v->gears);
    }

    // Paused: orange frame and caption, so it's obvious from the saddle
    if (v->auto_paused) {
        set_text(r_power_cap, "PAUSED  -  PEDAL TO RESUME");
    } else if (paused) {
        set_text(r_power_cap, "PAUSED");
    } else if (v->zone >= 0) {
        // Zone of the shown power and the time spent in it this ride
        char z[16];
        fmt_time(z, sizeof(z), v->zone_s);
        set_textf(r_power_cap, "POWER  -  Z%d  %s", v->zone + 1, z);
    } else {
        set_text(r_power_cap, "POWER");
    }
    set_color(r_power_cap, paused ? C_WARN : C_POWER);
    set_color(lv_obj_get_child(lv_obj_get_parent(r_power_cap), 0), paused ? C_WARN : C_POWER);
    if (lv_obj_get_style_border_width(r_power_card, 0) != (paused ? 3 : 0)) {
        lv_obj_set_style_border_width(r_power_card, paused ? 3 : 0, 0);
    }

    // ERG: the number turns green when within 5 % (at least 5 W) of the target
    uint32_t color = C_TEXT;
    if (v->power_w >= 0) {
        set_textf(r_power, "%d", v->power_w);
        int tol = v->target_w / 20 > 5 ? v->target_w / 20 : 5;
        if (erg && !paused && v->target_w > 0 && abs(v->power_w - v->target_w) <= tol) {
            color = C_OK;
        }
    } else {
        set_text(r_power, "-");
    }
    set_color(r_power, color);

    if (erg && v->adaptive) {
        // Adaptive: the steered target and the goals
        char goals[48] = "";
        if (v->hold_avg) {
            snprintf(goals, sizeof(goals), "  -  avg %d of %d W", v->seg_avg_w < 0 ? 0 : v->seg_avg_w, v->avg_goal_w);
        }
        if (v->hr_hi && v->hr_goal_zone >= 0) {
            size_t n = strlen(goals);
            snprintf(goals + n, sizeof(goals) - n, "  -  HR Z%d %u-%u", v->hr_goal_zone + 1, v->hr_lo, v->hr_hi);
        } else if (v->hr_hi) {
            size_t n = strlen(goals);
            snprintf(goals + n, sizeof(goals) - n, "  -  HR %u-%u", v->hr_lo, v->hr_hi);
        }
        set_textf(r_target, "Target %d W%s", v->target_w, goals);
    } else if (erg && v->free_erg) {
        set_textf(r_target, "Target %d W", v->target_w);
    } else if (erg && v->ramp_step) {
        set_textf(r_target, "Target %d W  -  hold it as long as you can", v->target_w);
    } else if (erg) {
        if (v->cadence_target) {
            set_textf(r_target, "Target %d W  -  %u %%  -  %u rpm", v->target_w, v->intensity,
                                  v->cadence_target);
        } else {
            set_textf(r_target, "Target %d W  -  %u %%", v->target_w, v->intensity);
        }
    } else if (v->race) {
        // Racing the best earlier ride on this route: the gap instead of the sent grade
        char gap[40];
        race_text(gap, sizeof(gap), v);
        set_textf(r_target, "Road %s%d.%d %%  -  %s", v->base_grade < 0 ? "-" : "+", abs(v->base_grade) / 100,
                              abs(v->base_grade % 100) / 10, gap);
    } else {
        set_textf(r_target, "Road %+d.%d %%  -  sent %+d.%02d %%", v->base_grade / 100,
                              abs(v->base_grade % 100) / 10, v->grade / 100, abs(v->grade % 100));
    }
    set_color(r_target, !v->race || erg ? C_MUTED : v->race_gap_s >= 0 ? C_OK : C_WARN);

    if (v->cadence_rpm10 >= 0) {
        set_textf(r_cad, "%d", (v->cadence_rpm10 + 5) / 10);
    } else {
        set_text(r_cad, "-");
    }
    if (v->hr_bpm > 0) {
        set_textf(r_hr, "%d", v->hr_bpm);
    } else {
        set_text(r_hr, "-");
    }
    // HR zone (% of the rider's max HR)
    if (v->hr_zone >= 0) {
        set_textf(r_hr_cap, "HR  -  Z%d", v->hr_zone + 1);
    } else {
        set_text(r_hr_cap, "HEART RATE");
    }
    // Adaptive goals: green in range, orange outside
    bool hr_goal = v->adaptive && v->hr_hi && v->hr_bpm > 0, cad_goal = v->adaptive && v->cad_hi && v->cadence_rpm10 > 0;
    set_color(r_hr, !hr_goal ? C_TEXT : v->hr_cue ? C_WARN : C_OK);
    set_color(r_cad, !cad_goal ? C_TEXT : v->cad_cue ? C_WARN : C_OK);
    if (v->speed_kmh100 >= 0) {
        set_textf(r_speed, "%ld.%ld", (long)(v->speed_kmh100 / 100), (long)(v->speed_kmh100 % 100 / 10));
    } else {
        set_text(r_speed, "-");
    }
    const ride_last_block_t *b = &v->last_blk;
    if (b->kind != BLOCK_NONE) {
        // A lap or interval just ended: how it went, for a few seconds
        char dur[16], hr[16] = "";
        fmt_time(dur, sizeof(dur), b->s);
        if (b->avg_hr > 0) {
            snprintf(hr, sizeof(hr), "    %d bpm", b->avg_hr);
        }
        set_textf(r_stats, "%s %u done:  %s    %d W avg%s", b->kind == BLOCK_LAP ? "Lap" : "Interval",
                              b->no, dur, b->avg_w, hr);
    } else {
        set_textf(r_stats, "%lu.%lu km    Avg %d W    NP %d W    %lu kJ    Lap %u",
                              (unsigned long)(v->sum.distance_m / 1000),
                              (unsigned long)(v->sum.distance_m % 1000 / 100), v->sum.avg_w, v->sum.np_w,
                              (unsigned long)v->sum.kj, v->lap + 1);
    }
    set_color(r_stats, b->kind != BLOCK_NONE ? C_TEXT : C_MUTED);

    set_text(r_pause_label, paused ? LV_SYMBOL_PLAY " Resume" : LV_SYMBOL_PAUSE " Pause");
    show(r_grade_minus, !erg && !v->route);  // a route sets the grade itself
    show(r_grade_plus, !erg && !v->route);
    show(r_skip, v->has_workout && !v->wo_done);
}

// ---- Summary ------------------------------------------------------------------

static void on_ftp_btn(lv_event_t *e)
{
    ride_view_t v;
    app_status_t st;
    app_get_view(&v, &st);
    if (st.ftp_prev_w) {
        app_keep_old_ftp();
    } else {
        app_accept_ftp();
    }
}

static void on_max_hr_btn(lv_event_t *e) { app_accept_max_hr(); }

static void build_summary(void)
{
    scr_summary = screen(NULL, false);
    lv_obj_t *top = row(scr_summary);
    grow(label(top, &lv_font_montserrat_28, "Ride finished"));
    sum_saved = label(top, &lv_font_montserrat_16, "");

    static const char *const names[9] = {"TIME", "DISTANCE", "ENERGY", "AVG POWER", "NP",
                                         "MAX POWER", "TSS", "IF", "AVG HR"};
    static const uint32_t colors[9] = {C_TIME, C_SPEED, C_POWER, C_POWER, C_POWER, C_POWER, C_LOAD, C_LOAD, C_HR};
    static const char *const icons[9] = {I_TIME, I_ROAD, I_FIRE, I_BOLT, I_LINE, I_BOLT, I_BARS, I_PERCENT, I_HEART};
    for (int r = 0; r < 3; r++) {
        lv_obj_t *rw = row(scr_summary);
        for (int c = 0; c < 3; c++) {
            sum_val[r * 3 + c] = metric(rw, icons[r * 3 + c], names[r * 3 + c], colors[r * 3 + c], NULL);
        }
    }
    sum_note = muted(scr_summary, &lv_font_montserrat_16, "");

    lv_obj_t *b = row(scr_summary);
    sum_ftp_btn = grow(button(b, "", 0, 64, on_ftp_btn, NULL));
    lv_obj_set_flex_grow(sum_ftp_btn, 3);
    sum_ftp_label = lv_obj_get_child(sum_ftp_btn, 0);
    sum_hr_btn = grow(button(b, "", 0, 64, on_max_hr_btn, NULL));
    lv_obj_set_flex_grow(sum_hr_btn, 3);
    sum_hr_label = lv_obj_get_child(sum_hr_btn, 0);
    lv_obj_set_flex_grow(primary(button(b, LV_SYMBOL_OK " Done", 0, 64, on_action, (void *)ACT_DISMISS)), 2);
}

static void update_summary(const ride_view_t *v, const app_status_t *st)
{
    const metrics_summary_t *m = &v->sum;
    char t[16];
    fmt_time(t, sizeof(t), m->duration_s);
    set_text(sum_val[0], t);
    set_textf(sum_val[1], "%lu.%lu km", (unsigned long)(m->distance_m / 1000),
                          (unsigned long)(m->distance_m % 1000 / 100));
    set_textf(sum_val[2], "%lu kJ", (unsigned long)m->kj);
    set_textf(sum_val[3], "%d W", m->avg_w);
    set_textf(sum_val[4], "%d W", m->np_w);
    set_textf(sum_val[5], "%d W", m->max_w);
    set_textf(sum_val[6], "%u.%u", m->tss10 / 10, m->tss10 % 10);
    set_textf(sum_val[7], "%u.%02u", m->if_1000 / 1000, m->if_1000 % 1000 / 10);
    if (m->avg_hr > 0) {
        set_textf(sum_val[8], "%d", m->avg_hr);
    } else {
        set_text(sum_val[8], "-");
    }

    set_text(sum_saved, st->saving ? "Saving..." : st->saved ? LV_SYMBOL_OK " Saved" : LV_SYMBOL_WARNING " Not saved");
    set_color(sum_saved, st->saving ? C_MUTED : st->saved ? C_OK : C_DANGER);
    if (!st->saving && !st->saved) {
        set_text(sum_note, "Shorter than 1 min, or SD card problem.");
    } else if (st->ftp_test && st->ftp_test_w) {
        set_textf(sum_note, "FTP test: best minute %d W, your FTP is now %u W.", st->ftp_test_60s_w,
                              st->ftp_test_w);
    } else if (st->ftp_test) {
        set_text(sum_note, st->saving ? "" : "FTP test: under 2 min of the ramp, no result.");
    } else if (v->race && v->route_done) {
        char gap[40];
        race_text(gap, sizeof(gap), v);
        set_textf(sum_note, "Route: %s%s", gap, v->race_gap_s > 0 ? ". New best!" : ".");
    } else if (v->tour && v->route_done) {
        set_text(sum_note, "You have arrived! Tour done.");
    } else if (v->tour) {
        char left[16];
        fmt_km(left, sizeof(left), v->route_len_m - v->route_dist_m);
        set_textf(sum_note, "Tour: %s to go. The next ride goes on from here.", left);
    } else if (v->route_done) {
        set_text(sum_note, "Route done. Next time you race this ride.");
    }
    show(sum_note, !st->saving && (!st->saved || st->ftp_test || v->route_done || v->tour));

    // 95 % of this ride's best 20 min beat the FTP: offer it, never apply it silently.
    // A test's result is already applied: offer the old value back.
    settings_t s;
    app_get_settings(&s);
    bool ftp = st->ftp_suggest_w > 0 || st->ftp_prev_w > 0, hr = st->max_hr_suggest > 0;
    show(sum_ftp_btn, ftp);
    if (st->ftp_prev_w) {
        set_textf(sum_ftp_label, hr ? LV_SYMBOL_LOOP " FTP %u W" : LV_SYMBOL_LOOP " Keep old FTP %u W",
                              st->ftp_prev_w);
    } else {
        set_textf(sum_ftp_label, hr ? "%s FTP %u W" : "%s Set FTP to %u W",
                              st->ftp_suggest_w > settings_user(&s)->ftp_w ? LV_SYMBOL_UP : LV_SYMBOL_DOWN,
                              st->ftp_suggest_w);
    }
    // This ride's 10 s HR peak beat the max HR the HR zones use: offer it, never apply it silently
    show(sum_hr_btn, hr);
    set_textf(sum_hr_label, ftp ? LV_SYMBOL_UP " Max HR %u" : LV_SYMBOL_UP " Set max HR to %u bpm",
                          st->max_hr_suggest);
}

// ---- Screens + refresh --------------------------------------------------------

static lv_obj_t *screen(const char *title, bool back)
{
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_add_style(s, &st_screen, 0);
    lv_obj_set_flex_flow(s, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (title || back) {
        lv_obj_t *r = row(s);
        if (back) {
            lv_obj_set_user_data(s, button(r, LV_SYMBOL_LEFT, 56, 44, on_back, NULL));  // B presses it
        }
        if (title) {
            label(r, &lv_font_montserrat_28, title);
        }
    }
    return s;
}

// ---- Controller navigation ----------------------------------------------------
// Arrows move a highlight over the buttons of the active screen, A presses it, B presses
// the screen's back button (its user_data). Keys arrive from the control task through a
// single-producer ring and are handled here, in the LVGL task.

#define NAV_MAX 48
#define NAV_RING 8

static lv_obj_t *s_focus;  // compared only, never dereferenced: list rows get deleted
static uint8_t s_ring[NAV_RING];
static atomic_uint s_ring_head, s_ring_tail;

static void nav_collect(lv_obj_t *o, lv_obj_t **list, int *n)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    if (lv_obj_has_flag(o, NAV_ITEM) && *n < NAV_MAX) {
        list[(*n)++] = o;
    }
    uint32_t c = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < c; i++) {
        nav_collect(lv_obj_get_child(o, i), list, n);
    }
}

static int nav_items(lv_obj_t **list, int *cur)
{
    int n = 0;
    nav_collect(lv_screen_active(), list, &n);
    *cur = -1;
    for (int i = 0; i < n; i++) {
        if (list[i] == s_focus) {
            *cur = i;
        }
    }
    return n;
}

static void nav_clear(void)
{
    lv_obj_t *list[NAV_MAX];
    int cur;
    if (nav_items(list, &cur) && cur >= 0) {
        lv_obj_remove_state(list[cur], LV_STATE_FOCUS_KEY);
    }
    s_focus = NULL;
}

static void nav_key(int key)
{
    lv_obj_t *list[NAV_MAX];
    int cur;
    int n = nav_items(list, &cur);
    lv_obj_t *f = cur >= 0 ? list[cur] : NULL;
    switch (key) {
    case NAV_PREV:
    case NAV_NEXT:
        if (n == 0) {
            return;
        }
        if (f) {
            lv_obj_remove_state(f, LV_STATE_FOCUS_KEY);
        }
        s_focus = list[cur < 0 ? 0 : (cur + (key == NAV_NEXT ? 1 : n - 1)) % n];
        lv_obj_add_state(s_focus, LV_STATE_FOCUS_KEY);
        lv_obj_scroll_to_view_recursive(s_focus, LV_ANIM_ON);
        break;
    case NAV_ENTER:  // hold buttons only react to a long touch, so they stay touch-only
        if (f && !lv_obj_has_flag(f, NAV_START)) {
            lv_obj_send_event(f, LV_EVENT_CLICKED, NULL);
        }
        break;
    case NAV_HOLD:
        if (f && lv_obj_has_flag(f, NAV_START)) {
            lv_obj_send_event(f, LV_EVENT_CLICKED, NULL);
        } else if (!f) {
            app_post_action(ACT_START_FREE);
        }
        break;
    case NAV_BACK: {
        lv_obj_t *back = lv_obj_get_user_data(lv_screen_active());
        if (back) {
            lv_obj_send_event(back, LV_EVENT_CLICKED, NULL);
        }
        break;
    }
    default:
        break;
    }
}

static void nav_poll(lv_timer_t *t)
{
    unsigned tail = atomic_load(&s_ring_tail);
    while (tail != atomic_load(&s_ring_head)) {
        nav_key(s_ring[tail % NAV_RING]);
        atomic_store(&s_ring_tail, ++tail);
    }
}

void ui_nav(int key)
{
    unsigned head = atomic_load(&s_ring_head);
    if (head - atomic_load(&s_ring_tail) < NAV_RING) {  // full: drop the key
        s_ring[head % NAV_RING] = (uint8_t)key;
        atomic_store(&s_ring_head, head + 1);
    }
}

// ---- Ride start waiting for a Wi-Fi transfer ------------------------------------

static lv_obj_t *wait_panel, *wait_bar, *wait_text;

// On the top layer: shown over whatever screen started the ride
static void build_wait(void)
{
    wait_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(wait_panel);
    lv_obj_set_size(wait_panel, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(wait_panel, rgb(C_BG), 0);
    lv_obj_set_style_bg_opa(wait_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(wait_panel, LV_OBJ_FLAG_CLICKABLE);  // swallows taps meanwhile
    lv_obj_t *c = card(wait_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(c, BSP_LCD_W - 2 * PAD);
    lv_obj_center(c);
    lv_obj_set_style_pad_row(c, GAP, 0);
    lv_obj_t *t = label(c, &lv_font_montserrat_20, "Finishing a transfer");
    lv_obj_set_style_text_color(t, rgb(C_TEXT), 0);
    lv_obj_t *m = label(c, &lv_font_montserrat_16,
                        "A file is still going over Wi-Fi. Your ride starts as soon as it's done.");
    lv_obj_set_style_text_color(m, rgb(C_MUTED), 0);
    lv_label_set_long_mode(m, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(m, LV_PCT(100));
    wait_bar = lv_bar_create(c);
    lv_obj_set_size(wait_bar, LV_PCT(100), 12);
    lv_bar_set_range(wait_bar, 0, 1000);
    lv_obj_set_style_bg_color(wait_bar, rgb(C_RAISED), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(wait_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(wait_bar, rgb(C_TEXT), LV_PART_INDICATOR);
    lv_obj_set_style_radius(wait_bar, 6, LV_PART_MAIN);
    lv_obj_set_style_radius(wait_bar, 6, LV_PART_INDICATOR);
    wait_text = label(c, &lv_font_montserrat_16, "");
    lv_obj_set_style_text_color(wait_text, rgb(C_MUTED), 0);
    show(wait_panel, false);
}

// "1.2 of 2.0 MB" / "12 of 30 KB" on a label, and the bar (0..1000)
static void show_bytes(lv_obj_t *bar, lv_obj_t *text, uint32_t done, uint32_t total)
{
    done = done < total ? done : total;
    lv_bar_set_value(bar, total ? (int32_t)((uint64_t)done * 1000 / total) : 0, LV_ANIM_OFF);
    if (total >= 1024 * 1024) {
        set_textf(text, "%lu.%lu of %lu.%lu MB", (unsigned long)(done >> 20),
                              (unsigned long)((done & 0xFFFFF) * 10 >> 20), (unsigned long)(total >> 20),
                              (unsigned long)((total & 0xFFFFF) * 10 >> 20));
    } else {
        set_textf(text, "%lu of %lu KB", (unsigned long)(done >> 10), (unsigned long)((total + 1023) >> 10));
    }
}

static void update_wait(const app_status_t *st)
{
    show(wait_panel, st->start_wait);
    if (st->start_wait) {
        show_bytes(wait_bar, wait_text, st->xfer_done, st->xfer_total);
    }
}

// Firmware or web-app upload from the web app, the NAS or web_deploy.sh: what is
// arriving, that the device must stay on, and how it ended. Over every screen; taps
// are swallowed meanwhile (Wi-Fi is on, so no ride runs).
static lv_obj_t *upd_panel, *upd_title, *upd_msg, *upd_bar, *upd_text;

static void build_update(void)
{
    upd_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(upd_panel);
    lv_obj_set_size(upd_panel, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(upd_panel, rgb(C_BG), 0);
    lv_obj_set_style_bg_opa(upd_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(upd_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *c = card(upd_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(c, BSP_LCD_W - 2 * PAD);
    lv_obj_center(c);
    lv_obj_set_style_pad_row(c, GAP, 0);
    upd_title = label(c, &lv_font_montserrat_20, "");
    lv_obj_set_style_text_color(upd_title, rgb(C_TEXT), 0);
    upd_msg = label(c, &lv_font_montserrat_16, "");
    lv_obj_set_style_text_color(upd_msg, rgb(C_MUTED), 0);
    lv_label_set_long_mode(upd_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(upd_msg, LV_PCT(100));
    upd_bar = lv_bar_create(c);
    lv_obj_set_size(upd_bar, LV_PCT(100), 12);
    lv_bar_set_range(upd_bar, 0, 1000);
    lv_obj_set_style_bg_color(upd_bar, rgb(C_RAISED), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(upd_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(upd_bar, rgb(C_TEXT), LV_PART_INDICATOR);
    lv_obj_set_style_radius(upd_bar, 6, LV_PART_MAIN);
    lv_obj_set_style_radius(upd_bar, 6, LV_PART_INDICATOR);
    upd_text = label(c, &lv_font_montserrat_16, "");
    lv_obj_set_style_text_color(upd_text, rgb(C_MUTED), 0);
    show(upd_panel, false);
}

static void update_update(const app_status_t *st)
{
    web_update_t u;
    bool on = !st->start_wait && web_update(&u);  // a ride waiting to start has its own panel
    show(upd_panel, on);
    if (!on) {
        return;
    }
    bool fw = u.kind == WEB_UPD_FIRMWARE;
    show_bytes(upd_bar, upd_text, u.done, u.total);
    set_bg(upd_bar, u.state == WEB_UPD_FAILED ? C_DANGER : u.state == WEB_UPD_DONE ? C_OK : C_TEXT, LV_PART_INDICATOR);
    if (u.state == WEB_UPD_RUNNING) {
        set_text(upd_title, fw ? "Receiving firmware" : "Updating the web app");
        if (fw) {
            set_text(upd_msg, "Keep the device powered. It restarts when the update is in.");
        } else {
            set_textf(upd_msg, "Receiving file %u.", (unsigned)u.files + 1);
        }
    } else if (u.state == WEB_UPD_DONE) {
        set_text(upd_title, fw ? LV_SYMBOL_OK " Firmware installed" : LV_SYMBOL_OK " Web app updated");
        if (fw) {
            set_text(upd_msg, "Restarting now. If the new firmware doesn't start, the old one comes back.");
        } else {
            set_textf(upd_msg, "%u file%s saved.", (unsigned)u.files, u.files == 1 ? "" : "s");
        }
    } else {
        if (u.err[0] >= 'a' && u.err[0] <= 'z') {
            u.err[0] = (char)(u.err[0] - 'a' + 'A');
        }
        set_text(upd_title, fw ? LV_SYMBOL_WARNING " Firmware not installed" : LV_SYMBOL_WARNING " Upload failed");
        set_textf(upd_msg, "%s. %s", u.err,
                              fw ? "The device keeps its firmware. Tap Allow firmware update and try again."
                                 : "Try again.");
    }
}

static void refresh(lv_timer_t *t)
{
    ride_view_t v;
    app_status_t st;
    app_get_view(&v, &st);
    update_wait(&st);
    update_update(&st);
    lv_obj_t *active = lv_screen_active();

    lv_obj_t *want = active;
    if (v.state == RIDE_RUNNING || v.state == RIDE_PAUSED) {
        want = scr_ride;
    } else if (v.state == RIDE_DONE) {
        want = scr_summary;
    } else if (active == scr_ride || active == scr_summary || active == scr_workouts) {
        want = active == scr_workouts ? scr_workouts : scr_home;
    }
    if (want != active) {
        if (want == scr_ride) {
            s_ride_prof = (profile_t){0};  // another ride may use the same workout or route buffer
        }
        go(want);
    }

    if (want == scr_ride) {
        update_ride(&v);
    } else if (want == scr_summary) {
        update_summary(&v, &st);
    } else if (want == scr_home) {
        update_home(&v, &st);
    } else if (want == scr_wifi) {
        update_wifi();
    }
}

static void build_all(lv_display_t *disp)
{
    lv_theme_default_init(disp, rgb(C_FOCUS), rgb(C_WARN), true, &lv_font_montserrat_20);
    styles_init();
    build_home();
    build_users();
    build_name();
    build_workouts();
    build_preview();
    build_settings();
    build_gears();
    build_adapt();
    build_wifi();
    build_ride();
    build_summary();
    build_wait();
    build_update();
}

void ui_start(void)
{
    lvgl_port_cfg_t port = ESP_LVGL_PORT_INIT_CONFIG();
    port.task_affinity = 1;
    port.task_stack = 8192;
    ESP_ERROR_CHECK(lvgl_port_init(&port));

    lvgl_port_display_cfg_t disp_cfg = {
        .panel_handle = bsp_panel(),
        .buffer_size = BSP_LCD_W * UI_DRAW_LINES,
        .double_buffer = true,
        .hres = BSP_LCD_W,
        .vres = BSP_LCD_H,
        .color_format = LV_COLOR_FORMAT_RGB565,
        // esp_lvgl_port sets the panel mirror from this at start-up (the RGB driver mirrors
        // while copying into the frame buffer); touch is flipped in bsp.c.
        .rotation = {.mirror_x = BSP_ROTATE_180, .mirror_y = BSP_ROTATE_180},
        .flags = {.buff_spiram = true},
    };
    // Partial rendering copied into the panel's single frame buffer, as Waveshare's V4
    // BSP does. Direct mode on two frame buffers (avoid_tearing) showed a shifted,
    // flickering second image on the V4 board.
    lvgl_port_display_rgb_cfg_t rgb_cfg = {0};
    lv_display_t *disp = lvgl_port_add_disp_rgb(&disp_cfg, &rgb_cfg);
    if (bsp_touch()) {
        lvgl_port_touch_cfg_t touch = {.disp = disp, .handle = bsp_touch()};
        lvgl_port_add_touch(&touch);
    } else {
        ESP_LOGW(TAG, "no touch controller");
    }

    lvgl_port_lock(0);
    build_all(disp);
    go(scr_home);
    lv_timer_create(refresh, 250, NULL);
    lv_timer_create(nav_poll, 30, NULL);
    lvgl_port_unlock();
}
