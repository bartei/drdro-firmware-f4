/**
 * Copyright © 2024 <Stefano Bertelli>
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 * and associated documentation files (the “Software”), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge, publish, distribute,
 * sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial
 * portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT
 * LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.
 * IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#include "Ramps.h"
#include "RatioStep.h"
#include "Scales.h"
#include "Protocol.h"
#include "ServoCadence.h"

volatile uint16_t servoCycles = UINT16_MAX;
uint16_t servoCyclesCounter = 0;

//osThreadId_t userLedTaskHandler;
const osThreadAttr_t ledTaskAttributes = {
.name = "UpdateLedTask",
.stack_size = 128 * 4,
.priority = (osPriority_t) osPriorityLow,

};

//osThreadId_t updateSpeedTaskHandler;
const osThreadAttr_t speedTaskAttributes = {
.name = "updateSpeedTask",
.stack_size = 128 * 4,
.priority = (osPriority_t) osPriorityLow,
};

//osThreadId_t updateServoEnableTaskHandler;
const osThreadAttr_t servoEnableTaskAttributes = {
.name = "servoEnableTask",
.stack_size = 128 * 4,
.priority = (osPriority_t) osPriorityLow,
};

void configureOutputPin(GPIO_TypeDef *Port, uint16_t Pin) {
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin : PtPin */
  GPIO_InitStruct.Pin = Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(Port, &GPIO_InitStruct);
}

static void updateServoCadence(rampsHandler_t *rampsData) {
  float clock_freq = 100000000.0f / ((float) rampsData->synchroRefreshTimer->Init.Prescaler + 1) /
                     (float) (rampsData->synchroRefreshTimer->Init.Period + 1);

  if (rampsData->shared.servo.maxSpeed > 100000) {
    rampsData->shared.servo.maxSpeed = 100000;
  }

  servoCycles = servoPeriod(clock_freq, rampsData->shared.servo.maxSpeed);
}

void RampsStart(rampsHandler_t *rampsData) {
  rampsData->shared.servo.maxSpeed = 720;
  rampsData->shared.servo.acceleration = 120;
  rampsData->shared.servo.indexSpeed = 0;   // 0 → indexing ramps fall back to maxSpeed

  for (int i = 0; i < SCALES_COUNT; i++) {
    rampsData->shared.scales[i].syncRatioNum = 1;
    rampsData->shared.scales[i].syncRatioDen = 100;
    rampsData->shared.scales[i].filterValue = 5;   // matches settings_defaults()
  }

  // Configure Pins
  configureOutputPin(DIR_GPIO_PORT, DIR_PIN);
  configureOutputPin(ENA_GPIO_PORT, ENA_PIN);
  configureOutputPin(STEP_GPIO_PORT, STEP_PIN);
  configureOutputPin(SPARE_1_GPIO_PORT, SPARE_1_PIN);
  configureOutputPin(SPARE_2_GPIO_PORT, SPARE_2_PIN);
  configureOutputPin(SPARE_3_GPIO_PORT, SPARE_3_PIN);

  // Configure tasks
  osThreadNew(userLedTask, rampsData, &ledTaskAttributes);
  osThreadNew(updateSpeedTask, rampsData, &speedTaskAttributes);
  osThreadNew(servoEnableTask, rampsData, &servoEnableTaskAttributes);

  // Initialize and start encoder timer, reset the sync flags
  for (int j = 0; j < SCALES_COUNT; ++j) {
    initScaleTimer(rampsData->shared.scales[j].timerHandle, rampsData->shared.scales[j].filterValue);
    HAL_TIM_Encoder_Start(rampsData->shared.scales[j].timerHandle, TIM_CHANNEL_ALL);
  }

  // Enable debug cycle counter
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

  // Start the line protocol (replaces Modbus): owns USART1 RX + a service task
  ProtocolStart(rampsData->commUart, &rampsData->shared);
}

void RampsStartMotion(rampsHandler_t *rampsData) {
  // Settings, including the maximum servo speed, have now been restored.
  updateServoCadence(rampsData);
  HAL_TIM_Base_Start_IT(rampsData->synchroRefreshTimer);
}

/* Add acc * interval to the speed. A float speed of 1000 steps/s cannot take
 * 20 us of 1 step/s^2, and near 32768 it takes 120 steps/s^2 at the wrong rate,
 * so hold the change until it is worth speed / 65536. */
