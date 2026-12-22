/*
 * Native tests for the stored-image -> live-register conversion in SettingsStore.c.
 * The conversion is static, so the source file is included here; flash HAL calls
 * are stubbed because nothing below reads or writes flash.
 * Run: pio test -e native
 */
#include <unity.h>
#include <string.h>
#include <stdint.h>
#include "stm32f4xx_hal.h"

/* ---- flash HAL stubs (needed to compile SettingsStore.c on the host) ------ */
#define FLASH_TYPEERASE_SECTORS 0U
#define FLASH_VOLTAGE_RANGE_3   2U
#define FLASH_TYPEPROGRAM_WORD  2U
typedef struct { uint32_t TypeErase, Sector, NbSectors, VoltageRange; } FLASH_EraseInitTypeDef;
static HAL_StatusTypeDef HAL_FLASH_Unlock(void) { return HAL_OK; }
static HAL_StatusTypeDef HAL_FLASH_Lock(void)   { return HAL_OK; }
static HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *e, uint32_t *err) {
  (void)e; (void)err; return HAL_ERROR;
}
static HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uint32_t addr, uint64_t data) {
  (void)type; (void)addr; (void)data; return HAL_ERROR;
}

/* The flash readback cast is 32-bit on target; only the 64-bit host warns. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#include "../../src/SettingsStore.c"
#pragma GCC diagnostic pop

/* ---- link stubs for Protocol.c (built into every native test) ------------ */
void EnterBootloader(void)                          { }
void setScaleFilter(TIM_HandleTypeDef *t, uint16_t f) { (void)t; (void)f; }
uint32_t HAL_GetTick(void) { return 0; }
void MockUartCapture(const uint8_t *d, uint16_t n)  { (void)d; (void)n; }

int mockKernelLockDepth;
void setUp(void)    {}
void tearDown(void) {}

/* A stored den=0 loads as 0/1 with sync off; the other scales load as stored. */
static void test_stored_zero_divisor_loads_stopped(void) {
  static const int32_t  num[]  = { -3, 7, 5, 4 };
  static const int32_t  den[]  = { -8, 0, 360, 127 };
  static const uint16_t sync[] = { 1, 1, 1, 0 };

  settings_t s;
  settings_defaults(&s);
  for (int i = 0; i < SCALES_COUNT; i++) {
    s.scale_num[i]    = num[i];
    s.scale_den[i]    = den[i];
    s.scale_sync[i]   = sync[i];
    s.scale_filter[i] = (uint16_t)(i + 1);
  }

  rampsSharedData_t shared;
  memset(&shared, 0, sizeof(shared));
  settings_to_shared(&s, &shared);

  TEST_ASSERT_EQUAL_INT32(0, shared.scales[1].syncRatioNum);
  TEST_ASSERT_EQUAL_INT32(1, shared.scales[1].syncRatioDen);
  TEST_ASSERT_EQUAL_UINT16(0, shared.scales[1].syncEnable);
  TEST_ASSERT_EQUAL_UINT16(2, shared.scales[1].filterValue);

  for (int i = 0; i < SCALES_COUNT; i++) {
    if (i == 1) continue;
    TEST_ASSERT_EQUAL_INT32(num[i], shared.scales[i].syncRatioNum);
    TEST_ASSERT_EQUAL_INT32(den[i], shared.scales[i].syncRatioDen);
    TEST_ASSERT_EQUAL_UINT16(sync[i], shared.scales[i].syncEnable);
    TEST_ASSERT_EQUAL_UINT16(i + 1, shared.scales[i].filterValue);
  }
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_stored_zero_divisor_loads_stopped);
  return UNITY_END();
}
