#include "vshift.h"

#include <math.h>
#include <stdlib.h>

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void vshift_set_range(gear_table_t *g, int n, int low100, int high100)
{
    n = clampi(n, VSHIFT_GEARS_MIN, VSHIFT_MAX_GEARS);
    double low = clampi(low100, VSHIFT_LOW_MIN, VSHIFT_LOW_MAX);
    double high = clampi(high100, VSHIFT_HIGH_MIN, VSHIFT_HIGH_MAX);
    double step = pow(high / low, 1.0 / (n - 1));
    g->n = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        g->ratio100[i] = (uint16_t)lround(low * pow(step, i));
    }
}

bool vshift_set_real(gear_table_t *g, int front, int rear)
{
    if (front < VSHIFT_FRONT_MIN || front > VSHIFT_FRONT_MAX || rear < VSHIFT_REAR_MIN || rear > VSHIFT_REAR_MAX) {
        return false;
    }
    long ratio100 = lround(100.0 * front / rear);
    if (ratio100 < VSHIFT_REAL_MIN || ratio100 > VSHIFT_REAL_MAX) {
        return false;
    }
    g->real_ratio100 = (uint16_t)ratio100;
    g->front = (uint8_t)front;
    g->rear = (uint8_t)rear;
    return true;
}

void vshift_teeth(const gear_table_t *g, int *front, int *rear)
{
    *front = g->front ? g->front : 34;
    *rear = g->front ? g->rear : clampi((int)lround(3400.0 / g->real_ratio100), VSHIFT_REAR_MIN, VSHIFT_REAR_MAX);
}

void vshift_default(gear_table_t *g)
{
    vshift_set_range(g, 24, 75, 550);
    vshift_set_real(g, 34, 17);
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
