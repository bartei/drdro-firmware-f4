/* Carry behaviour of the step ISR's ratio calculation. */
#include <unity.h>
#include <string.h>
#include "RatioStep.h"
#include "SettingsStore.h"

/* Link-only stubs: the native env links Protocol.c into every suite. */
/* ---- SettingsStore stubs (real impl is HW-only; no flash here) ----------- */
void    SettingsApply(rampsSharedData_t *s)      { (void)s; }
int     SettingsSave(const rampsSharedData_t *s) { (void)s; return 0; }
int     SettingsLoad(rampsSharedData_t *s)       { (void)s; return 1; }
int     SettingsBankSet(uint8_t bank)            { (void)bank; return 0; }
uint8_t SettingsActiveBank(void)                 { return 0; }
void    EnterBootloader(void)                    { }   /* HW jump; stubbed for host tests */

/* ---- Scales stub (encoder filter reprogram; captured for assertions) ----- */
static TIM_HandleTypeDef *filtHandle; static uint16_t filtValue; static int filtCalls;
void setScaleFilter(TIM_HandleTypeDef *t, uint16_t f) { filtHandle = t; filtValue = f; filtCalls++; }

uint32_t HAL_GetTick(void) { return 0; }
void MockUartCapture(const uint8_t *d, uint16_t n) { (void)d; (void)n; }

static deltaPosError_t d;
int mockKernelLockDepth;
void setUp(void)    { memset(&d, 0, sizeof(d)); }
void tearDown(void) {}

static void test_carry_accumulates_at_one_divisor(void) {
  deltaPositionAndError(99, 1, 100, &d);
  TEST_ASSERT_EQUAL_INT32(0, d.scaledDelta);
  deltaPositionAndError(100, 1, 100, &d);
  TEST_ASSERT_EQUAL_INT32(1, d.scaledDelta);
}

static void test_divisor_change_emits_nothing_without_movement(void) {
  deltaPositionAndError(99, 1, 100, &d);      /* carry 99/100 */
  deltaPositionAndError(99, 1, 1, &d);
  TEST_ASSERT_EQUAL_INT32(0, d.scaledDelta);
  TEST_ASSERT_EQUAL_INT32(0, d.error);
}

static void test_negative_carry_accumulates_at_one_divisor(void) {
  deltaPositionAndError(-99, 1, 100, &d);     /* carry -99/100 */
  TEST_ASSERT_EQUAL_INT32(0, d.scaledDelta);
  TEST_ASSERT_EQUAL_INT32(-99, d.error);
  deltaPositionAndError(-100, 1, 100, &d);
  TEST_ASSERT_EQUAL_INT32(-1, d.scaledDelta);
  TEST_ASSERT_EQUAL_INT32(0, d.error);
}

static void test_divisor_change_drops_negative_carry(void) {
  deltaPositionAndError(-99, 1, 100, &d);
  deltaPositionAndError(-99, 1, 1, &d);
  TEST_ASSERT_EQUAL_INT32(0, d.scaledDelta);
  TEST_ASSERT_EQUAL_INT32(0, d.error);
}

static void test_numerator_change_keeps_carry(void) {
  deltaPositionAndError(50, 1, 100, &d);      /* carry 50/100 */
  deltaPositionAndError(51, 50, 100, &d);     /* +50/100 = 1 step */
  TEST_ASSERT_EQUAL_INT32(1, d.scaledDelta);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_carry_accumulates_at_one_divisor);
  RUN_TEST(test_divisor_change_emits_nothing_without_movement);
  RUN_TEST(test_negative_carry_accumulates_at_one_divisor);
  RUN_TEST(test_divisor_change_drops_negative_carry);
  RUN_TEST(test_numerator_change_keeps_carry);
  return UNITY_END();
}
