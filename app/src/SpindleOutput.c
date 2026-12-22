/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * Spindle output backend. The default build is a mock: it records the level and
 * touches no GPIO. Only the bench environment defines SPINDLE_BENCH_GPIO, which
 * also drives SPARE_3 (PA4, active high) for a logic analyser. Pin, polarity and
 * drive interface are unconfirmed: do not connect a spindle drive.
 */
#include "Spindle.h"
#ifdef SPINDLE_BENCH_GPIO
#include "Ramps.h"                  /* SPARE_3; RampsStart() makes it an output */
#endif

static bool sLevel;

void SpindleOutputWrite(bool run) {
  sLevel = run;
#ifdef SPINDLE_BENCH_GPIO
  if (run) gpioSet(SPARE_3_GPIO_PORT, SPARE_3_PIN);
  else     gpioReset(SPARE_3_GPIO_PORT, SPARE_3_PIN);
#endif
}

bool SpindleOutputLevel(void) { return sLevel; }

const char *SpindleOutputName(void) {
#ifdef SPINDLE_BENCH_GPIO
  return "pa4";
#else
  return "mock";
#endif
}
