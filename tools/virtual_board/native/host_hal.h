/* Extend the firmware's own native-test HAL with a RAM flash backend. */
#ifndef VIRTUAL_BOARD_HOST_HAL_H
#define VIRTUAL_BOARD_HOST_HAL_H

#include "stm32f4xx_hal.h"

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

#endif
