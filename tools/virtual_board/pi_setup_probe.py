"""Follow MACHINES.md on a blank Pi copy by pressing the app's own controls.

Every value goes in through the widget an operator would use: toolbar, setup
buttons, keypad keys, drop-downs, toggles and text boxes. Used by test_pi.py
with --pi-blank and the script's axes parked at +1 mm; PROBE_PRESET names the
machine and PROBE_OUT gets setup.json and a picture of each screen.
"""
import asyncio
import json
import os
from pathlib import Path
import sys
import traceback

from dro.app import MainApp

OUT = Path(os.environ["PROBE_OUT"])
PRESET = os.environ["PROBE_PRESET"]
PORT = os.environ["PROBE_PORT"]
GEARS, BACKSPACE, PLUS_MINUS, TICK = "\uf085", "\uf55a", "\ue43c", "\uf00c"


async def pause(seconds=0.15):
    await asyncio.sleep(seconds)


async def press(widget):
    widget.trigger_action(0)
    await pause()


def walk(root):
    yield root
    for child in reversed(root.children):
        yield from walk(child)


class Operator:
    def __init__(self, app):
        from kivy.core.window import Window
        self.app, self.window = app, Window

    def screen(self):
        return self.app.manager.current_screen

    def button(self, text, root=None):
        from kivy.uix.button import Button
        found = [w for w in walk(root or self.screen())
                 if isinstance(w, Button) and w.text == text]
        if not found:
            raise LookupError(f"no button {text!r} on {self.app.manager.current}")
        return found[0]

    async def tap(self, text, root=None):
        await press(self.button(text, root))

    def item(self, name):
        found = [w for w in walk(self.screen())
                 if getattr(w, "name", None) == name and hasattr(w, "value")]
        if not found:
            raise LookupError(f"no field {name!r} on {self.app.manager.current}")
        return found[0]

    async def keypad(self, text):
        from dro.components.popups.keypad import Keypad
        pad = next(w for w in self.window.children if isinstance(w, Keypad))
        for key in text:
            await self.tap(PLUS_MINUS if key == "-" else key, pad)
        await self.tap(TICK, pad)
        await pause(0.4)

    async def number(self, name, text):
        item = self.item(name)
        await press(self.button(str(item.value), item))
        await self.keypad(text)
        assert float(item.value) == float(text), (name, item.value, text)

    async def text(self, name, text):
        from kivy.uix.textinput import TextInput
        item = self.item(name)
        field = next(w for w in walk(item) if isinstance(w, TextInput))
        field.focus = True
        field.text = text
        field.dispatch("on_text_validate")          # Enter
        field.focus = False
        await pause()
        assert item.value == text, (name, item.value)

    async def toggle(self, name, on):
        item = self.item(name)
        if bool(item.value) != on:
            await press(self.button("ON" if item.value else "OFF", item))
        assert bool(item.value) == on, name

    async def choose(self, name, option):
        item = self.item(name)
        await press(item.ids.main_button)
        await self.tap(option, item.dropdown)
        await pause(0.3)
        assert item.value == option, (name, item.value)

    async def picture(self, name):
        await pause(0.3)
        Path(self.window.screenshot(name=str(OUT / f"{name}.png"))).replace(OUT / f"{name}.png")

    async def back(self, times=1):
        for _ in range(times):
            await self.tap("Back")
            await pause(0.3)

    async def setup(self, page):
        await self.tap(page)
        await pause(0.4)