__attribute__((always_inline)) static inline void rampAdd(rampsHandler_t *data, float change) {
  float speed = data->shared.servo.currentSpeed;
  data->rampPending += change;
  if (__builtin_fabsf(data->rampPending) >= __builtin_fabsf(speed) * (1.0f / 65536.0f)) {
    data->shared.servo.currentSpeed = speed + data->rampPending;
    data->rampPending = 0;
  }
}

static inline void updateIndexingPosition(rampsHandler_t *data) {
  rampsSharedData_t *shared = &(data->shared);
  /* No move pending, the usual case in sync: skip the ramp's float math. */
  if (shared->servo.stepsToGo == 0) {
    shared->servo.currentSpeed = 0;
    return;
  }
  float interval = (float) shared->executionInterval / 100000000.0f;
  float stopDistance = (shared->servo.currentSpeed * shared->servo.currentSpeed / shared->servo.acceleration) / 2;

  /* Indexing/offset moves ramp to their own feedrate cap, NOT the mechanical maxSpeed.
   * maxSpeed stays at the machine's true ceiling so the step-pulse cadence (servoCycles,
   * sized from maxSpeed in updateSpeedTask) — and therefore a simultaneous sync follower —
   * is never throttled by an indexing move. 0 / out-of-range falls back to maxSpeed. */
  float cap = shared->servo.indexSpeed;
  if (cap <= 0.0f || cap > shared->servo.maxSpeed) cap = shared->servo.maxSpeed;

  // Accelerate Pos
  if (shared->servo.stepsToGo > 0) {
    if ((float)shared->servo.stepsToGo > stopDistance && shared->servo.currentSpeed < cap) {
      rampAdd(data, shared->servo.acceleration * interval);
      // max speed
      if (shared->servo.currentSpeed > cap) {
        shared->servo.currentSpeed = cap;
      }
    }

    // Decelerate Pos
    if ((float)shared->servo.stepsToGo < stopDistance) {
      rampAdd(data, -shared->servo.acceleration * interval);
      if (shared->servo.currentSpeed < 0) {
        shared->servo.currentSpeed = 0;
      }
    }
  }

  if (shared->servo.stepsToGo < 0) {
    // Accelerate Neg
    if (-(float)shared->servo.stepsToGo > stopDistance && -shared->servo.currentSpeed < cap) {
      rampAdd(data, -shared->servo.acceleration * interval);
      if (-shared->servo.currentSpeed > cap) {
        shared->servo.currentSpeed = -cap;
      }
    }

    // Decelerate Neg
    if (-(float)shared->servo.stepsToGo < stopDistance) {
      rampAdd(data, shared->servo.acceleration * interval);
      if (shared->servo.currentSpeed > 0) {
        shared->servo.currentSpeed = 0;
      }
    }
  }

  int32_t positionIncrement = ((int32_t)((float)shared->servo.currentSpeed * (float)shared->executionInterval + (float)data->rampsDeltaPos.error) / 100000000);
  data->rampsDeltaPos.error = ((int32_t)((float)shared->servo.currentSpeed * (float)shared->executionInterval + (float)data->rampsDeltaPos.error) % 100000000);
  shared->servo.desiredSteps += positionIncrement;
  shared->servo.stepsToGo -= positionIncrement;
  shared->fastData.stepsToGo = shared->servo.stepsToGo;
}

static inline void updateJogPosition(rampsHandler_t *data) {
  rampsSharedData_t *shared = &(data->shared);
  float interval = (float) shared->executionInterval / 100000000.0f;

  /* Pulses go no faster than maxSpeed. Asking for more would queue steps that
   * the motor still runs after the jog has been told to stop. */
  float limit = shared->servo.maxSpeed > 0 ? shared->servo.maxSpeed : 0;
  float jog = shared->servo.jogSpeed;
  if (jog > limit) jog = limit;
  if (jog < -limit) jog = -limit;
  if (shared->servo.currentSpeed > limit) shared->servo.currentSpeed = limit;
  if (shared->servo.currentSpeed < -limit) shared->servo.currentSpeed = -limit;

  // Start Pos
  if (jog > 0) {
    if (shared->servo.currentSpeed < jog) {
      rampAdd(data, shared->servo.acceleration * interval);
      // max speed
      if (shared->servo.currentSpeed > jog) {
        shared->servo.currentSpeed = jog;
      }
    }
  }

  // Start Neg
  if (jog < 0) {
    if (shared->servo.currentSpeed > jog) {
      rampAdd(data, -shared->servo.acceleration * interval);
      if (shared->servo.currentSpeed < jog) {
        shared->servo.currentSpeed = jog;
      }
    }
  }

  // Stop Pos/Neg
  if (shared->servo.currentSpeed > 0) {
    if (shared->servo.currentSpeed > jog) {
      rampAdd(data, -shared->servo.acceleration * interval);
      if (shared->servo.currentSpeed < 0) shared->servo.currentSpeed = 0;
    }
  }

  if (shared->servo.currentSpeed < 0) {
    if (shared->servo.currentSpeed < jog) {
      rampAdd(data, shared->servo.acceleration * interval);
      if (shared->servo.currentSpeed > 0) shared->servo.currentSpeed = 0;
    }
  }

  int32_t positionIncrement = ((int32_t)((float)shared->servo.currentSpeed * (float)shared->executionInterval + (float)data->rampsDeltaPos.error) / 100000000);
  data->rampsDeltaPos.error = ((int32_t)((float)shared->servo.currentSpeed * (float)shared->executionInterval + (float)data->rampsDeltaPos.error) % 100000000);
  shared->servo.desiredSteps += positionIncrement;
}

