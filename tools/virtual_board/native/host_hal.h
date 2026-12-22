/* Extend the firmware's own native-test HAL: a RAM flash backend, and the
 * timers, GPIO and cycle counter that Ramps.c touches. */
#ifndef VIRTUAL_BOARD_HOST_HAL_H
#define VIRTUAL_BOARD_HOST_HAL_H

/* The mock's timer handle has no Init block, which Ramps.c reads. Rename it
 * away and supply one; the firmware only passes these handles by pointer. */
#define TIM_HandleTypeDef SharedMockTimHandle
#include "stm32f4xx_hal.h"
#undef TIM_HandleTypeDef
typedef struct { uint32_t Prescaler, Period; } SimTimInit;
typedef struct { void *Instance; SimTimInit Init; } TIM_HandleTypeDef;

typedef struct {
    uint32_t TypeErase;
    uint32_t Sector;
    uint32_t NbSectors;
    uint32_t VoltageRange;
} FLASH_EraseInitTypeDef;

#define FLASH_TYPEERASE_SECTORS 0U
#define FLASH_VOLTAGE_RANGE_3 0U
#define FLASH_TYPEPROGRAM_WORD 0U

static inline HAL_StatusTypeDef HAL_FLASH_Unlock(void) { return HAL_OK; }
static inline HAL_StatusTypeDef HAL_FLASH_Lock(void) { return HAL_OK; }

HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *erase, uint32_t *error);
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uintptr_t address, uint32_t value);

uintptr_t sim_slot_address(int slot);

/* ---- used by Ramps.c ----------------------------------------------------- */
typedef struct { uint32_t Pin, Mode, Pull, Speed; } GPIO_InitTypeDef;
typedef struct { volatile uint32_t CYCCNT, CTRL; } SimDWT;
typedef struct { volatile uint32_t DEMCR; } SimCoreDebug;
extern GPIO_TypeDef simGPIOA, simGPIOB;
extern SimDWT simDWT;
extern SimCoreDebug simCoreDebug;
#define GPIOA (&simGPIOA)
#define GPIOB (&simGPIOB)
#define DWT (&simDWT)
#define CoreDebug (&simCoreDebug)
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
#define __HAL_TIM_GET_COUNTER(h) (*(volatile uint32_t *)(h)->Instance)
static inline void HAL_GPIO_Init(GPIO_TypeDef *p, GPIO_InitTypeDef *i) { (void)p; (void)i; }
static inline uint32_t HAL_GetTickFreq(void) { return 1; }
static inline HAL_StatusTypeDef HAL_TIM_Encoder_Start(TIM_HandleTypeDef *h, uint32_t c) {
    (void)h; (void)c; return HAL_OK;
}
static inline HAL_StatusTypeDef HAL_TIM_Base_Start_IT(TIM_HandleTypeDef *h) { (void)h; return HAL_OK; }

#endif
