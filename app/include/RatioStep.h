/* Scaled encoder delta with fractional carry, used by the step ISR. */
#ifndef RATIO_STEP_H
#define RATIO_STEP_H

#include "Ramps.h"

/* error is in units of 1/ratioDen steps, so it means nothing under another
 * divisor: drop it (less than one step) rather than reinterpret it. */
__attribute__((always_inline)) static inline void
deltaPositionAndError(int32_t currentValue, int32_t ratioNum, int32_t ratioDen, deltaPosError_t *data) {
  if (data->errorDen != ratioDen) {
    data->error = 0;
    data->errorDen = ratioDen;
  }
  int32_t startValue = (int16_t) (currentValue - data->oldPosition) * ratioNum + data->error;
  data->oldPosition = currentValue;
  data->scaledDelta = (int32_t) (startValue / ratioDen);
  data->error = (int32_t) (startValue % ratioDen);
}

#endif