RAM_FUNC void SynchroRefreshTimerIsr(rampsHandler_t *data) {
//  HAL_GPIO_TogglePin(SPARE_1_GPIO_PORT, SPARE_1_PIN);
//  gpioSet(SPARE_2_GPIO_PORT, SPARE_1_PIN);
  uint32_t start = DWT->CYCCNT;
  // Reset the step pin as soon as possible
  gpioReset(STEP_GPIO_PORT, STEP_PIN);
  gpioReset(SPARE_2_GPIO_PORT, SPARE_2_PIN);
  rampsSharedData_t *shared = &(data->shared);
  shared->executionIntervalPrevious = shared->executionIntervalCurrent;
  shared->executionIntervalCurrent = DWT->CYCCNT;
  shared->executionInterval = shared->executionIntervalCurrent - shared->executionIntervalPrevious;
  shared->fastData.executionInterval = shared->executionInterval;

  for (int i = 0; i < SCALES_COUNT; i++) {
    data->scalesDeltaPos[i].oldPosition = data->scalesDeltaPos[i].position;
    data->scalesDeltaPos[i].position = __HAL_TIM_GET_COUNTER(data->shared.scales[i].timerHandle);
    data->scalesDeltaPos[i].delta = (int16_t) (data->scalesDeltaPos[i].position - data->scalesDeltaPos[i].oldPosition);
    shared->scales[i].position += data->scalesDeltaPos[i].delta;

    // calculate delta for sync ratio configured for the current scale
    deltaPositionAndError(
      shared->scales[i].position,
      shared->scales[i].syncRatioNum,
      shared->scales[i].syncRatioDen,
      &data->scalesSyncDeltaPos[i]
    );

    // request motion only if sync is enabled
    if (shared->scales[i].syncEnable != 0) {
      shared->servo.desiredSteps += data->scalesSyncDeltaPos[i].scaledDelta;
    }

    // Update fastData current position
    shared->fastData.scaleCurrent[i] = shared->scales[i].position;
  }

  if (shared->fastData.servoMode == 1) updateIndexingPosition(data);
  if (shared->fastData.servoMode == 2) updateJogPosition(data);

  if (shared->fastData.servoMode != 0 && servoCyclesCounter == 0) {
    int32_t change = (int32_t)(shared->servo.desiredSteps) - (int32_t)shared->servo.currentSteps;
    // generate pulses to reach desired position with the motor
    /* An idle slot leaves DIR alone, so it must keep the recorded direction
     * too: else the next move can raise STEP in the call that changes DIR. */
    uint32_t direction = data->servoPreviousDirection;

    if (change > 0) {
      direction = 1;
      gpioSet(DIR_GPIO_PORT, DIR_PIN);
    }
    if (change < 0) {
      gpioReset(DIR_GPIO_PORT, DIR_PIN);
      direction = -1;
    }

    if (direction == data->servoPreviousDirection && change != 0) {
      gpioSet(STEP_GPIO_PORT, STEP_PIN);
      gpioSet(SPARE_2_GPIO_PORT, SPARE_2_PIN);
      shared->servo.currentSteps += direction;
    }

    data->servoPreviousDirection = direction;
  }

  servoCyclesCounter = (servoCyclesCounter + 1) % servoCycles;

  shared->executionCycles = DWT->CYCCNT - start;
  gpioReset(SPARE_2_GPIO_PORT, SPARE_1_PIN);
}

