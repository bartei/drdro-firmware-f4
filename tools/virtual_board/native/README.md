# Native virtual board library

Build with Python 3.10+ and a Linux C compiler (CC defaults to cc). The
firmware directory can be a different checkout or an extracted source archive.

```sh
python3 tools/virtual_board/native/build.py --firmware . --output /tmp/drdro-board.so
```

The library compiles the selected firmware's actual line protocol using its
native-test HAL and RTOS mocks. The selected firmware version is reported via
the usual git-describe convention. A build can supply `--version v1.9.0`
for a paired release candidate.

Firmware settings save and load use the actual SettingsStore code, with
the flash addresses redirected to two in-memory slots. The build generates
temporary copies of the settings header and store with these address
adjustments. This keeps the settings layout, defaults, CRC and slot selection
in firmware source. It also avoids writing to the selected checkout.

Spindle and advisory following-error sources are compiled automatically
when present. Their state machines and command handlers come from the
selected firmware.

## Library API

Call from a single thread or serialize access around the library. It owns one
virtual board.

| Function | Behavior |
| --- | --- |
| `void sim_origin(const int64_t *counts)` | Set the absolute encoder counts that later `sim_run` calls move from. |
| `void sim_run(uint32_t ticks, const int64_t *counts)` | Advance firmware time, moving the four encoder counters evenly to `counts`. |
| `void sim_servo(double *out)` | Servo registers and pins, in the order of `SERVO` in `link.py`. |
| `void sim_init(void)` | Factory start with firmware defaults and empty encoder counters. Clears previously saved RAM settings. |
| `void sim_set_scale(int index, int32_t position, int32_t speed)` | Supply raw position and speed (counts and counts/s). Indices start at zero. |
| `int32_t sim_position(int index)` | Read position, including firmware protocol writes. |
| `int sim_feed(const uint8_t *data, size_t n, uint8_t *out, size_t capacity)` | Feed raw bytes to the firmware receiver. Returns the length of complete response bytes, zero if none, or -1 if output overflowed. Commands still execute on overflow. |
| `int sim_spindle(void)` | Read the spindle run request (0 or 1), or -1 on a board without spindle support. |
| `void sim_disconnect(void)` | Forget the partial and last command on a transport disconnect. Preserve application and flash state. |

A reset command reboots the virtual application and reloads its saved RAM
settings. The bootloader and alternate firmware images are outside this
simulation. Their genuine acknowledgements are returned, then the library
stops answering until sim_init is called.

The library runs the selected tree's `Ramps.c`. `sim_run` advances it one TIM9
period (10 us) at a time: it moves the encoder counters, calls the real
`SynchroRefreshTimerIsr` and resumes the firmware's tasks when their `osDelay`
has elapsed. The tasks are coroutines, so their loops and locals are the
firmware's. Startup follows `main.c`. A command that waits for the step ISR
(`row engage`, `row cancel`, `set servo.mode 0`, `load`) lets time run while it
waits. `sim_servo` reports the servo registers and the STEP, DIR and ENA pins;
the motor position is counted from those pins only.

`sim_set_scale` still writes a position and speed directly, for protocol tests.
The speed task replaces the speed on its next run.

Not modelled: interrupt latency, preemption between tasks, pulse width, DIR
setup time, hardware filtering, and motor mechanics. On firmware that starts
TIM9 with a zero step period the adapter counts as ARM would until the speed
task sets it. Statics added to `Ramps.c` or `Protocol.c` survive the simulated
reset unless the adapter clears them.

## Verification

Run the adapter's standalone tests with the selected firmware source tree.

```sh
python3 tools/virtual_board/native/test_adapter.py --firmware .
# Add --live-sync, --follow, --spindle and/or --row to assert the expected capabilities.
```

Verified against 3ee806d (upstream), ebca822 (live sync), 0ba9006
(spindle), and a combined sync, following-error and spindle candidate.
