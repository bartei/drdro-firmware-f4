/**
 * Copyright © 2026 <Stefano Bertelli>
 * GPL-3.0-or-later. See LICENSE.
 *
 * Connects FollowError to the live register image: samples emitted steps and the
 * feedback encoder outside the step ISR. Reads motion state; writes only
 * shared->follow. See docs/following_error.md.
 */
#ifndef FOLLOW_MONITOR_H
#define FOLLOW_MONITOR_H

#include "Ramps.h"

/** Capture the reference (refSteps/refPos NULL: the current sample) and start
 *  monitoring. Returns 0 ok, -1 invalid config, -2 no coherent sample. On
 *  failure shared->follow is unchanged. */
int FollowMonitorStart(rampsSharedData_t *shared, const followConfig_t *cfg,
                       const uint32_t *refSteps, const int32_t *refPos);

/** Stop monitoring and clear the configuration. */
void FollowMonitorStop(rampsSharedData_t *shared);

/** Periodic sample; call from a task. */
void FollowMonitorPoll(rampsSharedData_t *shared);

/** The host rewrote scales[scale].position: drop a reference that depends on it. */
void FollowMonitorPositionRewritten(rampsSharedData_t *shared, int scale);

#endif /* FOLLOW_MONITOR_H */