/* Repeating diagnostic heartbeat: gBlinkCode short blinks, then a gap, ~once per second
 * (BlinkCode.h). Default BLINK_APP (1) = running normally; raise gBlinkCode to surface a
 * fault code visually. */
volatile uint8_t gBlinkCode = BLINK_APP;

_Noreturn void userLedTask(__attribute__((unused)) void *argument) {
  for (;;) {
    uint8_t code = gBlinkCode ? gBlinkCode : 1;
    for (uint8_t i = 0; i < code; i++) {
      gpioReset(USR_LED_GPIO_Port, USR_LED_Pin);   /* active-low: LOW = LED on  */
      osDelay(BLINK_ON_MS);
      gpioSet(USR_LED_GPIO_Port, USR_LED_Pin);     /* HIGH = LED off            */
      osDelay(BLINK_OFF_MS);
    }
    osDelay(BLINK_GAP_MS);                          /* gap (LED off) before repeat */
  }
}

const int32_t updateSpeedTaskTicks = 50;

#define JOG_TIMEOUT_MS 1000

/* A jog runs until told to stop, so a lost host would leave it turning. After
 * JOG_TIMEOUT_MS with no command, ask for zero speed; the ISR ramps down at
 * servo.acc. Any known command counts. A new jog needs a new servo.jog. */
static void jogTimeout(rampsHandler_t *data) {
  uint32_t commands = ProtocolCommands();
  if (commands != data->commandsSeen) {
    data->commandsSeen = commands;
    data->quietPeriods = 0;
  } else if (data->quietPeriods < JOG_TIMEOUT_MS / (updateSpeedTaskTicks * (int32_t) HAL_GetTickFreq())) {
    data->quietPeriods++;
  } else {
    data->shared.servo.jogSpeed = 0;
  }
}

_Noreturn void updateSpeedTask(void *argument) {
  rampsHandler_t *rampsData = (rampsHandler_t *) argument;

  for (;;) {

    // Update the current speed
    osDelay(updateSpeedTaskTicks);

    // Update fast access variables
    rampsData->shared.fastData.cycles = rampsData->shared.executionCycles;
    rampsData->shared.fastData.servoCurrent = rampsData->shared.servo.currentSteps;
    rampsData->shared.fastData.servoDesired = rampsData->shared.servo.desiredSteps;

    updateServoCadence(rampsData);
    jogTimeout(rampsData);

    for (int i = 0; i < SCALES_COUNT; i++) {
      /* Update scale/spindle speed value, in steps per second:
       *   speed = delta * 1000ms / (sample period in ms)
       * The period is updateSpeedTaskTicks osDelay ticks; HAL_GetTickFreq() is the
       * SysTick *period* in ms (HAL_TICK_FREQ_1KHZ == 1U), not a frequency in Hz. */
      deltaPositionAndError(
        rampsData->shared.scales[i].position,
        1000,
        updateSpeedTaskTicks * (int32_t) HAL_GetTickFreq(),
        &rampsData->scalesSpeed[i]
      );
      rampsData->shared.scales[i].speed = rampsData->scalesSpeed[i].scaledDelta;
      rampsData->shared.fastData.scaleSpeed[i] = rampsData->scalesSpeed[i].scaledDelta;
    }
  }
}

_Noreturn void servoEnableTask(void *argument) {
  rampsHandler_t *rampsData = (rampsHandler_t *) argument;
  rampsSharedData_t *shared = (rampsSharedData_t *) &rampsData->shared;
  uint32_t previousPosition = 0;

  for (;;) {
    osDelay(100);

    bool anySyncMotionEnabled = false;
    for (int i = 0; i < SCALES_COUNT; i++) {
      anySyncMotionEnabled = anySyncMotionEnabled || (shared->scales[i].syncEnable != 0);
    }

    if (anySyncMotionEnabled && rampsData->shared.fastData.servoMode != 2)
      rampsData->shared.fastData.servoMode = 1;

    rampsData->shared.fastData.servoSpeed = (float)(int32_t)(rampsData->shared.servo.currentSteps - previousPosition) * 10;
    previousPosition = rampsData->shared.servo.currentSteps;

    if (shared->fastData.servoMode != 0) gpioReset(ENA_GPIO_PORT, ENA_PIN);
    if (shared->fastData.servoMode == 0) gpioSet(ENA_GPIO_PORT, ENA_PIN);
  }
}
