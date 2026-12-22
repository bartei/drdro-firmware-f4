/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * Spindle run-request state machine. See Spindle.h.
 */
#include "Spindle.h"

static spindleState_t sState;

bool SpindleStep(spindleState_t *s, unsigned events) {
  if (events & SPINDLE_EV_STOP) {
    s->stopHeld = true;
    s->run = false;
  } else if (events & SPINDLE_EV_RELEASE) {
    s->stopHeld = false;              /* run is already off: STOP cleared it */
  } else if ((events & SPINDLE_EV_START) && !s->stopHeld) {
    s->run = true;
  }
  return !(events & SPINDLE_EV_START) || s->run;
}

void SpindleInit(void) {
  sState.run = false;
  sState.stopHeld = false;
  SpindleOutputWrite(false);
}

bool SpindleRequest(unsigned events) {
  bool accepted = SpindleStep(&sState, events);
  SpindleOutputWrite(sState.run);
  return accepted;
}

const spindleState_t *SpindleState(void) { return &sState; }
