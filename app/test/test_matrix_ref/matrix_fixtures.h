/*
 * Matrix fixture and its expected steps, worked by hand. Do not regenerate these
 * numbers from matrix_ref.h: they are the independent check on it.
 *
 *                 input A           input B
 *   output X      +1/3              -2/5
 *   output Z      +3/4              disabled (holds 5/1, so using it shows up)
 *
 * X sums two inputs. A feeds both X and Z.
 *
 * Per cell: total = delta*num + rem;  q = total/den (toward zero);  rem = total - q*den.
 * Written below as  total -> q r rem.
 *
 * tick  dA  dB | X<-A (/3)     | X<-B (/5)        | Z<-A (/4)         |  X   Z
 *   0   +2  +1 |  2 -> 0 r  2  |  -2 ->  0 r -2   |   6 ->  1 r  2    |  0  +1
 *   1   +2  +1 |  4 -> 1 r  1  |  -4 ->  0 r -4   |   8 ->  2 r  0    | +1  +2
 *   2   +2  +2 |  3 -> 1 r  0  |  -8 -> -1 r -3   |   6 ->  1 r  2    |  0  +1
 *   3   -1  +3 | -1 -> 0 r -1  |  -9 -> -1 r -4   |  -1 ->  0 r -1    | -1   0   A reverses
 *   4   -4  -2 | -5 ->-1 r -2  |   0 ->  0 r  0   | -13 -> -3 r -1    | -1  -3   B reverses
 *   5   -3  -5 | -5 ->-1 r -2  |  10 ->  2 r  0   | -10 -> -2 r -2    | +1  -2
 *   6   +2   0 |  0 -> 0 r  0  |   0 ->  0 r  0   |   4 ->  1 r  0    |  0  +1   A reverses
 *
 * Both inputs end where they started (sum dA = 0, sum dB = 0), so every
 * remainder and both accumulated outputs end at 0.
 */
#ifndef MATRIX_FIXTURES_H
#define MATRIX_FIXTURES_H

#include "matrix_ref.h"

enum { OUT_X, OUT_Z };
enum { IN_A, IN_B };

static const mref_matrix_t kMatrix = { .cell = {
  [OUT_X] = { [IN_A] = { true, 1, 3 }, [IN_B] = { true,  -2, 5 } },
  [OUT_Z] = { [IN_A] = { true, 3, 4 }, [IN_B] = { false,  5, 1 } },
} };

typedef struct {
  int32_t delta[MREF_INPUTS];               /* counts */
  int32_t steps[MREF_OUTPUTS];              /* this tick */
  int32_t position[MREF_OUTPUTS];           /* accumulated after this tick */
  int32_t rem[MREF_OUTPUTS][MREF_INPUTS];   /* after this tick */
} mref_tick_t;

#define TICKS 7
static const mref_tick_t kTicks[TICKS] = {
  /*  dA  dB      X   Z     posX posZ     rem X{A,B}   rem Z{A,B} */
  { { 2,  1 }, {  0,  1 }, {  0,  1 }, { {  2, -2 }, {  2, 0 } } },
  { { 2,  1 }, {  1,  2 }, {  1,  3 }, { {  1, -4 }, {  0, 0 } } },
  { { 2,  2 }, {  0,  1 }, {  1,  4 }, { {  0, -3 }, {  2, 0 } } },
  { {-1,  3 }, { -1,  0 }, {  0,  4 }, { { -1, -4 }, { -1, 0 } } },
  { {-4, -2 }, { -1, -3 }, { -1,  1 }, { { -2,  0 }, { -1, 0 } } },
  { {-3, -5 }, {  1, -2 }, {  0, -1 }, { { -2,  0 }, { -2, 0 } } },
  { { 2,  0 }, {  0,  1 }, {  0,  0 }, { {  0,  0 }, {  0, 0 } } },
};

#endif
