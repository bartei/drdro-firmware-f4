/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * Accepted ranges for the float servo settings. The step ISR computes
 * (int32_t)(speed * interval + remainder), with interval in 100 MHz core cycles and
 * remainder below 1e8, so |speed| * interval must stay under about 2.04e9. TIM9 ticks
 * every 1000 cycles; SERVO_SPEED_MAX gives 1e8 per tick and tolerates an interval of
 * 20 ticks. Every path that writes these settings (`set`, flash load) checks them here,
 * so the ISR does not have to.
 */
#ifndef SERVOLIMITS_H
#define SERVOLIMITS_H

#include <string.h>
#include "Ramps.h"

#define SERVO_SPEED_MAX  100000.0f     /* steps/s: one step per TIM9 tick */
#define SERVO_ACC_MIN    1.0f          /* steps/s^2: 0 can never start or stop a ramp */
#define SERVO_ACC_MAX    10000000.0f   /* steps/s^2: full speed in 10 ms */

/* True if *v is finite and within [lo, hi]; rewrites -0 as 0. NaN, infinity and -0 are
 * tested on the bit pattern because -Ofast lets the compiler assume they do not occur. */
static inline int servoValueOk(float *v, float lo, float hi) {
  uint32_t bits;
  memcpy(&bits, v, sizeof(bits));
  if ((bits & 0x7F800000U) == 0x7F800000U) return 0;   /* NaN or infinity */
  if (bits == 0x80000000U) { bits = 0; memcpy(v, &bits, sizeof(bits)); }  /* -0 */
  return *v >= lo && *v <= hi;
}

/* Replace unusable stored settings with the power-on defaults. */
static inline void servoSettingsSanitize(servo_t *s) {
  if (!servoValueOk(&s->maxSpeed, 0.0f, SERVO_SPEED_MAX)) s->maxSpeed = 720.0f;
  if (!servoValueOk(&s->acceleration, SERVO_ACC_MIN, SERVO_ACC_MAX)) s->acceleration = 120.0f;
  if (!servoValueOk(&s->jogSpeed, -SERVO_SPEED_MAX, SERVO_SPEED_MAX)) s->jogSpeed = 0.0f;
  if (!servoValueOk(&s->indexSpeed, 0.0f, SERVO_SPEED_MAX)) s->indexSpeed = 0.0f;
}

#endif /* SERVOLIMITS_H */
