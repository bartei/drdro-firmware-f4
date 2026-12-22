/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * See FollowError.h and docs/following_error.md.
 */
#include <string.h>
#include "FollowError.h"

/* steps * num / den, rounded to nearest, halves away from zero (so forward and
 * reverse travel round alike). Splitting off the quotient keeps the product in
 * int64 for |steps| < 9e12 even at the largest num. */
static int64_t predictedTravel(int64_t steps, int32_t num, int32_t den) {
  int64_t whole = (steps / den) * num;
  int64_t part  = (steps % den) * num;          /* same sign as whole */
  int64_t half  = (part < 0) ? -(den / 2) : (den / 2);
  return whole + (part + half) / den;
}

static void evaluate(followError_t *f) {
  int64_t e = f->posTravel - predictedTravel(f->stepTravel, f->num, f->den);
  int64_t magnitude = (e < 0) ? -e : e;
  f->alarm = magnitude > (int64_t)f->tolerance;
  if (e > INT32_MAX) e = INT32_MAX;
  if (e < INT32_MIN) e = INT32_MIN;
  f->error = (int32_t)e;
}

int FollowConfigValid(const followConfig_t *cfg) {
  return cfg->num != 0 && cfg->num >= -FOLLOW_RATIO_MAX && cfg->num <= FOLLOW_RATIO_MAX
      && cfg->den >= 1 && cfg->den <= FOLLOW_RATIO_MAX
      && cfg->tolerance <= (uint32_t)INT32_MAX;
}

int FollowErrorStart(followError_t *f, const followConfig_t *cfg,
                     uint32_t refSteps, int32_t refPos, uint32_t steps, int32_t pos) {
  if (!FollowConfigValid(cfg)) return -1;
  memset(f, 0, sizeof(*f));
  f->scale     = cfg->scale;
  f->num       = cfg->num;
  f->den       = cfg->den;
  f->tolerance = cfg->tolerance;
  f->refSteps  = f->steps = refSteps;
  f->refPos    = f->pos   = refPos;
  f->valid     = 1;
  FollowErrorUpdate(f, steps, pos);
  return 0;
}

void FollowErrorUpdate(followError_t *f, uint32_t steps, int32_t pos) {
  if (!f->valid) return;
  /* unsigned subtraction: the difference stays right when a counter wraps */
  f->stepTravel += (int32_t)(steps - f->steps);
  f->posTravel  += (int32_t)((uint32_t)pos - (uint32_t)f->pos);
  f->steps = steps;
  f->pos   = pos;
  evaluate(f);
}

void FollowErrorInvalidate(followError_t *f) {
  f->valid = 0;
  f->alarm = 0;
  f->error = 0;
}
