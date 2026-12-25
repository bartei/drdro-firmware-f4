/*
 * A small acceleration must still change a large float speed. Runs the real
 * SynchroRefreshTimerIsr, included here, with its 10 us tick.
 * Run: pio test -d app -e native -f test_ramp_stall
 */
#include <unity.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Ramps.c reads the timer's Init block, which the shared mock does not have. */
#define TIM_HandleTypeDef SharedMockTimHandle
#include "stm32f4xx_hal.h"
#undef TIM_HandleTypeDef
typedef struct { uint32_t Prescaler, Period; } MockTimInit;
typedef struct { void *Instance; MockTimInit Init; } TIM_HandleTypeDef;

typedef struct { volatile uint32_t CNT; } MockTim;
typedef struct { uint32_t Pin, Mode, Pull, Speed; } GPIO_InitTypeDef;
static GPIO_TypeDef mockGPIOA, mockGPIOB;
__attribute__((unused)) static GPIO_TypeDef mockGPIOC;
static struct { volatile uint32_t CYCCNT, CTRL; } mockDWT;
static struct { volatile uint32_t DEMCR; } mockCoreDebug;
#define GPIOA (&mockGPIOA)
#define GPIOB (&mockGPIOB)
#define GPIOC (&mockGPIOC)
#define DWT (&mockDWT)
#define CoreDebug (&mockCoreDebug)
#define CoreDebug_DEMCR_TRCENA_Msk 1u
#define DWT_CTRL_CYCCNTENA_Msk 1u
#define GPIO_PIN_0  0x0001u
#define GPIO_PIN_1  0x0002u
#define GPIO_PIN_3  0x0008u
#define GPIO_PIN_4  0x0010u
#define GPIO_PIN_12 0x1000u
#define GPIO_PIN_14 0x4000u
#define GPIO_PIN_15 0x8000u
#define GPIO_MODE_OUTPUT_PP 1u
#define GPIO_NOPULL 0u
#define GPIO_SPEED_FREQ_VERY_HIGH 3u
#define TIM_CHANNEL_ALL 0u
#define __HAL_RCC_GPIOA_CLK_ENABLE() ((void)0)
#define __HAL_RCC_GPIOB_CLK_ENABLE() ((void)0)
#define __HAL_RCC_GPIOC_CLK_ENABLE() ((void)0)
#define __HAL_TIM_GET_COUNTER(h) (((MockTim *)(h)->Instance)->CNT)
static inline void HAL_GPIO_Init(GPIO_TypeDef *p, GPIO_InitTypeDef *i) { (void)p; (void)i; }
static inline uint32_t HAL_GetTickFreq(void) { return 1; }
static inline HAL_StatusTypeDef HAL_TIM_Encoder_Start(TIM_HandleTypeDef *h, uint32_t c) {
  (void)h; (void)c; return HAL_OK;
}
static inline HAL_StatusTypeDef HAL_TIM_Base_Start_IT(TIM_HandleTypeDef *h) {
  (void)h; return HAL_OK;
}

#include "Ramps.h"
static void mockGpio(GPIO_TypeDef *port, uint16_t pin, bool level);
#define gpioSet(port, pin)   mockGpio((port), (pin), true)
#define gpioReset(port, pin) mockGpio((port), (pin), false)
#include "../src/Ramps.c"

/* ---- Link stubs ---------------------------------------------------------- */
void    SettingsApply(rampsSharedData_t *s)      { (void)s; }
int     SettingsSave(const rampsSharedData_t *s) { (void)s; return 0; }
int     SettingsLoad(rampsSharedData_t *s)       { (void)s; return 1; }
int     SettingsBankSet(uint8_t bank)            { (void)bank; return 0; }
uint8_t SettingsActiveBank(void)                 { return 0; }
void    EnterBootloader(void)                    { }
void    setScaleFilter(TIM_HandleTypeDef *t, uint16_t f) { (void)t; (void)f; }
HAL_StatusTypeDef initScaleTimer(TIM_HandleTypeDef *t, uint16_t f) { (void)t; (void)f; return HAL_OK; }
uint32_t HAL_GetTick(void) { return 0; }
void MockUartCapture(const uint8_t *d, uint16_t n) { (void)d; (void)n; }
int mockKernelLockDepth;

/* ---- Pins ---------------------------------------------------------------- */
static rampsHandler_t board;
static MockTim counters[SCALES_COUNT];
static TIM_HandleTypeDef encoders[SCALES_COUNT];
static bool stepLevel, dirLevel, dirChanged;
static int32_t motor;              /* position seen by the drive */
static unsigned violations;        /* STEP rose in the call that changed DIR */

static void mockGpio(GPIO_TypeDef *port, uint16_t pin, bool level) {
  if (port == DIR_GPIO_PORT && pin == DIR_PIN) {
    if (level != dirLevel) dirChanged = true;
    dirLevel = level;
  }
  if (port == STEP_GPIO_PORT && pin == STEP_PIN) {
    if (level && !stepLevel) {
      motor += dirLevel ? 1 : -1;
      if (dirChanged) violations++;
    }
    stepLevel = level;
  }
}

#define TICKS_PER_SECOND 100000

static void run(int n) {
  while (n--) {
    mockDWT.CYCCNT += 1000;
    SynchroRefreshTimerIsr(&board);
  }
}

void setUp(void) {
  memset(&board, 0, sizeof(board));
  memset(counters, 0, sizeof(counters));
  memset(&mockDWT, 0, sizeof(mockDWT));
  for (int i = 0; i < SCALES_COUNT; i++) {
    encoders[i].Instance = &counters[i];
    board.shared.scales[i].timerHandle = &encoders[i];
    board.shared.scales[i].syncRatioDen = 1;
  }
  board.shared.servo.maxSpeed = 50000;
  servoCycles = 1;
  servoCyclesCounter = 0;
}
void tearDown(void) {}

/* One second of the ramp from `from` toward a jog speed of `to`. */
static float jogOneSecond(float acc, float from, float to) {
  setUp();
  board.shared.servo.acceleration = acc;
  board.shared.servo.jogSpeed = to;
  board.shared.servo.currentSpeed = from;
  board.shared.fastData.servoMode = 2;
  run(TICKS_PER_SECOND);
  return board.shared.servo.currentSpeed;
}

static void test_small_accelerations_do_not_stall(void) {
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 1001.0f, jogOneSecond(1.0f, 1000.0f, 50000.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.05f, -1001.0f, jogOneSecond(1.0f, -1000.0f, -50000.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 1999.0f, jogOneSecond(1.0f, 2000.0f, 0.0f));
  TEST_ASSERT_FLOAT_WITHIN(1.2f, 32920.0f, jogOneSecond(120.0f, 32800.0f, 50000.0f));
  TEST_ASSERT_FLOAT_WITHIN(1.2f, 44880.0f, jogOneSecond(120.0f, 45000.0f, 0.0f));
}

static void test_small_acceleration_slows_an_index_move(void) {
  board.shared.servo.acceleration = 1.0f;
  board.shared.servo.currentSpeed = 2000.0f;
  board.shared.servo.stepsToGo = 100000;     /* far inside the stop distance */
  board.shared.fastData.servoMode = 1;
  run(TICKS_PER_SECOND);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 1999.0f, board.shared.servo.currentSpeed);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_small_accelerations_do_not_stall);
  RUN_TEST(test_small_acceleration_slows_an_index_move);
  return UNITY_END();
}
