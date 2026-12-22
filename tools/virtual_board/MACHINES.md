# Setting up the sample machines

A blank DRO does not know which encoder is which axis, how far a count moves it,
or how to reach the board. This page gives every value for the simulator's mill
and lathe, so you can practise entering them.

```sh
/path/to/pi/.venv/bin/python -m tools.virtual_board mill --panel \
    --pi /path/to/pi-checkout --pi-blank
```

Use `lathe` for the other machine. Without `--pi-blank` the DRO starts with all
of this already entered. Either way it is a temporary copy: **what you enter is
lost when you close it.**

## Before you type

- **Text boxes** (Axis Name, Board IP): press Enter. Recent builds also keep the
  text when you tap elsewhere; older ones silently drop it.
- **Number buttons** open a keypad. For a negative number press **±**, then the
  digits, then the tick.
- **Setup** is the gears button at the bottom of the left toolbar. **Back** is at
  the top right of each screen.

## One encoder on each machine counts backwards

The mill's Y and the lathe's X (cross slide) count down as the machine moves in
the + direction. The panel and its keys show the true direction and mark the
axis *encoder reversed*; its raw count has the opposite sign. The DRO reads
correctly only with a **negative Ratio Numerator** on that input.

## Both machines

### 1. Setup > Connection

| Field | Value |
| --- | --- |
| Transport | `tcp` |
| Board IP | `127.0.0.1` |
| TCP Port | `5555` (or what you gave `--port`) |

Press **Apply & Reconnect** (on older builds, the **Apply** button on that row,
at the bottom of the screen). The **COM** light in the toolbar comes on. Leave the
serial and polling fields alone.

### 2. Setup > Inputs > Input 3 (the spindle)

| Field | Value |
| --- | --- |
| Spindle Mode | ON |
| Encoder PPR | `3600` |
| Gear Ratio Num | `1` |
| Gear Ratio Den | `1` |

## Mill

### 3. Setup > Inputs

Ratio is millimetres per count: the simulator sends 1000 counts per mm.

| Screen | Ratio Numerator | Ratio Denominator |
| --- | --- | --- |
| Input 0 (X) | `1` | `1000` |
| Input 1 (Y, reversed) | `-1` | `1000` |
| Input 2 (Z) | `1` | `1000` |

Leave Spindle Mode OFF on these.

### 4. Setup > Axes

Open each axis and set **Axis Name**. Leave **Scale Input** as it is.

| Screen | Axis Name | Spindle Mode | Scale Input |
| --- | --- | --- | --- |
| Axis 0 | `X` | OFF | Input 0 |
| Axis 1 | `Y` | OFF | Input 1 |
| Axis 2 | `Z` | OFF | Input 2 |
| Axis 3 | `S` | ON | Input 3 |

### 5. Setup > ELS

| Field | Value |
| --- | --- |
| Spindle Axis | `S` |
| Saddle Axis (Z) | `Z` |
| Cross Slide Axis (X) | `X` |

### 6. Setup > Servo

The servo turns a rotary table: 1600 steps per turn, so 360/1600 = 9/40 degrees
per step.

| Field | Value |
| --- | --- |
| ELS Mode | OFF |
| Ratio Numerator | `9` |
| Ratio Denominator | `40` |
| Units per 1 turn of the axis [360] | `360` |
| Maximum Speed (Steps/s) | `720` (the board's value) |
| Acceleration (Steps/s^2) | `120` (the board's value) |

The lead screw fields do not apply.

## Lathe

### 3. Setup > Inputs

Ratio is millimetres per count: the simulator sends 1000 counts per mm.

| Screen | Ratio Numerator | Ratio Denominator |
| --- | --- | --- |
| Input 0 (X cross slide, reversed) | `-1` | `1000` |
| Input 1 (Z carriage) | `1` | `1000` |
| Input 2 (T tailstock) | `1` | `1000` |

Leave Spindle Mode OFF on these. X reads slide travel, not diameter.

### 4. Setup > Axes

| Screen | Axis Name | Spindle Mode | Scale Input |
| --- | --- | --- | --- |
| Axis 0 | `X` | OFF | Input 0 |
| Axis 1 | `Z` | OFF | Input 1 |
| Axis 2 | `T` | OFF | Input 2 |
| Axis 3 | `S` | ON | Input 3 |

### 5. Setup > ELS

| Field | Value |
| --- | --- |
| Spindle Axis | `S` |
| Saddle Axis (Z) | `Z` |
| Cross Slide Axis (X) | `X` |

### 6. Setup > Servo

The servo turns the lead screw: 2 mm pitch, 800 steps per turn. Enter these in
order:

| Field | Value |
| --- | --- |
| ELS Mode | ON |
| Pitch in Inch | OFF |
| Lead Screw Pitch in MM | `2` |
| Lead Screw Pitch Steps | `800` |
| Maximum Speed (Steps/s) | `720` (the board's value) |
| Acceleration (Steps/s^2) | `120` (the board's value) |

The DRO works out the gearing (1/400 mm per step) when a lead screw field
changes, **not when ELS Mode is switched on**. Turn ELS Mode on first. ELS mode
greys out Ratio Numerator, Ratio Denominator and Units per turn.

## Check it

In the panel, choose step **1**, click an empty part of the panel, and use Shift
with a key for one step.

| Machine | Press | The DRO should read | Panel raw |
| --- | --- | --- | --- |
| mill | Shift+Right | X +1.000 | 1000 |
| mill | Shift+Up | Y +1.000 | -1000, reversed |
| mill | Shift+PageUp | Z +1.000 | 1000 |
| lathe | Shift+Up | X +1.000 | -1000, reversed |
| lathe | Shift+Right | Z +1.000 | 1000 |
| lathe | Shift+PageUp | T +1.000 | 1000 |

If the reversed axis reads −1.000, its numerator is missing the minus sign. If an
axis reads 1000, its denominator is still 1.

**Spindle:** press Start in the panel. S reads 1200 RPM.

**Mill servo:** in the DRO's IDX mode press **R** (it turns green), set
**Divisions** to `4` and press the right arrow. In about 4 s *Current* reads 90
and the panel shows 400 steps emitted.

**Lathe servo:** press the mode button on the left and choose **JOG**. Press
**R**, set **Des.Speed** to `200`, press **Start**, wait, then **Stop**.
*Position* equals the panel's emitted steps divided by 400. The DRO changes mode
only once the servo has stopped.

## Drawings to import

If the Pi checkout has sample drawings (`tests/fixtures/dxf/*.dxf`), the
temporary HOME holds copies in `dxf-samples/`. In the Plot view press **Open
DXF** and open that folder. `11_5spot.dxf` does not say which units it uses; the
import asks.
