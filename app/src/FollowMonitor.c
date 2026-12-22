/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * See FollowMonitor.h.
 *
 * Invariant: shared->follow changes only with the scheduler locked, so the
 * monitor task and the protocol task never see each other's half-done update.
 * The step ISR keeps running and never touches shared->follow.
 */
#include <stddef.h>
#include "cmsis_os2.h"
#include "FollowMonitor.h"

#define SAMPLE_TRIES 8

/* Read emitted steps and encoder position as one pair without masking the step
 * ISR. The ISR stores a new executionIntervalCurrent on every entry, so an
 * unchanged stamp means it did not run between the two reads. */
static int coherentSample(const rampsSharedData_t *sh, int scale, uint32_t *steps, int32_t *pos) {
  const volatile rampsSharedData_t *v = sh;
  for (int i = 0; i < SAMPLE_TRIES; i++) {
    uint32_t stamp = v->executionIntervalCurrent;
    uint32_t s = v->servo.currentSteps;          /* emitted, not desiredSteps */
    int32_t  p = v->scales[scale].position;
    if (v->executionIntervalCurrent == stamp) {
      *steps = s;
      *pos = p;
      return 0;
    }
  }
  return -1;
}

int FollowMonitorStart(rampsSharedData_t *shared, const followConfig_t *cfg,
                       const uint32_t *refSteps, const int32_t *refPos) {
  if (cfg->scale >= SCALES_COUNT || !FollowConfigValid(cfg)) return -1;
  uint32_t steps;
  int32_t pos;
  int rc = -2;
  int32_t lock = osKernelLock();
  if (coherentSample(shared, cfg->scale, &steps, &pos) == 0)
    rc = FollowErrorStart(&shared->follow, cfg, refSteps ? *refSteps : steps,
                          refPos ? *refPos : pos, steps, pos);
  osKernelRestoreLock(lock);
  return rc;
}

void FollowMonitorStop(rampsSharedData_t *shared) {
  int32_t lock = osKernelLock();
  shared->follow = (followError_t){0};
  osKernelRestoreLock(lock);
}

void FollowMonitorPoll(rampsSharedData_t *shared) {
  uint32_t steps;
  int32_t pos;
  int32_t lock = osKernelLock();
  if (shared->follow.valid && coherentSample(shared, shared->follow.scale, &steps, &pos) == 0)
    FollowErrorUpdate(&shared->follow, steps, pos);
  osKernelRestoreLock(lock);
}

void FollowMonitorPositionRewritten(rampsSharedData_t *shared, int scale) {
  int32_t lock = osKernelLock();
  if (shared->follow.valid && shared->follow.scale == scale)
    FollowErrorInvalidate(&shared->follow);
  osKernelRestoreLock(lock);
}
