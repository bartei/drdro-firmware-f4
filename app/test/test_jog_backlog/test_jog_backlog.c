/*
 * A jog faster than servo.max must not queue steps the pulse output cannot send.
 * Runs the real parser, speed task and step ISR.
 * Run: pio test -d app -e native -f test_jog_backlog
 */
#include <unity.h>
#include <setjmp.h>
#include <stdio.h>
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
#include "Protocol.h"
static void mockDelay(uint32_t ticks);
#define osDelay(t) mockDelay(t)
#include "../src/Ramps.c"
#undef osDelay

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

static TIM_HandleTypeDef tim9 = { .Init = { .Prescaler = 100 - 1, .Period = 10 - 1 } };

/* Run exactly one loop body of the speed task: one 50 ms period. */
static jmp_buf taskExit;
static int delaysLeft;
static void mockDelay(uint32_t t) {
  (void)t;
  if (delaysLeft-- == 0) longjmp(taskExit, 1);
}
static void period(void) {
  delaysLeft = 1;
  if (setjmp(taskExit) == 0) updateSpeedTask(&board);
  for (int i = 0; i < 5000; i++) {      /* 50 ms of 10 us ISR ticks */
    mockDWT.CYCCNT += 1000;
    SynchroRefreshTimerIsr(&board);
  }
}
static void periods(int n) { while (n--) period(); }

static void command(const char *text) {
  char line[64];
  snprintf(line, sizeof(line), "%s", text);
  ProtocolProcessLine(line);
}

void setUp(void) {
  memset(&board, 0, sizeof(board));
  stepLevel = dirLevel = dirChanged = false;
  motor = 0;
  violations = 0;
  memset(counters, 0, sizeof(counters));
  memset(&mockDWT, 0, sizeof(mockDWT));
  for (int i = 0; i < SCALES_COUNT; i++) {
    encoders[i].Instance = &counters[i];
    board.shared.scales[i].timerHandle = &encoders[i];
    board.shared.scales[i].syncRatioDen = 1;
  }
  board.shared.servo.maxSpeed = 50000;
  board.synchroRefreshTimer = &tim9;
  servoCycles = 1;
  servoCyclesCounter = 0;
  ProtocolStart(NULL, &board.shared);
}
void tearDown(void) {}

/* Poll as a host does, so a jog timeout does not end these jogs. */
static void polled(int n) {
  while (n--) { command("sta"); period(); }
}
static void jog(float max, const char *speed) {
  board.shared.servo.maxSpeed = max;
  command("set servo.acc 10000");
  command(speed);
  command("set servo.mode 2");
}
static int32_t backlog(void) {
  return (int32_t)(board.shared.servo.desiredSteps - board.shared.servo.currentSteps);
}

/* 5 s of jog, then a stop: nothing may be left over to run. */
static void expectNoBacklog(const char *speed, float limit) {
  jog(720, speed);
  polled(100);
  TEST_ASSERT_EQUAL_FLOAT(limit, board.shared.servo.currentSpeed);
  TEST_ASSERT_INT32_WITHIN(3, 0, backlog());
  command("set servo.jog 0");
  polled(4);                                    /* 720 steps/s at 10000/s^2 */
  uint32_t at = board.shared.servo.currentSteps;
  polled(20);
  TEST_ASSERT_EQUAL_UINT32(at, board.shared.servo.currentSteps);
  TEST_ASSERT_EQUAL_INT32(motor, (int32_t)at);
}
static void test_jog_above_max_forward(void)  { expectNoBacklog("set servo.jog 5000", 720); }
static void test_jog_above_max_backward(void) { expectNoBacklog("set servo.jog -5000", -720); }

static void test_lowering_max_during_a_jog(void) {
  jog(5000, "set servo.jog 5000");
  polled(20);
  command("set servo.max 720");
  polled(1);                                    /* the speed task retimes the pulses */
  polled(100);
  TEST_ASSERT_EQUAL_FLOAT(720, board.shared.servo.currentSpeed);
  TEST_ASSERT_INT32_WITHIN(3, 0, backlog());
}

static void test_jog_within_max_is_unchanged(void) {
  jog(720, "set servo.jog 500");
  polled(40);
  TEST_ASSERT_EQUAL_FLOAT(500, board.shared.servo.currentSpeed);
  TEST_ASSERT_EQUAL_FLOAT(500, board.shared.servo.jogSpeed);
}

static void test_zero_max_does_not_move(void) {
  jog(0, "set servo.jog 500");
  polled(40);
  TEST_ASSERT_EQUAL_UINT32(0, board.shared.servo.desiredSteps);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_jog_above_max_forward);
  RUN_TEST(test_jog_above_max_backward);
  RUN_TEST(test_lowering_max_during_a_jog);
  RUN_TEST(test_jog_within_max_is_unchanged);
  RUN_TEST(test_zero_max_does_not_move);
  return UNITY_END();
}
