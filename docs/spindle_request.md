# Spindle run request

Lets an operator ask for the spindle to run, and take that back. It is a bench
feature: the default firmware records the request and drives no pin.

The hard part is not turning an output on. It is never turning it on by
accident: after a stop, a reboot, a reconnect or a repeated line.

**Invariant:** the output turns on only when a fresh `spindle start` line arrives
while no stop is held.

## Wire contract

Framing, checksum and `crc=` line are those of [protocol_design.md](protocol_design.md) A.

| Command | Effect | Reply body |
|---|---|---|
| `spindle` | none (read) | status |
| `spindle start` | request on, unless a stop is held or the line is stale | status, `error=stop held` or `error=stale line` |
| `spindle stop` | request off, stop held | status |
| `spindle release` | clears the held stop; request stays off | status |

Status is always these three lines, in this order:

```
spindle.run=0          1 = the firmware is commanding run
spindle.stop=0         1 = a stop is held; start is refused
spindle.output=mock    mock = no pin driven; pa4 = bench build
```

A session, with the blank terminator and `crc=` lines left out:

```
> spindle start        spindle.run=1  spindle.stop=0  spindle.output=mock
> spindle stop         spindle.run=0  spindle.stop=1  spindle.output=mock
> spindle start        error=stop held
> spindle release      spindle.run=0  spindle.stop=0  spindle.output=mock
> spindle start        spindle.run=1  spindle.stop=0  spindle.output=mock
```

Rejected, with no change of state:

| Line | Reply |
|---|---|
| any other argument, extra arguments (`spindle start stop`, `spindle stop now`) | `error=usage: spindle [start\|stop\|release]` |
| `set spindle.run 1`, `get spindle.run` | `error=unknown variable` |
| bad `*HH` suffix | `error=bad checksum` |

A rejected `spindle stop` does not stop. Check the reply.

- `spindle.run` is what was commanded, not proof of rotation. Read rotation from
  `scales.speed` for whichever scale is on the spindle. The firmware does not
  know which one that is.
- A `spindle start` is **stale** if more than `SPINDLE_START_MAX_GAP_MS`
  (1000 ms, `Spindle.h`) passed between any two of its bytes, terminator
  included. It answers `error=stale line` and changes nothing. Without this, a
  start left unterminated in the receive buffer would run whenever a newline
  arrived. Silence before the first byte does not count. The cost: typing it by
  hand with a pause over a second is refused, so type it again.
- Only `spindle start` is checked. A stale `stop`, `release` or any other command
  runs as before.
- A held stop outranks a start. In `SpindleStep()`, events given together resolve
  as stop, then release, then start; a discarded start is not queued.
- An empty line repeats the last command, **except** after `spindle start`, where
  it answers `error=no previous command`.
- `save`, `load`, `settings` and `sta` neither carry nor change the request.
  Settings v4 is unchanged.
- Boot, `reset`, `update` and `rollback` leave the request off and no stop held.
  A held stop does not survive a reboot.
- Older firmware answers `error=unknown command`.

## Host rules

- Send `spindle start` only for a fresh operator action. Never from reconnect,
  profile restore or a retry after a lost reply; read `spindle` instead.
- Send `spindle start` as one write, so no gap opens inside it.
- On connect, send `spindle stop` first and repeat it until the reply shows
  `spindle.stop=1`. Leftover bytes in the receive buffer join the first line sent,
  which is then rejected as a whole.
- Repeat `spindle stop` until it is acknowledged. The link is half duplex: bytes
  sent while the board is replying are dropped. **A serial stop is not an
  emergency stop.**

## Open before a real drive

- **Link loss.** A silent host leaves the request on forever. A watchdog would
  stop it, at the cost of a host that must keep talking. Not decided.
- **Faults.** `HardFault_Handler` and `Error_Handler` spin without touching the
  output, and no independent watchdog runs. A hung protocol task holds the level.
- **Pin and polarity.** PA4 (`SPARE_3`) active high is a candidate only. It
  floats from reset until `RampsStart()` configures it, and in the bootloader, so
  the interface needs an external pull to the off level.
- **Wiring.** Drive interface, level and isolation are unchosen. Stop may need
  its own signal or a brake, separate from removing run.
- **Physical stop input.** There is none; "stop held" exists only in firmware.

## Logic-analyser check (drive disconnected)

Build `pio run -d app -e drdro_f411ce_spindle_bench`; `spindle` must report
`spindle.output=pa4`. Nothing is connected to PA4 except the analyser and a 10 k
pull-down. Capture PA4, USART1 RX (PA10) and TX (PA15), with common ground.
Trigger on any PA4 edge and keep capturing through each step.

| Step | Action | PA4 expected |
|---|---|---|
| 1 | Power up, wait 10 s | low, no pulses |
| 2 | Press reset; also power-cycle | low, no pulses |
| 3 | `spindle start` | one rising edge |
| 4 | empty line, `spindle`, `sta`, `save`, `load` | stays high |
| 5 | `spindle stop` | one falling edge |
| 6 | `spindle start`, empty line | stays low |
| 7 | `spindle release`, wait 10 s | stays low |
| 8 | `spindle start` | one rising edge |
| 9 | Unplug RS485 for 60 s, reconnect | stays high (no watchdog yet) |
| 10 | `reset` while high | falls, stays low after reboot |
| 11 | `spindle start`, then `update`; `reset` to return | falls, stays low |
| 12 | `spindle start`, press the reset button | falls, stays low |
| 13 | Send `spindle release`, then `spindle start` with no newline; wait 5 s; send `\n` | stays low, `error=stale line` |
| 14 | `spindle start` sent normally | one rising edge |

Record the delay from the last request byte to each edge. Afterwards, flash the
default build again and confirm PA4 stays low through step 3.
