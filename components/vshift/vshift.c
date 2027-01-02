#include "vshift.h"

#include <math.h>
#include <stdlib.h>

#define DEFAULT_GEARS 24
#define DEFAULT_LOW 0.75
#define DEFAULT_HIGH 5.5

void vshift_default(gear_table_t *g)
{
    g->n = DEFAULT_GEARS;
    g->real_ratio100 = 200;
    double step = pow(DEFAULT_HIGH / DEFAULT_LOW, 1.0 / (DEFAULT_GEARS - 1));
    for (int i = 0; i < DEFAULT_GEARS; i++) {
        g->ratio100[i] = (uint16_t)lround(DEFAULT_LOW * pow(step, i) * 100);
    }
}

int vshift_neutral_gear(const gear_table_t *g)
{
    int best = 0;
    for (int i = 1; i < g->n; i++) {
        if (abs(g->ratio100[i] - g->real_ratio100) < abs(g->ratio100[best] - g->real_ratio100)) {
            best = i;
        }
    }
    return best;
}

static double ratio_k(const gear_table_t *g, int gear)
{
    if (g->n == 0 || g->real_ratio100 == 0) {
        return 1;
    }
    gear = gear < 0 ? 0 : gear >= g->n ? g->n - 1 : gear;
    return (double)g->ratio100[gear] / g->real_ratio100;
}

int32_t vshift_speed(const gear_table_t *g, int gear, int32_t speed_kmh100)
{
    return speed_kmh100 <= 0 ? speed_kmh100 : (int32_t)lround(speed_kmh100 * ratio_k(g, gear));
}

int16_t vshift_grade(const gear_table_t *g, int gear, int16_t grade, uint8_t crr, uint8_t cw, int32_t speed_kmh100)
{
    double k = ratio_k(g, gear);
    double vt = speed_kmh100 > 0 ? speed_kmh100 / 360.0 : 0;  // m/s
    // Drag as a grade (0.01 %): what the trainer simulates itself, and on the virtual road
    double own = 0.5 * (cw / 100.0) * vt * vt / (VSHIFT_MASS_KG * 9.81) * 10000;
    double road = grade + crr + own * k * k;  // 0.01 % and 0.0001 are the same scale
    // Same power at k times the speed: the force at the trainer's wheel is k times the road's.
    // A road that pushes isn't scaled: a bigger gear would push more, i.e. shifting up would
    // make a descent easier.
    double cmd = (road > 0 ? road * k : road) - own - crr;
    long v = cmd < VSHIFT_GRADE_MIN ? VSHIFT_GRADE_MIN : cmd > VSHIFT_GRADE_MAX ? VSHIFT_GRADE_MAX : lround(cmd);
    return (int16_t)v;
}
