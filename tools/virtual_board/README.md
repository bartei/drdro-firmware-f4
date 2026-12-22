# Virtual drDRO board

Run the Pi DRO against this firmware tree with no hardware. The simulator builds
the real line protocol for the host, listens on loopback and lets you play the
part of the encoders and spindle. Python 3.10+, Linux and a C compiler.

From the firmware root, panel and Pi app together:

```sh
/path/to/pi/.venv/bin/python -m tools.virtual_board mill --panel --pi /path/to/pi-checkout
```

Without `--panel` it runs headless and needs only the standard library. Without
`--pi`, connect a Pi app to 127.0.0.1 port 5555 over TCP. Closing the panel or
the Pi app, or pressing Ctrl-C, ends the run.

`--pi` copies `dro/` to a temporary folder with its own HOME and config.ini,
preset for the machine, and refuses to start if Python would import `dro` from
anywhere else. The checkout and your settings are not touched. Changes made in
that DRO are lost on exit. Sample drawings in the checkout
(`tests/fixtures/dxf/*.dxf`) are copied to `~/dxf-samples` of that HOME.

| Preset | Input 0 | Input 1 | Input 2 | Input 3 |
| --- | --- | --- | --- | --- |
| `mill` | X | Y, reversed | Z | S |
| `lathe` | X (cross slide), reversed | Z (carriage) | T (tailstock) | S |

`--no-spindle` omits S. Linear channels use 1000 counts/mm, S 3600 counts/rev.
A reversed encoder counts down as the machine moves in the + direction; the
panel shows true positions and the DRO needs a negative ratio.

`--pi-blank` starts that copy with no settings, to practise entering them.
[MACHINES.md](MACHINES.md) lists every value.

## Panel

- **Axes.** Type a signed position in mm and press Go, step by the selected
  increment, or hold `<< hold` / `hold >>` to move at the selected speed.
  Releasing, losing window focus or minimizing stops the motion; it does not
  resume by itself. Raw is what the firmware reports.
- **Keys.** With the panel focused, held keys jog at the selected speed and
  Shift+key moves one step. Right, Up and PageUp are positive. They do nothing
  while a text field is being edited.

  | Preset | Left/Right | Down/Up | PageDown/PageUp |
  | --- | --- | --- | --- |
  | `mill` | X | Y | Z |
  | `lathe` | Z (carriage) | X (cross slide) | T (tailstock) |

- **Spindle.** RPM setting, direction, backgear (`--gear`, 6:1) and Start/Stop.
  Actual RPM follows a linear ramp (`--ramp`, 600 RPM/s).
- **Follow mode.** `--follow-spindle` disables Start/Stop: only the firmware
  spindle request turns S. After Stop and release it stays off until a new start.
- **Link.** The poll count updates once a second. *Drop once* closes the socket and lets the DRO reconnect. *Unplug*
  refuses connections until *Reconnect*. The board keeps its state through both.
  A very short drop may go unnoticed by the DRO; use Unplug to force it.
- **Reset board** (press twice) restores factory settings and zeroes the
  counters. Encoders and spindle stay where they are.

## Scenarios

`--script FILE` plays one command per line, with or without the panel. See
`demo.txt`.

| Line | Effect |
| --- | --- |
| `x 5`, `y 0`, `z -1.25` | absolute position in mm |
| `wait 2` | seconds |
| `rpm 900`, `start`, `stop` | spindle; no `start`/`stop` in follow mode |
| `direct`, `backgear`, `forward`, `reverse` | gear and direction |
| `drop`, `unplug`, `replug`, `reset` | link and board |
| `shot file.png` | picture of the panel (needs `--panel`) |
| `quit` | exit; otherwise the last state holds |

## Tests

```sh
python3 -m unittest tools.virtual_board.test_virtual_board      # headless
DRO_FIRMWARE=/path/to/tree python3 -m unittest tools.virtual_board.test_servo
xvfb-run -a /path/to/pi/.venv/bin/python -m unittest tools.virtual_board.test_panel
DRO_PI=/path/to/pi-checkout DRO_SHOTS=/tmp/shots xvfb-run -a \
    /path/to/pi/.venv/bin/python -m unittest tools.virtual_board.test_pi
```

The last one starts the real Pi GUI on both presets and leaves screenshots in
`DRO_SHOTS`.

## Servo output

The firmware's own step ISR and tasks run in real time, fed by the simulated
encoders, so sync, jog, indexing moves and ENA work from the Pi app. The panel
and `--trace` show requested and emitted steps, backlog, direction, speed, mode
and enable. *Motor position* is the number of STEP pulses counted on the pins.
It is not a measured axis: there is no load, inertia, missed step or feedback,
and it moves no encoder. After a stall longer than 0.25 s the firmware runs only
0.25 s and reports the rest as slipped.

## Limits

Select another source tree with `--firmware PATH`; see [native](native/README.md).
No physics, hardware timing or flashing. After a firmware `update` command the
board stops answering until it is reset.
