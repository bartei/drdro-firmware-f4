/*
 * Checks the host-side matrix reference against hand-worked vectors, and checks
 * that those vectors reject a wrong sign or a shared remainder.
 * Run: pio test -d app -e native
 */
#include <unity.h>
#include <stdio.h>
#include "matrix_fixtures.h"
#include "SettingsStore.h"

/* The native env links Protocol.c into every suite. Nothing here calls it; these
 * only satisfy the linker. */
void    SettingsApply(rampsSharedData_t *s)      { (void)s; }
int     SettingsSave(const rampsSharedData_t *s) { (void)s; return 0; }
int     SettingsLoad(rampsSharedData_t *s)       { (void)s; return 0; }
int     SettingsBankSet(uint8_t bank)            { (void)bank; return 0; }
uint8_t SettingsActiveBank(void)                 { return 0; }
void    EnterBootloader(void)                    { }
void    setScaleFilter(TIM_HandleTypeDef *t, uint16_t f) { (void)t; (void)f; }
void    MockUartCapture(const uint8_t *d, uint16_t n)    { (void)d; (void)n; }

uint32_t HAL_GetTick(void) { return 0; }
int mockKernelLockDepth;
void setUp(void)    {}
void tearDown(void) {}

typedef void (*step_fn)(const mref_matrix_t *, mref_carry_t *, const int32_t *, int32_t *);

typedef struct { int tick, output; int32_t got; } mismatch_t;   /* tick -1: all matched */

/* Run the fixture inputs and report the first per-tick step count that differs. */
static mismatch_t first_mismatch(const mref_matrix_t *m, step_fn step) {
  mref_carry_t carry = {0};
  for (int t = 0; t < TICKS; t++) {
    int32_t steps[MREF_OUTPUTS];
    step(m, &carry, kTicks[t].delta, steps);
    for (int o = 0; o < MREF_OUTPUTS; o++)
      if (steps[o] != kTicks[t].steps[o]) return (mismatch_t){ t, o, steps[o] };
  }
  return (mismatch_t){ -1, -1, 0 };
}

#define ASSERT_REJECTED(mm, t, o, value) do {   \
    TEST_ASSERT_EQUAL_INT((t), (mm).tick);      \
    TEST_ASSERT_EQUAL_INT((o), (mm).output);    \
    TEST_ASSERT_EQUAL_INT32((value), (mm).got); \
  } while (0)

/* ---- the reference matches the hand-worked table -------------------------- */
static void test_matrix_matches_hand_vectors(void) {
  mref_carry_t carry = {0};
  int32_t position[MREF_OUTPUTS] = {0};
  for (int t = 0; t < TICKS; t++) {
    int32_t steps[MREF_OUTPUTS];
    char msg[32];
    mref_step(&kMatrix, &carry, kTicks[t].delta, steps);
    for (int o = 0; o < MREF_OUTPUTS; o++) {
      snprintf(msg, sizeof(msg), "tick %d output %d", t, o);
      position[o] += steps[o];
      TEST_ASSERT_EQUAL_INT32_MESSAGE(kTicks[t].steps[o],    steps[o],    msg);
      TEST_ASSERT_EQUAL_INT32_MESSAGE(kTicks[t].position[o], position[o], msg);
      for (int i = 0; i < MREF_INPUTS; i++)
        TEST_ASSERT_EQUAL_INT32_MESSAGE(kTicks[t].rem[o][i], (int32_t)carry.rem[o][i], msg);
    }
  }
}

/* A disabled cell adds nothing, although it holds 5/1, and keeps its carry.
 * Any update of a /1 cell leaves remainder 0, so preload a 3 that must survive. */
static void test_disabled_cell_contributes_nothing(void) {
  mref_carry_t carry = { .rem = { [OUT_Z] = { [IN_B] = 3 } } };
  int32_t delta[MREF_INPUTS] = { 0, 7 }, steps[MREF_OUTPUTS];
  mref_step(&kMatrix, &carry, delta, steps);
  TEST_ASSERT_EQUAL_INT32(0, steps[OUT_Z]);     /* B feeds only the disabled Z cell */
  TEST_ASSERT_EQUAL_INT32(-2, steps[OUT_X]);    /* 7*-2 = -14 -> -2 r -4 */
  TEST_ASSERT_EQUAL_INT32(3, (int32_t)carry.rem[OUT_Z][IN_B]);
}

/* Per-cell carry rounds each contribution before summing: two half steps make 0,
 * not 1. */
static void test_half_steps_in_one_row_do_not_combine(void) {
  const mref_matrix_t m = { .cell = { [OUT_X] = { { true, 1, 2 }, { true, 1, 2 } } } };
  mref_carry_t carry = {0};
  int32_t delta[MREF_INPUTS] = { 1, 1 }, steps[MREF_OUTPUTS];
  mref_step(&m, &carry, delta, steps);
  TEST_ASSERT_EQUAL_INT32(0, steps[OUT_X]);
}

/* ---- rounding, as Ramps.c does it today ----------------------------------- */

/* 1/3, three ticks of -1: totals -1, -2, -3 give 0, 0, -1.
 * Floor division would give -1, 0, 0. */
