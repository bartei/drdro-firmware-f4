# Following error

Did the motor move as far as the step pulses asked? A stall, lost steps or a
slipping coupling leaves the feedback encoder behind the emitted step count. The
monitor reports that difference. It is **advisory**: it never writes mode,
motion, enable or fault state, and nothing stops on alarm.

## Wire contract

Framing is unchanged (`key=value` lines, `crc=HH`, blank line). The `crc` values
are omitted below. `sta` is unchanged.

    link                                                   report
    link off                                               stop and clear
    link <scale> <num> <den> <tol> [<refsteps> <refpos>]   configure and start

| Argument | Range | Meaning |
|---|---|---|
| `scale` | 0..3 | feedback encoder; independent of `scales.sync` and ratios |
| `num` | -1000000..1000000, not 0 | with `den`: encoder counts per emitted step |
| `den` | 1..1000000 | the sign lives in `num` |
| `tol` | 0..2147483647 | allowed `abs(error)` in counts; 0 = exact |
| `refsteps` | 0..4294967295 | `servo.pos` at the reference |
| `refpos` | -2147483648..2147483647 | `scales.pos[scale]` at the same instant |

Without `refsteps refpos` the current sample becomes the reference. Give both
only to restore a known pair; they must be within 2^31 of the current values.
The command validates everything before changing anything. Every successful
form replies with the full report.

An empty line normally repeats the last command. It never repeats a `link` change:
after `link off` or `link <...>`, accepted or rejected, an empty line replies with
the `link` report. A reconnect flush or stray Enter therefore cannot take a new
reference and hide an error.

### Examples

Start on scale 2, 4 counts per step, reversed, tolerance 40, with
`servo.pos=1200` and `scales.pos[2]=-300`:

    > link 2 -4 1 40
    link.valid=1
    link.alarm=0
    link.error=0
    link.scale=2
    link.num=-4
    link.den=1
    link.tol=40
    link.refsteps=1200
    link.refpos=-300
    link.steps=1200
    link.pos=-300

After 500 pulses with the encoder 48 counts short (`link`):

    link.valid=1
    link.alarm=1
    link.error=48
    link.scale=2
    link.num=-4
    link.den=1
    link.tol=40
    link.refsteps=1200
    link.refpos=-300
    link.steps=1700
    link.pos=-2252

Predicted travel is `500 * -4 = -2000`; measured is `-1952`; error is `+48`.

`link off` replies with every `link.*` value 0. At boot the reply is the same.

| Request | Reply body |
|---|---|
| `link 4 1 1 0`, `link 0 0 1 0`, `link 0 1 0 0` | `error=value out of range` |
| `link 0 1 1`, `link on` | `error=usage: link [off \| <scale> <num> <den> <tol> [<refsteps> <refpos>]]` |
| `set link.tol 5` | `error=read-only` |
| `link` on older firmware | `error=unknown command` |
| `get link.error` on older firmware | `error=unknown variable` |

`error=busy` means no coherent sample could be taken; nothing changed, retry.

Each `link.*` name also works with `get` and appears in `settings`. For a
display, use `link`: its fields come from one sample, separate `get`s may not.

**Read `link.valid` first.** When it is 0, `error` and `alarm` are 0 and say
nothing about the machine.

## Reference validity

The reference is dropped (`valid=0`, configuration still readable) when:

- the board boots or resets (configuration is lost too; it is never saved);
- the host writes `scales.pos` for the feedback scale, even with the same value.

`link off` clears it, and a new `link <...>` replaces it. `save`, `load`,
`servo.mode` changes and ratio changes leave it alone. With the drive disabled
the shaft can be turned by hand or settle to a full step; that shows as error,
correctly. Re-reference after re-enabling.

The firmware cannot see an encoder that was unplugged, lost power or changed
filter setting, or a driver that changed microstepping. Re-reference after any
of those.

## Arithmetic

    predicted = round((servo.pos - refsteps) * num / den)
    error     = (scales.pos[scale] - refpos) - predicted
    alarm     = abs(error) > tol

- `servo.pos` counts emitted pulses. `servo.desiredSteps` (requested) is not used.
- Rounding is to nearest, halves away from zero, on total travel, so it never
  accumulates.
- Travel is summed sample to sample in 64 bits, so `servo.pos` and `scales.pos`
  may wrap. Each must move less than 2^31 between samples.
- `error` saturates at the int32 limits; `alarm` uses the unsaturated value.
- The product is split into quotient and remainder; it fits int64 for more than
  9e12 steps of travel at the largest ratio.

## Sampling and limits

`servoEnableTask` samples every 100 ms. It reads `servo.pos` and the feedback
position between two reads of the step ISR's cycle stamp and accepts the pair
only if the stamp did not change. The ISR is never masked.

- `alarm` is not latched and an excursion shorter than 100 ms can be missed.
  Poll faster than the sample rate if you need each sample; you cannot get more.
- The shaft lags the pulses. Tolerance must cover the normal lag, encoder
  quantisation and stepper settling (measure it on the bench).
- The reference is taken as truth. Referencing while the shaft is still moving
  builds the current lag into every later reading.

## Bench check (stepper with its own encoder)

Not yet run on hardware. Keep the axis uncoupled from the machine.

1. Wire the stepper's encoder to a spare scale input, say 3. `set servo.mode 1`.
2. Note `servo.pos` and `scales.pos[3]`, command `set servo.tgt 2000`, wait for
   `servo.tgt=0`. Counts per step = travel / 2000, sign included. Express it as
   `num den` (encoder counts per revolution / driver steps per revolution).
3. `link 3 <num> <den> 1000000`. Move forward and back at several speeds, polling
   `link`. Record the peak `error` during acceleration, reversal and settling.
4. Set `tol` to that peak plus margin. Repeat; `alarm` must stay 0.
5. Power off, disconnect the driver's STEP input, power on, repeat step 3's
   command and move. The board counts pulses the motor never sees: `alarm` must
   go to 1 and `error` must match minus the commanded travel in counts.
6. With the drive disabled, turn the shaft past `tol` and back: `alarm` sets,
   then clears.
7. `set scales.pos 3 0` with sync off on scale 3: `valid` must drop to 0.
