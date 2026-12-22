/*
 * Host-side reference for a ratio matrix. Test code only: the firmware does not use it.
 *
 * Each cell turns one input's count delta into output steps and keeps its own
 * remainder. A row's output for a tick is the sum of its cells.
 *
 * Rounding copies deltaPositionAndError() in src/Ramps.c: C division truncates
 * toward zero, so the remainder takes the sign of the dividend. This records
 * today's behaviour; it does not settle the v1.10 rounding rule.
 *
 * A disabled cell is skipped: it adds no steps and its carry is not touched.
 *
 * The firmware differs today. SynchroRefreshTimerIsr() calls
 * deltaPositionAndError() for every scale on every tick and tests syncEnable
 * only when adding the result to servo.desiredSteps. A disabled scale therefore
 * consumes its input, discards the whole steps and still advances its carry.
 * Enabling it releases none of the discarded steps, but the leftover carry can
 * move the output by up to one step after enabling.
 *
 * Not modelled: changing a ratio, or enabling or disabling a cell, mid-run.
 * What should happen to the carry then is undecided. Cells are fixed for a
 * whole run.
 */
#ifndef MATRIX_REF_H
#define MATRIX_REF_H

#include <stdbool.h>
#include <stdint.h>

#define MREF_OUTPUTS 2
#define MREF_INPUTS  2

typedef struct {
  bool    enabled;
  int32_t num, den;      /* output steps per input count; sign in num, den > 0 */
} mref_cell_t;

typedef struct { mref_cell_t cell[MREF_OUTPUTS][MREF_INPUTS]; } mref_matrix_t;

/* Zero-initialise before the first tick. */
typedef struct { int64_t rem[MREF_OUTPUTS][MREF_INPUTS]; } mref_carry_t;

/* Add one input delta to *rem and return the whole steps it now holds. */
static inline int32_t mref_cell_step(const mref_cell_t *c, int32_t delta, int64_t *rem) {
  int64_t total = (int64_t)delta * c->num + *rem;
  *rem = total % c->den;
  return (int32_t)(total / c->den);
}

/* One tick: delta[] is counts per input, steps[] receives steps per output. */
static inline void mref_step(const mref_matrix_t *m, mref_carry_t *carry,
                             const int32_t delta[MREF_INPUTS], int32_t steps[MREF_OUTPUTS]) {
  for (int o = 0; o < MREF_OUTPUTS; o++) {
    steps[o] = 0;
    for (int i = 0; i < MREF_INPUTS; i++) {
      if (!m->cell[o][i].enabled) continue;
      steps[o] += mref_cell_step(&m->cell[o][i], delta[i], &carry->rem[o][i]);
    }
  }
}

#endif