static void test_negative_delta_truncates_toward_zero(void) {
  const mref_cell_t c = { true, 1, 3 };
  int64_t rem = 0;
  TEST_ASSERT_EQUAL_INT32( 0, mref_cell_step(&c, -1, &rem));
  TEST_ASSERT_EQUAL_INT32( 0, mref_cell_step(&c, -1, &rem));
  TEST_ASSERT_EQUAL_INT32(-1, mref_cell_step(&c, -1, &rem));
  TEST_ASSERT_EQUAL_INT32( 0, (int32_t)rem);
}

/* 1/3, input at 2 counts by two routes. Direct: 2 -> 0 r 2, output 0.
 * Via 4: 4 -> 1 r 1, then -2+1 = -1 -> 0 r -1, output 1.
 * Returning to 0 gives output 0: -2-1 = -3 -> -1 r 0. */
static void test_output_depends_on_approach_direction(void) {
  const mref_cell_t c = { true, 1, 3 };
  int64_t direct = 0, via = 0;
  TEST_ASSERT_EQUAL_INT32(0, mref_cell_step(&c, 2, &direct));

  int32_t position = mref_cell_step(&c, 4, &via);
  position += mref_cell_step(&c, -2, &via);
  TEST_ASSERT_EQUAL_INT32(1, position);
  position += mref_cell_step(&c, -2, &via);
  TEST_ASSERT_EQUAL_INT32(0, position);
  TEST_ASSERT_EQUAL_INT32(0, (int32_t)via);
}

/* ---- the vectors reject wrong implementations ----------------------------- */
static void flip_sign_is_rejected(int o, int i, int tick, int32_t got) {
  mref_matrix_t m = kMatrix;
  m.cell[o][i].num = -m.cell[o][i].num;
  mismatch_t mm = first_mismatch(&m, mref_step);
  ASSERT_REJECTED(mm, tick, o, got);
}
static void test_rejects_wrong_sign_X_A(void) { flip_sign_is_rejected(OUT_X, IN_A, 1, -1); }
static void test_rejects_wrong_sign_X_B(void) { flip_sign_is_rejected(OUT_X, IN_B, 2,  2); }
static void test_rejects_wrong_sign_Z_A(void) { flip_sign_is_rejected(OUT_Z, IN_A, 0, -1); }

static void test_rejects_ignored_disable(void) {
  mref_matrix_t m = kMatrix;
  m.cell[OUT_Z][IN_B].enabled = true;
  mismatch_t mm = first_mismatch(&m, mref_step);
  ASSERT_REJECTED(mm, 0, OUT_Z, 6);           /* 1 from A + 5 from B */
}

/* Mutant: mref_step with the remainder slot chosen by the caller. */
static void step_shared(const mref_matrix_t *m, mref_carry_t *carry, const int32_t *delta,
                        int32_t *steps, bool per_output) {
  for (int o = 0; o < MREF_OUTPUTS; o++) {
    steps[o] = 0;
    for (int i = 0; i < MREF_INPUTS; i++) {
      if (!m->cell[o][i].enabled) continue;
      int64_t *rem = per_output ? &carry->rem[o][0] : &carry->rem[0][i];
      steps[o] += mref_cell_step(&m->cell[o][i], delta[i], rem);
    }
  }
}
static void step_rem_per_output(const mref_matrix_t *m, mref_carry_t *c, const int32_t *d, int32_t *s) {
  step_shared(m, c, d, s, true);
}
static void step_rem_per_input(const mref_matrix_t *m, mref_carry_t *c, const int32_t *d, int32_t *s) {
  step_shared(m, c, d, s, false);
}

/* tick 1: X<-A 2 -> 0 r 2; X<-B -2+2 = 0, so X is 0 where 1 is due. */
static void test_rejects_remainder_shared_along_row(void) {
  mismatch_t mm = first_mismatch(&kMatrix, step_rem_per_output);
  ASSERT_REJECTED(mm, 1, OUT_X, 0);
}
/* tick 0: X<-A leaves r 2; Z<-A 6+2 = 8 -> 2, so Z is 2 where 1 is due. */
static void test_rejects_remainder_shared_along_input(void) {
  mismatch_t mm = first_mismatch(&kMatrix, step_rem_per_input);
  ASSERT_REJECTED(mm, 0, OUT_Z, 2);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_matrix_matches_hand_vectors);
  RUN_TEST(test_disabled_cell_contributes_nothing);
  RUN_TEST(test_half_steps_in_one_row_do_not_combine);
  RUN_TEST(test_negative_delta_truncates_toward_zero);
  RUN_TEST(test_output_depends_on_approach_direction);
  RUN_TEST(test_rejects_wrong_sign_X_A);
  RUN_TEST(test_rejects_wrong_sign_X_B);
  RUN_TEST(test_rejects_wrong_sign_Z_A);
  RUN_TEST(test_rejects_ignored_disable);
  RUN_TEST(test_rejects_remainder_shared_along_row);
  RUN_TEST(test_rejects_remainder_shared_along_input);
  return UNITY_END();
}
