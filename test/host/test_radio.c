#include "radio.h"
#include "test.h"

#define STEP 50  // the control loop's pace

// Runs the loop for ms; returns the time spent searching, *longest = longest hold seen
static uint32_t run(radio_t *r, radio_wifi_t w, uint32_t *now, uint32_t ms, uint32_t *longest)
{
    uint32_t scan = 0, held = 0;
    for (uint32_t t = 0; t < ms; t += STEP, *now += STEP) {
        if (radio_hold(r, w, *now)) {
            held += STEP;
            if (longest && held > *longest) {
                *longest = held;
            }
        } else {
            held = 0;
            scan += STEP;
        }
    }
    return scan;
}

static void test_first(uint32_t t0)
{
    radio_t r = {0};
    CHECK(!radio_first_done(&r, true, t0));  // not begun: Wi-Fi isn't started by it
    radio_first_begin(&r, t0);
    CHECK(!radio_first_done(&r, false, t0 + RADIO_FIRST_MIN_MS - 1));
    CHECK(radio_first_done(&r, false, t0 + RADIO_FIRST_MIN_MS));  // nothing there
    CHECK(!radio_first_done(&r, false, t0 + RADIO_FIRST_MIN_MS + STEP));  // once only

    radio_first_begin(&r, t0);
    CHECK(radio_first_done(&r, true, t0 + 2500));  // all linked: no waiting

    radio_first_begin(&r, t0);
    radio_on_sensor(&r, true, t0 + 5000);  // one linked: the others get a little longer
    CHECK(!radio_first_done(&r, false, t0 + 8999));
    CHECK(radio_first_done(&r, false, t0 + 9000));

    radio_first_begin(&r, t0);
    radio_on_sensor(&r, true, t0 + 14000);
    CHECK(!radio_first_done(&r, false, t0 + 14999));
    CHECK(radio_first_done(&r, false, t0 + RADIO_FIRST_MAX_MS));  // Wi-Fi never waits longer
}

static void test_turns(uint32_t now)
{
    radio_t r = {0};
    uint32_t longest = 0;
    CHECK_EQ(run(&r, RADIO_WIFI_OFF, &now, 60000, NULL), 60000);  // riding: always
    CHECK_EQ(run(&r, RADIO_WIFI_JOINING, &now, 14000, NULL), 0);
    CHECK(!radio_hold(&r, RADIO_WIFI_ON, now));  // joined: sensors' turn
    uint32_t scan = run(&r, RADIO_WIFI_ON, &now, 240000, &longest);
    CHECK(scan >= 58000 && scan <= 62000);  // a quarter
    CHECK(longest <= RADIO_HOLD_MS);
    // A join that never ends (weak signal) doesn't shut sensors out
    longest = 0;
    scan = run(&r, RADIO_WIFI_JOINING, &now, 180000, &longest);
    CHECK(scan >= 29000 && longest <= RADIO_JOIN_HOLD_MS);
}

static void test_sensor(uint32_t now)
{
    radio_t r = {0};
    run(&r, RADIO_WIFI_ON, &now, RADIO_SCAN_MS + 1000, NULL);
    CHECK(r.hold);
    radio_on_sensor(&r, false, now);  // dropped while held: looked for at once
    CHECK_EQ(run(&r, RADIO_WIFI_ON, &now, RADIO_AFTER_LOSS_MS, NULL), RADIO_AFTER_LOSS_MS);
    CHECK(radio_hold(&r, RADIO_WIFI_ON, now));
    radio_on_sensor(&r, true, now);
    CHECK_EQ(run(&r, RADIO_WIFI_ON, &now, RADIO_AFTER_LINK_MS, NULL), RADIO_AFTER_LINK_MS);
    CHECK(radio_hold(&r, RADIO_WIFI_ON, now));
    // Events in a running turn can't stretch it past the limit: Wi-Fi gets its time
    radio_on_sensor(&r, false, now);
    for (int i = 0; i < 19; i++) {
        run(&r, RADIO_WIFI_ON, &now, 1000, NULL);
        radio_on_sensor(&r, i & 1, now);
    }
    run(&r, RADIO_WIFI_ON, &now, 1000, NULL);
    CHECK(radio_hold(&r, RADIO_WIFI_ON, now));
    // Joining isn't disturbed
    radio_hold(&r, RADIO_WIFI_JOINING, now);
    radio_on_sensor(&r, false, now);
    CHECK(radio_hold(&r, RADIO_WIFI_JOINING, now + 1000));
}

int main(void)
{
    test_first(0);
    test_first(UINT32_MAX - 7000);  // across the 49-day wrap
    test_turns(1000);
    test_turns(UINT32_MAX - 100000);
    test_sensor(1000);
    return test_summary("radio");
}
