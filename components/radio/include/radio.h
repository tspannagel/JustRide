// Who gets the shared 2.4 GHz radio: Bluetooth's search for missing sensors, or Wi-Fi.
// Connected sensors are never affected, only the search. Pure: times in ms, any start value.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// After power-on sensors go first, Wi-Fi starts when they are linked or nothing more turns up
#define RADIO_FIRST_MIN_MS 6000
#define RADIO_FIRST_MAX_MS 15000
// While Wi-Fi is on: search 3 s of every 12 s (a quarter of the time, in short turns, so a
// sensor that is switched on waits seconds)
#define RADIO_SCAN_MS 3000
#define RADIO_HOLD_MS 9000
#define RADIO_JOIN_HOLD_MS 15000    // Wi-Fi joining: no search this long, then one turn
#define RADIO_AFTER_LINK_MS 4000    // a sensor linked: the others are probably awake too
#define RADIO_AFTER_LOSS_MS 20000   // a sensor dropped: look for it at once
#define RADIO_TURN_MAX_MS 20000

typedef enum { RADIO_WIFI_OFF, RADIO_WIFI_JOINING, RADIO_WIFI_ON } radio_wifi_t;

typedef struct {
    bool first;  // sensors-first time after power-on is running
    uint32_t first_ms, last_link_ms;
    radio_wifi_t wifi;
    bool hold;
    uint32_t since_ms;  // start of this turn or hold
    uint32_t turn_ms;   // length of this turn
} radio_t;

// Bluetooth is up: start the sensors-first time.
void radio_first_begin(radio_t *r, uint32_t now);
// True once when it is over and Wi-Fi may start. all_linked: no sensor is missing.
bool radio_first_done(radio_t *r, bool all_linked, uint32_t now);
// A sensor linked or dropped.
void radio_on_sensor(radio_t *r, bool linked, uint32_t now);
// Every control loop: true = no search for sensors now.
bool radio_hold(radio_t *r, radio_wifi_t wifi, uint32_t now);
