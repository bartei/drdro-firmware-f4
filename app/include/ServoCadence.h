#ifndef SERVO_CADENCE_H
#define SERVO_CADENCE_H

#include <stdint.h>

static inline uint16_t servoPeriod(float clockFreq, float maxSpeed) {
  // Bound the division before converting its result to a uint16_t.
  if (maxSpeed >= clockFreq) return 1;
  if (!(maxSpeed > clockFreq / UINT16_MAX)) return UINT16_MAX;
  uint16_t period = (uint16_t)(clockFreq / maxSpeed);
  return period == 0 ? UINT16_MAX : period;
}

#endif
