/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * Spindle run request: turns explicit operator events into one on/off output.
 * See docs/spindle_request.md.
 *
 * The invariant: the output turns on only because of a START event that arrives
 * while no stop is held. Nothing remembers a refused START, and the state lives
 * outside the settings image, so boot, save, load and reconnect cannot make one.
 *
 * Only the protocol task may call these; there is no locking.
 */
#ifndef DRDRO_SPINDLE_H
#define DRDRO_SPINDLE_H

#include <stdbool.h>

#define SPINDLE_EV_START   0x1U
#define SPINDLE_EV_STOP    0x2U   /* drop the request and hold the stop */
#define SPINDLE_EV_RELEASE 0x4U   /* clear the held stop; never starts   */

/* A `spindle start` line with a longer silence than this between any two of its
 * bytes, terminator included, is refused: an unterminated start left in the
 * receive buffer must not run when a newline turns up later. Short enough to
 * catch a reconnect, long enough to type the command by hand. */
#define SPINDLE_START_MAX_GAP_MS 1000U

typedef struct {
  bool run;        /* commanded output, not proof of rotation */
  bool stopHeld;
} spindleState_t;

/** Apply simultaneous events to `s`. STOP beats RELEASE, which beats START.
 *  Returns false if a START was asked for and did not leave the output on. */
bool SpindleStep(spindleState_t *s, unsigned events);

/** Request off, no stop held; drives the output off. Call at boot. */
void SpindleInit(void);

/** SpindleStep() on the live state, then drive the output to match. */
bool SpindleRequest(unsigned events);

const spindleState_t *SpindleState(void);

/* ---- output backend (SpindleOutput.c) ------------------------------------ */
void        SpindleOutputWrite(bool run);
bool        SpindleOutputLevel(void);    /* last level written            */
const char *SpindleOutputName(void);     /* "mock", or "pa4" bench build  */

#endif /* DRDRO_SPINDLE_H */
