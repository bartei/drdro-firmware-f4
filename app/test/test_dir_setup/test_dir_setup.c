/*
 * DIR must be written in an earlier step ISR call than the STEP edge it applies
 * to. Runs the real SynchroRefreshTimerIsr, included here, on mock pins.
 * Run: pio test -d app -e native -f test_dir_setup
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

static void run(int n) {
  while (n--) {
    dirChanged = false;
    SynchroRefreshTimerIsr(&board);
    TEST_ASSERT_EQUAL_INT32((int32_t)board.shared.servo.currentSteps, motor);
  }
}

/* Ask for `steps` more, then run long enough to finish and idle. */
static void move(int32_t steps) {
  int32_t want = motor + steps;
  board.shared.servo.desiredSteps += (uint32_t)steps;
  run(10 * servoCycles + abs(steps) * servoCycles);
  TEST_ASSERT_EQUAL_INT32(want, motor);
}

void setUp(void) {
  memset(&board, 0, sizeof(board));
  memset(counters, 0, sizeof(counters));
  for (int i = 0; i < SCALES_COUNT; i++) {
    encoders[i].Instance = &counters[i];
    board.shared.scales[i].timerHandle = &encoders[i];
    board.shared.scales[i].syncRatioDen = 1;
  }
  board.shared.servo.acceleration = 120;
  board.shared.fastData.servoMode = 1;
  servoCycles = 1;                 /* a pulse slot every tick */
  servoCyclesCounter = 0;
  stepLevel = dirLevel = dirChanged = false;
  motor = 0;
  violations = 0;
}
void tearDown(void) {}

static void test_first_forward_step_after_boot(void) {
  run(10);
  move(1);
  TEST_ASSERT_EQUAL_UINT(0, violations);
}

static void test_direct_reversal(void) {
  move(3);
  move(-3);
  TEST_ASSERT_EQUAL_UINT(0, violations);
}

static void test_reversals_after_idle_at_two_cadences(void) {
  static const int32_t moves[] = { -1, 1, -2, -2, 2, 2, -1, 1 };
  static const uint16_t cadences[] = { 1, 7 };
  for (unsigned c = 0; c < 2; c++) {
    servoCycles = cadences[c];
    servoCyclesCounter = 0;
    for (unsigned i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) move(moves[i]);
  }
  TEST_ASSERT_EQUAL_UINT(0, violations);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_first_forward_step_after_boot);
  RUN_TEST(test_direct_reversal);
  RUN_TEST(test_reversals_after_idle_at_two_cadences);
  return UNITY_END();
}
