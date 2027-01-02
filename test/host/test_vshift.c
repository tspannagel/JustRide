#include <stdlib.h>
#include "test.h"
#include "vshift.h"

// Watts the rider feels: the trainer's road (sent grade, its own rolling resistance and drag)
static double watts(const gear_table_t *g, int gear, int grade, int rpm)
{
    double vt = rpm / 60.0 * g->real_ratio100 / 100 * 2.105;
    int cmd = vshift_grade(g, gear, (int16_t)grade, 40, 51, (int32_t)(vt * 360));
    return ((cmd + 40) / 10000.0 * VSHIFT_MASS_KG * 9.81 + 0.255 * vt * vt) * vt;
}

static void test_feel(void)
{
    gear_table_t g;
    vshift_default(&g);
    // A higher gear is never easier: climb, flat, descent, slow and fast
    for (int grade = -1000; grade <= 2000; grade += 50) {
        for (int v = 0; v <= 6000; v += 250) {
            for (int i = 1; i < g.n; i++) {
                CHECK(vshift_grade(&g, i, (int16_t)grade, 40, 51, v) >= vshift_grade(&g, i - 1, (int16_t)grade, 40, 51, v));
            }
        }
    }
    // Flat at 85 rpm: every shift up from the middle is clearly felt
    for (int i = 11; i < 19; i++) {
        CHECK(watts(&g, i + 1, 0, 85) > watts(&g, i, 0, 85) * 1.15);
    }
    // The power of the real road at that speed: 85 rpm, ratio 3.0 = 32.2 km/h, about 215 W
    gear_table_t t = {.n = 1, .ratio100 = {300}, .real_ratio100 = 200};
    double w = watts(&t, 0, 0, 85);
    CHECK(w > 205 && w < 225);
    // Real gear: the road as it is, at any speed
    gear_table_t one = {.n = 1, .ratio100 = {200}, .real_ratio100 = 200};
    CHECK_EQ(vshift_grade(&one, 0, 300, 40, 51, 3000), 300);
    CHECK_EQ(vshift_grade(&one, 0, -300, 40, 51, 3000), -300);
    CHECK_EQ(vshift_speed(&t, 0, 2000), 3000);
    CHECK_EQ(vshift_speed(&t, 0, -1), -1);
    if (getenv("GEARS")) {
        for (int i = 0; i < g.n; i++) {
            printf("%2d  %4.1f km/h  flat %4.0f W  +5%% %4.0f W  -3%% %4.0f W\n", i + 1,
                   85 / 60.0 * g.ratio100[i] / 100 * 2.105 * 3.6, watts(&g, i, 0, 85), watts(&g, i, 500, 85), watts(&g, i, -300, 85));
        }
    }
}

int main(void)
{
    gear_table_t g;
    vshift_default(&g);
    CHECK_EQ(g.n, 24);
    CHECK_EQ(g.ratio100[0], 75);
    CHECK_EQ(g.ratio100[23], 550);
    for (int i = 1; i < g.n; i++) {
        CHECK(g.ratio100[i] > g.ratio100[i - 1]);
    }

    int n = vshift_neutral_gear(&g);
    CHECK(g.ratio100[n] >= 190 && g.ratio100[n] <= 210);

    // 0.01 % grade and 0.0001 Crr are the same unit (1e-4), so they add directly.
    // Real gear (k = 1): grade unchanged.
    gear_table_t one = {.n = 1, .ratio100 = {200}, .real_ratio100 = 200};
    CHECK_EQ(vshift_grade(&one, 0, 300, 40, 51, 0), 300);
    // k = 2 at 3 %: (300 + 40) * 2 - 40 = 640 (6.40 %)
    gear_table_t two = {.n = 1, .ratio100 = {400}, .real_ratio100 = 200};
    CHECK_EQ(vshift_grade(&two, 0, 300, 40, 51, 0), 640);
    // k = 0.5 at 0 %: (0 + 40) * 0.5 - 40 = -20
    gear_table_t half = {.n = 1, .ratio100 = {100}, .real_ratio100 = 200};
    CHECK_EQ(vshift_grade(&half, 0, 0, 40, 51, 0), -20);

    // Clamps: steep climb in the biggest gear, steep descent
    CHECK_EQ(vshift_grade(&g, 23, 1500, 40, 51, 0), VSHIFT_GRADE_MAX);
    CHECK_EQ(vshift_grade(&g, 23, -1500, 40, 51, 0), VSHIFT_GRADE_MIN);
    // Out-of-range gear index is clamped, not read out of bounds
    CHECK_EQ(vshift_grade(&g, 99, 0, 40, 51, 0), vshift_grade(&g, 23, 0, 40, 51, 0));
    CHECK_EQ(vshift_grade(&g, -5, 0, 40, 51, 0), vshift_grade(&g, 0, 0, 40, 51, 0));
    test_feel();
    return test_summary("vshift");
}
