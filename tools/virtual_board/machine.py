"""Virtual encoders in physical units. No motor, load or cutting model."""
from dataclasses import dataclass
import math

LIMIT = 1_000_000  # units either side of zero


def wrap32(value):
    """Wrap like the firmware's int32 position counters."""
    return (value + 2**31) % 2**32 - 2**31


@dataclass
class Axis:
    name: str
    index: int
    per_unit: int = 1000
    unit: str = "mm"
    position: float = 0.0       # true machine position, whichever way the encoder counts
    rate: float = 0.0
    reversed: bool = False      # encoder counts down as the position goes up

    @property
    def sign(self):
        return -1 if self.reversed else 1

    @property
    def counts(self):
        return self.sign * round(self.position * self.per_unit)

    @property
    def speed(self):
        return self.sign * round(self.rate * self.per_unit)

    def move_to(self, value):
        if not math.isfinite(value) or abs(value) > LIMIT:
            raise ValueError("Enter a finite position within ±1,000,000 units")
        self.position = round(value * self.per_unit) / self.per_unit

    def advance(self, seconds):
        self.position = max(-LIMIT, min(LIMIT, self.position + self.rate * seconds))


@dataclass
class Spindle:
    setting: float = 1200
    acceleration: float = 600  # RPM per second
    reduction: float = 6
    backgear: bool = False
    reverse: bool = False
    running: bool = False
    rpm: float = 0
    turns: float = 0
    per_turn: int = 3600
    name: str = "S"
    index: int = 3

    @property
    def target(self):
        if not self.running:
            return 0.0
        rpm = self.setting / self.reduction if self.backgear else self.setting
        return -rpm if self.reverse else rpm

    @property
    def counts(self):
        return round(self.turns * self.per_turn)

    @property
    def speed(self):
        return round(self.rpm * self.per_turn / 60)

    @property
    def state(self):
        target = self.target
        if self.rpm == target:
            return "at speed" if target else "stopped"
        if self.rpm * target < 0:
            return "reversing"
        return "ramping up" if abs(target) > abs(self.rpm) else "ramping down"

    def advance(self, seconds):
        # Integrate the ramp and any remaining constant-speed segment exactly.
        target = self.target
        delta = target - self.rpm
        ramp = min(seconds, abs(delta) / self.acceleration)
        end = self.rpm + math.copysign(self.acceleration * ramp, delta)
        if ramp < seconds:
            end = target
        self.turns += ((self.rpm + end) * ramp / 2 + target * (seconds - ramp)) / 60
        self.rpm = end


class Machine:
    def __init__(self, preset, *, spindle=True, rpm=1200, ramp=600, gear=6):
        self.preset = preset
        if preset == "mill":
            self.axes = [Axis("X", 0), Axis("Y", 1, reversed=True), Axis("Z", 2)]
        elif preset == "lathe":
            # X is the cross slide, Z the carriage, T the tailstock.
            self.axes = [Axis("X", 0, reversed=True), Axis("Z", 1), Axis("T", 2)]
        else:
            raise ValueError("Unknown preset")
        self.spindle = Spindle(rpm, ramp, gear) if spindle else None
        self.channels = self.axes + ([self.spindle] if spindle else [])

    def advance(self, seconds):
        for channel in self.channels:
            channel.advance(seconds)
