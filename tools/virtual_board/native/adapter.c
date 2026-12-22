/* Native bridge for the actual firmware protocol and motion code, using its
 * native test HAL. */
#include <limits.h>
#include <time.h>
#include "host_hal.h"
#include "Protocol.h"
#include "SettingsStore.h"
#include "Settings.h"

#if SIM_HAS_SPINDLE
#include "Spindle.h"
#endif

#if SIM_HAS_FOLLOW
#include "FollowMonitor.h"
int mockKernelLockDepth;
#endif

/* The device bootloader handshake address has no host equivalent. */
static volatile uint32_t boot_flag;
#undef BOOT_FLAG
#define BOOT_FLAG boot_flag

/* Keep the actual parser, byte assembler, registry and handlers together.
 * Older firmware never cleared sResetPending on ProtocolStart: hardware reset
 * cleared all statics for it. Reset that one flag when rebooting in-process. */
/* Firmware with the single ratio row blocks the protocol task until the step
 * ISR takes its request. Let simulated time run while it waits. */
static void sim_row_wait(void);
#define ROW_WAIT() sim_row_wait()
#include "Protocol.c"
#include "motion.h"

/* Slot arrays accommodate length-based CRC validation and are word-aligned. */
static uint32_t flash_slots[2][SETTINGS_USED_MAX / sizeof(uint32_t)];

static uint8_t *response;
static size_t response_capacity;
static size_t response_size;
static bool response_overflow;
static bool reboot_requested;
static bool bootloader_active;

uintptr_t sim_slot_address(int slot) {
    return (uintptr_t)flash_slots[slot != 0];
}

HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *erase, uint32_t *error) {
    if (erase->NbSectors != 1 ||
        (erase->Sector != SETTINGS_A_SECTOR && erase->Sector != SETTINGS_B_SECTOR)) {
        *error = erase->Sector;
        return HAL_ERROR;
    }
    unsigned slot = erase->Sector == SETTINGS_B_SECTOR;
    memset(flash_slots[slot], 0xff, sizeof flash_slots[slot]);
    return HAL_OK;
}

HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uintptr_t address, uint32_t value) {
    (void)type;
    for (int slot = 0; slot < 2; ++slot) {
        uintptr_t base = sim_slot_address(slot);
        if (address >= base && address - base <= sizeof flash_slots[slot] - sizeof(value)) {
            memcpy((void *)address, &value, sizeof value);
            return HAL_OK;
        }
    }
    return HAL_ERROR;
}

void MockUartCapture(const uint8_t *data, uint16_t size) {
    if (response_overflow || size > response_capacity - response_size) {
        response_overflow = true;
        return;
    }
    memcpy(response + response_size, data, size);
    response_size += size;
}

/* Input-capture filtering affects physical edges, not supplied encoder counts. */
void setScaleFilter(TIM_HandleTypeDef *timer, uint16_t filter) {
    (void)timer;
    (void)filter;
}

/* Monotonic milliseconds for firmware branches that reject stale spindle starts. */
uint32_t HAL_GetTick(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)((uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

/* Called only after the real parser has transmitted its acknowledgement. */
void EnterBootloader(void) {
    reboot_requested = true;
    bootloader_active = boot_flag == BOOT_MAGIC || SettingsActiveBank() != 0;
}

static void start_application(void) {
    boot_flag = 0;
    reboot_requested = false;
    bootloader_active = false;
    sResetPending = 0;
#if SIM_HAS_ROW
    memset(&gRowControl, 0, sizeof gRowControl);  /* a reset clears the firmware's statics */
#endif
    start_motion();                  /* RampsStart() also starts the protocol */
}

void sim_init(void) {
    memset(flash_slots, 0xff, sizeof flash_slots);
    settings_t defaults;
    settings_defaults(&defaults);
    memcpy(flash_slots[0], &defaults, sizeof defaults);
    start_application();
}

void sim_set_scale(int index, int32_t position, int32_t speed) {
    if (index < 0 || index >= SCALES_COUNT)
        return;
    board.shared.scales[index].position = position;
    board.shared.scales[index].speed = speed;
#if SIM_HAS_FOLLOW
    FollowMonitorPoll(&board.shared);
#endif
}

int32_t sim_position(int index) {
    if (index < 0 || index >= SCALES_COUNT)
        return 0;
    return board.shared.scales[index].position;
}

/* Count the handwheels from here without moving the encoder timers. */
void sim_origin(const int64_t *counts) {
    memcpy(fed, counts, sizeof fed);
}

/* Advance simulated time by `count` TIM9 periods. In the bootloader nothing
 * runs, but the handwheels are still followed. */
void sim_run(uint32_t count, const int64_t *counts) {
    if (bootloader_active)
        memcpy(fed, counts, sizeof fed);
    else
        run_ticks(count, counts);
}

/* Servo state as doubles, in the order link.SERVO names them. */
void sim_servo(double *out) {
    unsigned sync = 0;
    for (int i = 0; i < SCALES_COUNT; ++i)
        sync |= (unsigned)(board.shared.scales[i].syncEnable != 0) << i;
    out[0] = (int32_t)board.shared.servo.desiredSteps;
    out[1] = (int32_t)board.shared.servo.currentSteps;
    out[2] = (double)motor;
    out[3] = dir_level ? 1 : -1;
    out[4] = ena_level ? 0 : 1;          /* servoEnableTask drives ENA low to enable */
    out[5] = board.shared.fastData.servoMode;
    out[6] = board.shared.fastData.servoSpeed;
    out[7] = board.shared.servo.stepsToGo;
    out[8] = sync;
}

int sim_spindle(void) {
#if SIM_HAS_SPINDLE
    return SpindleState()->run ? 1 : 0;
#else
    return -1;
#endif
}

int sim_feed(const uint8_t *data, size_t n, uint8_t *out, size_t capacity) {
    response = out;
    response_capacity = capacity;
    response_size = 0;
    response_overflow = false;
#if SIM_HAS_FOLLOW
    FollowMonitorPoll(&board.shared);
#endif

    for (size_t index = 0; index < n && !bootloader_active; ++index) {
        ProtocolFeedByte(data[index]);
        if (!ProtocolLineReady())
            continue;
        ProtocolService();
        if (reboot_requested && !bootloader_active) {
            start_application();
            /* Consume the other half of a reset command terminated by CRLF. */
            sPendEOL = (char)data[index];
        }
    }

    if (response_overflow || response_size > INT_MAX)
        return -1;
    return (int)response_size;
}

void sim_disconnect(void) {
    /* A new client cannot complete, or repeat, the previous client's command.
     * Do not reset the application, settings, positions or output state. */
    sLen = 0;
    sPendEOL = 0;
    sReadyFlag = 0;
    sLine[0] = '\0';
    sReady[0] = '\0';
    sLast[0] = '\0';
}
