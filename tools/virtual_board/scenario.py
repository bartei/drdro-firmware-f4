"""Timed text scenarios, shared by the headless and panel modes."""
import asyncio
import math


async def scenario(link, path, shot=None):
    """Play `path`, then hold the final state. `quit` returns early.

    `shot` saves a picture of the panel; it is None in headless mode.
    """
    axes = {axis.name.lower(): axis for axis in link.machine.axes}
    spindle = link.machine.spindle
    actions = {"drop": link.drop, "unplug": link.unplug, "replug": link.replug,
               "reset": link.reset_board}
    switches = {}
    if spindle:
        switches = {"backgear": ("backgear", True), "direct": ("backgear", False),
                    "reverse": ("reverse", True), "forward": ("reverse", False)}
    for n, line in enumerate(path.read_text().splitlines(), 1):
        words = line.split("#")[0].split()
        if not words:
            continue
        fields = [word.lower() for word in words]
        link.tick()
        try:
            if len(fields) == 2 and fields[0] == "shot" and shot:
                await shot(words[1])
            elif len(fields) == 2:
                key, value = fields[0], float(fields[1])
                if not math.isfinite(value):
                    raise ValueError
                if key == "wait" and value >= 0:
                    await asyncio.sleep(value)
                elif key in axes:
                    axes[key].move_to(value)
                elif key == "rpm" and spindle and 0 <= value <= 6000:
                    spindle.setting = value
                else:
                    raise ValueError
            elif len(fields) != 1:
                raise ValueError
            elif fields[0] in actions:
                actions[fields[0]]()
            elif fields[0] == "quit":
                return
            elif spindle and fields[0] in ("start", "stop") and not link.follow:
                link.switch_spindle(fields[0] == "start")
            elif fields[0] in switches:
                setattr(spindle, *switches[fields[0]])
            else:
                raise ValueError
        except ValueError:
            raise ValueError(f"{path} line {n} is invalid for this machine: {line}") from None
    await asyncio.Future()  # Hold the final state until Ctrl-C.
