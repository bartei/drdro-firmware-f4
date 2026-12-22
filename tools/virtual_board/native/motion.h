/* Run the firmware's motion code. Included by adapter.c after Protocol.c.
 *
 * One tick is one TIM9 period (10 us). Each tick moves the encoder counters and
 * calls the real SynchroRefreshTimerIsr. The tasks Ramps.c creates run as
 * coroutines: their loops and locals are the firmware's, and osDelay() yields
 * until that much simulated time has passed. The motor position is rebuilt from
 * STEP/DIR pin writes alone, never from the firmware's counters.
 *
 * Not modelled: interrupt latency, preemption of one task by another, pulse
 * width, DIR setup time, and anything mechanical. */
#include <stdlib.h>
#include <ucontext.h>
#include "Ramps.h"

#define SIM_TICKS_PER_MS 100U
#define SIM_CYCLES_PER_TICK 1000U   /* 10 us of the 100 MHz cycle counter */
#define SIM_TASKS 8
#define SIM_STACK (64 * 1024)

GPIO_TypeDef simGPIOA, simGPIOB;
SimDWT simDWT;
SimCoreDebug simCoreDebug;

static rampsHandler_t board;
static uint32_t counters[SCALES_COUNT];          /* the 16-bit encoder timers */
static int64_t fed[SCALES_COUNT];                /* encoder counts supplied so far */
static TIM_HandleTypeDef timers[SCALES_COUNT], tim9;
static UART_HandleTypeDef uart;

static bool step_level, dir_level, ena_level;
static int64_t motor;                            /* pulses seen on STEP/DIR */
static uint64_t ticks, next_wake;

static struct {
    ucontext_t context;
    void (*entry)(void *);
    void *argument;
    uint64_t wake;
} tasks[SIM_TASKS];
static char stacks[SIM_TASKS][SIM_STACK];
static ucontext_t scheduler;
static int task_count, current_task;

static void task_trampoline(void) {
    tasks[current_task].entry(tasks[current_task].argument);
    abort();                                     /* firmware tasks never return */
}

static void sim_thread_new(void (*entry)(void *), void *argument) {
    if (task_count == SIM_TASKS || getcontext(&tasks[task_count].context) != 0)
        abort();
    tasks[task_count].context.uc_stack.ss_sp = stacks[task_count];
    tasks[task_count].context.uc_stack.ss_size = SIM_STACK;
    tasks[task_count].context.uc_link = NULL;
    tasks[task_count].entry = entry;
    tasks[task_count].argument = argument;
    tasks[task_count].wake = 0;
    makecontext(&tasks[task_count].context, task_trampoline, 0);
    ++task_count;
}

static void sim_delay(uint32_t milliseconds) {
    tasks[current_task].wake = ticks + (uint64_t)milliseconds * SIM_TICKS_PER_MS;
    swapcontext(&tasks[current_task].context, &scheduler);
}

static void run_due_tasks(void) {
    next_wake = UINT64_MAX;
    for (current_task = 0; current_task < task_count; ++current_task) {
        if (tasks[current_task].wake <= ticks)
            swapcontext(&scheduler, &tasks[current_task].context);
        if (tasks[current_task].wake < next_wake)
            next_wake = tasks[current_task].wake;
    }
}

static void sim_gpio(GPIO_TypeDef *port, uint16_t pin, bool level) {
    if (port == DIR_GPIO_PORT && pin == DIR_PIN)
        dir_level = level;
    else if (port == ENA_GPIO_PORT && pin == ENA_PIN)
        ena_level = level;
    else if (port == STEP_GPIO_PORT && pin == STEP_PIN) {
        if (level && !step_level)
            motor += dir_level ? 1 : -1;
        step_level = level;
    }
}

#define gpioSet(port, pin)   sim_gpio((port), (pin), true)
#define gpioReset(port, pin) sim_gpio((port), (pin), false)
#define osDelay(t)           sim_delay(t)
#define osThreadNew(f, a, attributes) (sim_thread_new((void (*)(void *))(f), (a)), (void)(attributes))
#include "Ramps.c"
#undef gpioSet
#undef gpioReset
#undef osDelay
#undef osThreadNew

/* Input-capture setup affects physical edges, not supplied encoder counts. */
HAL_StatusTypeDef initScaleTimer(TIM_HandleTypeDef *timer, uint16_t filter) {
    (void)timer;
    (void)filter;
    return HAL_OK;
}

/* Power-on, in main.c's order. */
static void start_motion(void) {
    static bool saved;
    static uint16_t initial_cycles;
    if (!saved) {
        initial_cycles = servoCycles;
        saved = true;
    }
    servoCycles = initial_cycles;
    servoCyclesCounter = 0;

    memset(&board, 0, sizeof board);
    memset(counters, 0, sizeof counters);
    memset(&simDWT, 0, sizeof simDWT);
    for (int index = 0; index < SCALES_COUNT; ++index) {
        timers[index].Instance = &counters[index];
        board.shared.scales[index].timerHandle = &timers[index];
    }
    tim9 = (TIM_HandleTypeDef){ .Init = { .Prescaler = 100 - 1, .Period = 10 - 1 } };
    board.synchroRefreshTimer = &tim9;
    board.commUart = &uart;
    step_level = dir_level = ena_level = false;
    motor = 0;
    ticks = 0;
    task_count = 0;

    RampsStart(&board);
    SettingsApply(&board.shared);
#if SIM_HAS_START_MOTION
    RampsStartMotion(&board);
#endif
    /* Firmware before the servo-cycles fix starts TIM9 with a zero divisor. ARM
     * returns x for x % 0; the host would trap. This counts the same way until
     * the speed task sets the real period. */
    if (servoCycles == 0)
        servoCycles = UINT16_MAX;
    run_due_tasks();                             /* each task reaches its first delay */
}

/* Advance `count` ticks while the handwheels move evenly to `target`, given as
 * absolute counts since the library was loaded or the last sim_origin(). */
static void run_ticks(uint32_t count, const int64_t target[SCALES_COUNT]) {
    int64_t start[SCALES_COUNT];
    memcpy(start, fed, sizeof start);
    for (uint32_t k = 1; k <= count; ++k) {
        for (int i = 0; i < SCALES_COUNT; ++i) {
            int64_t now = start[i] + (target[i] - start[i]) * k / count;
            counters[i] = (uint32_t)(counters[i] + (uint64_t)(now - fed[i])) & 0xFFFFU;
            fed[i] = now;
        }
        simDWT.CYCCNT += SIM_CYCLES_PER_TICK;
        SynchroRefreshTimerIsr(&board);
        if (++ticks >= next_wake)
            run_due_tasks();
    }
}

static void __attribute__((unused)) sim_row_wait(void) {
    run_ticks(SIM_TICKS_PER_MS, fed);            /* 1 ms, handwheels still */
}