async def configure(app, op):
    names = ["X", "Y", "Z", "S"] if PRESET == "mill" else ["X", "Z", "T", "S"]
    backwards = 1 if PRESET == "mill" else 0

    await op.tap(GEARS)
    await pause(0.4)
    await op.picture("0-setup")

    await op.setup("Connection")
    await op.choose("Transport", "tcp")
    await op.text("Board IP", "127.0.0.1")
    await op.number("TCP Port", PORT)
    try:
        await op.tap("Apply & Reconnect")
    except LookupError:                  # older builds: an "Apply" button on that row
        await op.tap("Apply")
    for _ in range(100):
        await pause(0.1)
        if app.board.connected:
            break
    assert app.board.connected, "no link after Apply & Reconnect"
    await op.picture("1-connection")
    await op.back()

    await op.setup("Inputs")
    for i in range(4):
        await op.setup(f"Input {i}")
        if i == 3:
            await op.toggle("Spindle Mode", True)
            await op.number("Encoder PPR", "3600")
            await op.number("Gear Ratio Num", "1")
            await op.number("Gear Ratio Den", "1")
        else:
            await op.number("Ratio Numerator", "-1" if i == backwards else "1")
            await op.number("Ratio Denominator", "1000")
        await op.picture(f"2-input-{i}")
        await op.back()
    await op.back()

    await op.setup("Axes")
    for i, name in enumerate(names):
        await op.setup(f"Axis {i}: {app.axes[i].axis_name}")
        await op.text("Axis Name", name)
        await op.toggle("Spindle Mode", name == "S")
        assert op.item("Scale Input").value == f"Input {i}"
        await op.picture(f"3-axis-{i}")
        await op.back()
    await op.back()

    await op.setup("ELS")
    await op.choose("Spindle Axis", "S")
    await op.choose("Saddle Axis (Z)", "Z")
    await op.choose("Cross Slide Axis (X)", "X")
    await op.picture("4-els")
    await op.back()

    await op.setup("Servo")
    if PRESET == "mill":
        await op.toggle("ELS Mode", False)
        await op.number("Ratio Numerator", "9")
        await op.number("Ratio Denominator", "40")
        await op.number("Units per 1 turn of the axis [360]", "360")
    else:
        await op.toggle("ELS Mode", True)
        await op.toggle("Pitch in Inch", False)
        await op.number("Lead Screw Pitch in MM", "2")
        await op.number("Lead Screw Pitch Steps", "800")
    shown = [op.item("Maximum Speed (Steps/s)").value, op.item("Acceleration (Steps/s^2)").value]
    await op.picture("5-servo")
    await op.back(2)                                 # to the setup menu, then home
    assert app.manager.current == "home", app.manager.current
    return shown


async def check_servo(app, op):
    """The servo checks at the end of MACHINES.md, from the home screen."""
    home = op.screen()
    if PRESET == "mill":
        bar = home.current_layout
        await op.tap(app.servo.name, bar)            # R
        await pause(1)
        await op.tap("12", bar)                      # Divisions
        await op.keypad("4")
        await op.tap("\uf061", bar)                  # right arrow
        await pause(5)
    else:
        await op.tap("IDX", home)                    # the mode button
        await pause(0.4)
        from dro.components.popups.mode_popup import ModePopup
        popup = next(w for w in op.window.children if isinstance(w, ModePopup))
        await op.tap("JOG", popup)
        await pause(1)
        bar = home.current_layout
        await op.tap(app.servo.name, bar)            # R
        await pause(0.5)
        await op.tap("0", bar)                       # Des.Speed
        await op.keypad("200")
        await op.tap("Start", bar)
        await pause(3)
        await op.tap("Stop", bar)
        await pause(3)


async def drive(app):
    await pause(2)
    op = Operator(app)
    before = {"axes": [a.axis_name for a in app.axes], "connected": app.board.connected}
    board_values = await configure(app, op)
    await pause(1)
    await check_servo(app, op)
    await op.picture("6-home")
    seen = {
        "before": before,
        "axes": {a.axis_name: {"position": a.scaledPosition, "speed": a.speed,
                               "spindle": a.spindleMode} for a in app.axes},
        "inputs": [[i.ratioNum, i.ratioDen, i.spindleMode] for i in app.inputs],
        "els": [app.els.spindle_axis_index, app.els.z_axis_index, app.els.x_axis_index],
        "board_values": board_values,
        "servo": {"position": app.servo.scaledPosition,
                  "steps": app.board.fast_data_values["servoCurrent"],
                  "ratio": [app.servo.ratioNum, app.servo.ratioDen]},
    }
    (OUT / "setup.json").write_text(json.dumps(seen, indent=1))
    finish()


def finish():
    # Not app.stop(): a label redraw still queued then can crash Kivy on the way out.
    sys.stdout.flush()
    os._exit(0)


async def run_probe(app):
    try:
        await drive(app)
    except Exception:
        traceback.print_exc()               # or the app would sit until the timeout
        sys.stderr.flush()
        finish()


class Probe(MainApp):
    def on_start(self):
        self.probe = asyncio.get_running_loop().create_task(run_probe(self))


asyncio.run(Probe().async_run())
