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

Encoder counts and speeds are supplied by the caller. The step ISR and
periodic speed/enable tasks presently do not run. Servo step counters
therefore remain zero. Following error samples genuine encoder counts
and the step counter through the firmware monitor on encoder injection and
command processing. Hardware filtering, motor mechanics and actual pulse
timing are outside this model.

## Verification

Run the adapter's standalone tests with the selected firmware source tree.

```sh
python3 tools/virtual_board/native/test_adapter.py --firmware .
# Add --live-sync, --follow and/or --spindle to assert the expected capabilities.
```

Verified against 3ee806d (upstream), ebca822 (live sync), 0ba9006
(spindle), and a combined sync, following-error and spindle candidate.
