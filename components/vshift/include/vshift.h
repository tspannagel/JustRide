// Virtual shifting in SIM mode: the rider feels the road at the virtual gear's speed (slope,
// rolling resistance and air drag), sent to the trainer as a grade. Pure C.
#pragma once

#include <stdint.h>

#define VSHIFT_MAX_GEARS 30
#define VSHIFT_MASS_KG 89         // rider + bike, turns drag into a grade (SIM has no mass field)
#define VSHIFT_GRADE_MIN (-1000)  // -10.00 %
#define VSHIFT_GRADE_MAX 2000     // +20.00 %

typedef struct {
    uint8_t n;
    uint16_t ratio100[VSHIFT_MAX_GEARS];  // virtual ratios x100, ascending
    uint16_t real_ratio100;               // the chain's real ratio x100 (34x17 = 200)
} gear_table_t;

// 24 gears, geometric 0.75 .. 5.5, real ratio 2.00.
void vshift_default(gear_table_t *g);

// Index of the gear closest to the real ratio (feels like no virtual shifting).
int vshift_neutral_gear(const gear_table_t *g);

// The SIM grade (0.01 %, clamped -10..+20 %) for a road grade in this gear. k = virtual / real
// ratio; the virtual road is ridden at k times the trainer's speed. At the same trainer speed a
// higher gear is never easier, also downhill. grade in 0.01 %, crr in 0.0001, cw in 0.01 kg/m
// (as sent to the trainer), speed_kmh100 from the trainer (<= 0: no drag).
int16_t vshift_grade(const gear_table_t *g, int gear, int16_t grade, uint8_t crr, uint8_t cw, int32_t speed_kmh100);

// Road speed in this gear from the trainer's (unknown, < 0, stays unknown).
int32_t vshift_speed(const gear_table_t *g, int gear, int32_t speed_kmh100);
