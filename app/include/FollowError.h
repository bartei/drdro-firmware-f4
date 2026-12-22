/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * Following error: has the feedback encoder travelled as far as the emitted step
 * pulses say it should have? Advisory only — nothing here can touch motion.
 * Pure calculation (no HAL, no RTOS), so it is native-testable.
 * See docs/following_error.md.
 */
#ifndef FOLLOW_ERROR_H
#define FOLLOW_ERROR_H

#include <stdint.h>

/* Bound on |num| and on den; keeps the int64 arithmetic in range. */
#define FOLLOW_RATIO_MAX 1000000

/* An all-zero struct is off. The 16/32-bit fields are read by the protocol
 * registry; the int64 travel accumulators are private. */
typedef struct {
  uint16_t valid;      /* 1: error/alarm describe the current reference */
  uint16_t alarm;      /* 1: |error| > tolerance. Not latched. */
  int32_t  error;      /* counts, measured - predicted; saturates at int32 */
  uint16_t scale;      /* feedback scale index (checked by the caller) */
  int32_t  num, den;   /* encoder counts per emitted step = num/den */
  uint32_t tolerance;  /* counts */
  uint32_t refSteps;   /* reference pair */
  int32_t  refPos;
  uint32_t steps;      /* last sample */
  int32_t  pos;
  int64_t  stepTravel; /* steps - refSteps, unwrapped */
  int64_t  posTravel;  /* pos - refPos, unwrapped */
} followError_t;

typedef struct {
  uint16_t scale;
  int32_t  num, den;
  uint32_t tolerance;
} followConfig_t;

/** 1 if num is nonzero with |num| <= FOLLOW_RATIO_MAX, den is in
 *  1..FOLLOW_RATIO_MAX and tolerance <= INT32_MAX. */
int FollowConfigValid(const followConfig_t *cfg);

/** Replace the whole state: configuration, reference pair and first sample.
 *  The sample must be within +/-2^31 of the reference. Returns -1 and leaves
 *  *f untouched if cfg is invalid. */
int FollowErrorStart(followError_t *f, const followConfig_t *cfg,
                     uint32_t refSteps, int32_t refPos, uint32_t steps, int32_t pos);

/** Accumulate travel since the previous sample and recompute error/alarm.
 *  Each counter must move less than 2^31 between samples. No-op unless valid. */
void FollowErrorUpdate(followError_t *f, uint32_t steps, int32_t pos);

/** The reference no longer means anything: clear valid/error/alarm, keep the
 *  configuration for the host to read. */
void FollowErrorInvalidate(followError_t *f);

#endif /* FOLLOW_ERROR_H */
