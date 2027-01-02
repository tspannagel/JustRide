#include "radio.h"

void radio_first_begin(radio_t *r, uint32_t now)
{
    r->first = true;
    r->first_ms = now;
    r->last_link_ms = now;
}

bool radio_first_done(radio_t *r, bool all_linked, uint32_t now)
{
    if (!r->first) {
        return false;
    }
    uint32_t t = now - r->first_ms;
    bool quiet = t >= RADIO_FIRST_MIN_MS && now - r->last_link_ms >= RADIO_AFTER_LINK_MS;
    if (!all_linked && !quiet && t < RADIO_FIRST_MAX_MS) {
        return false;
    }
    r->first = false;
    return true;
}

static void begin_turn(radio_t *r, uint32_t len, uint32_t now)
{
    r->hold = false;
    r->since_ms = now;
    r->turn_ms = len;
}

void radio_on_sensor(radio_t *r, bool linked, uint32_t now)
{
    if (linked) {
        r->last_link_ms = now;
    }
    if (r->wifi != RADIO_WIFI_ON) {
        return;  // off: searching anyway; joining: bounded, don't disturb it
    }
    uint32_t len = linked ? RADIO_AFTER_LINK_MS : RADIO_AFTER_LOSS_MS;
    if (r->hold) {
        begin_turn(r, len, now);
        return;
    }
    len += now - r->since_ms;
    if (len > RADIO_TURN_MAX_MS) {
        len = RADIO_TURN_MAX_MS;
    }
    if (len > r->turn_ms) {
        r->turn_ms = len;
    }
}

bool radio_hold(radio_t *r, radio_wifi_t wifi, uint32_t now)
{
    bool changed = wifi != r->wifi;
    r->wifi = wifi;
    if (wifi == RADIO_WIFI_OFF) {
        r->hold = false;
    } else if (changed && wifi == RADIO_WIFI_JOINING) {
        r->hold = true;
        r->since_ms = now;
    } else if (changed) {
        begin_turn(r, RADIO_SCAN_MS, now);  // joined (or own access point): sensors have waited
    } else if (r->hold) {
        if (now - r->since_ms >= (wifi == RADIO_WIFI_JOINING ? RADIO_JOIN_HOLD_MS : RADIO_HOLD_MS)) {
            begin_turn(r, RADIO_SCAN_MS, now);
        }
    } else if (now - r->since_ms >= r->turn_ms) {
        r->hold = true;
        r->since_ms = now;
    }
    return r->hold;
}
