// Virtual shifting in SIM mode: the rider feels the road at the virtual gear's speed (slope,
// rolling resistance and air drag), sent to the trainer as a grade. Pure C.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define VSHIFT_MAX_GEARS 30
#define VSHIFT_MASS_KG 89         // rider + bike, turns drag into a grade (SIM has no mass field)
#define VSHIFT_GRADE_MIN (-1000)  // -10.00 %
#define VSHIFT_GRADE_MAX 2000     // +20.00 %

typedef struct {
    uint8_t n;
    uint16_t ratio100[VSHIFT_MAX_GEARS];  // virtual ratios x100, ascending
    uint16_t real_ratio100;               // the chain's real ratio x100 (34x17 = 200)
    uint8_t front, rear;                  // its teeth; 0: only the ratio is known
} gear_table_t;

// What the gear screen offers (gears.json may hold any table, see settings.c)
#define VSHIFT_GEARS_MIN 6
#define VSHIFT_LOW_MIN 50      // lightest gear, ratio x100
#define VSHIFT_LOW_MAX 150
#define VSHIFT_HIGH_MIN 250    // heaviest gear
#define VSHIFT_HIGH_MAX 700
#define VSHIFT_FRONT_MIN 20    // teeth
#define VSHIFT_FRONT_MAX 60
#define VSHIFT_REAR_MIN 9
#define VSHIFT_REAR_MAX 52
#define VSHIFT_REAL_MIN 50     // real ratio x100
#define VSHIFT_REAL_MAX 600

// n gears in equal steps (each the same % harder) from low100 to high100, clamped to the
// limits above. Replaces the table, keeps the real gear.
void vshift_set_range(gear_table_t *g, int n, int low100, int high100);
// The gear the chain is in. False (nothing changed) if out of the limits above.
bool vshift_set_real(gear_table_t *g, int front, int rear);
// Its teeth; if only the ratio is known, the cog that comes closest with 34 teeth in front.
void vshift_teeth(const gear_table_t *g, int *front, int *rear);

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
