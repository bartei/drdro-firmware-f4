"""Widgets for the control panel. Import through panel.create_panel only."""
import asyncio
import math
import os
import time

from kivy.app import App
from kivy.clock import Clock
from kivy.core.window import Window
from kivy.graphics import Color, Rectangle
from kivy.uix.boxlayout import BoxLayout
from kivy.uix.button import Button
from kivy.uix.label import Label
from kivy.uix.textinput import TextInput
from kivy.uix.togglebutton import ToggleButton

from .link import MODES

STEPS = (0.001, 0.01, 0.1, 1.0, 10.0)   # mm
SPEEDS = (0.1, 1.0, 5.0, 25.0)          # mm/s while held
HISTORY = 5
POLL_COUNT_PERIOD = 1.0                 # s between updates of the displayed poll count

LEFT, RIGHT, UP, DOWN, PAGEUP, PAGEDOWN = 276, 275, 273, 274, 280, 281


def jog_keys(across, updown, paged):
    """Keycode to (axis name, direction). Right, Up and PageUp are positive."""
    return {RIGHT: (across, 1), LEFT: (across, -1), UP: (updown, 1), DOWN: (updown, -1),
            PAGEUP: (paged, 1), PAGEDOWN: (paged, -1)}


# Arrows point the way the machine moves: a lathe's carriage runs left to right.
KEYS = {"mill": ("X", "Y", "Z"), "lathe": ("Z", "X", "T")}


def label(text="", width=None, align="left", **kwargs):
    widget = Label(text=text, halign=align, valign="middle", **kwargs)
    widget.bind(size=lambda w, size: setattr(w, "text_size", size))
    if width:
        widget.size_hint_x, widget.width = None, width
    return widget


def button(text, action=None, width=None, **kwargs):
    widget = Button(text=text, **kwargs)
    if action:
        widget.bind(on_release=lambda *_: action())
    if width:
        widget.size_hint_x, widget.width = None, width
    return widget


def row(*widgets, height=44):
    box = BoxLayout(size_hint_y=None, height=height, spacing=6)
    for widget in widgets:
        box.add_widget(widget)
    return box


def number_input(text, action, width=110):
    widget = TextInput(text=text, multiline=False, write_tab=False, font_size=18,
                       size_hint_x=None, width=width, padding=(8, 10))
    widget.bind(on_text_validate=lambda *_: action())
    return widget


class AxisRow:
    """Readout, signed absolute entry, single steps and press-and-hold for one axis."""

    def __init__(self, app, axis):
        self.app, self.axis = app, axis
        self.value = label(width=150, align="right", font_size=24, font_name="RobotoMono-Regular")
        self.counts = label(width=170, font_size=14)
        self.entry = number_input("0.000", self.go)
        self.minus = button("− step", lambda: self.step(-1), 80)
        self.plus = button("+ step", lambda: self.step(1), 80)
        self.back = button("<< hold", width=90)
        self.forward = button("hold >>", width=90)
        for widget in (self.back, self.forward):
            widget.always_release = True
            widget.bind(state=lambda *_: self.drive())
        self.widget = row(label(f"{axis.name}  [size=13]input {axis.index}[/size]", 90,
                                markup=True, font_size=24),
                          self.value, self.counts, self.entry,
                          button("Go", self.go, 46), self.minus, self.plus,
                          self.back, self.forward)

    def go(self):
        try:
            value = float(self.entry.text.strip())
            self.app.link.tick()
            self.axis.move_to(value)
            self.app.message = ""
        except ValueError:
            self.app.message = f"{self.axis.name}: enter a signed position in mm, within ±1,000,000"
        self.app.refresh()

    def step(self, sign):
        self.app.link.tick()
        value = self.axis.position + sign * self.app.step
        try:
            self.axis.move_to(value)
        except ValueError as error:
            self.app.message = f"{self.axis.name}: {error}"
        self.app.refresh()

    def drive(self):
        """Move only while a hold button or a jog key is down."""
        direction = (self.forward.state == "down") - (self.back.state == "down")
        direction += sum(sign for row, sign in self.app.keys.values() if row is self)
        self.app.link.tick()     # integrate the old rate up to this instant
        self.axis.rate = max(-1, min(1, direction)) * self.app.speed

    def cancel(self):
        self.back.state = self.forward.state = "normal"
        self.drive()

    def refresh(self):
        self.value.text = f"{self.axis.position:+.3f}"
        note = "\nencoder reversed" if self.axis.reversed else ""
        self.counts.text = f"mm    raw {self.app.link.raw(self.axis)}{note}"


class Root(BoxLayout):
    def __init__(self, **kwargs):
        super().__init__(orientation="vertical", padding=10, spacing=6, **kwargs)
        # An opaque background keeps export_to_png pictures readable.
        with self.canvas.before:
            Color(0.07, 0.08, 0.09, 1)
            background = Rectangle()
        self.bind(pos=lambda _, pos: setattr(background, "pos", pos),
                  size=lambda _, size: setattr(background, "size", size))


class PanelApp(App):
    title = "drDRO virtual board"

    def __init__(self, link, **kwargs):
        super().__init__(**kwargs)
        self.link = link
        self.step, self.speed = 0.1, 1.0
        self.message = ""
        self.reset_armed = 0.0
        self.polls_shown, self.polls_time = 0, -math.inf
        self.axis_rows = []
        self.keys = {}       # jog keys held down: keycode -> (AxisRow, direction)
        self.blocked = set()  # keys cancelled while down; ignored until released
        self.entries = []
        self.ready = asyncio.Event()

    # ── layout ──────────────────────────────────────────────────────
    def build(self):
        link, machine = self.link, self.link.machine
        root = Root()
        root.add_widget(row(label(f"Virtual {machine.preset}   firmware {link.fw.version}",
                                  font_size=18), height=28))

        self.link_text = label(font_size=16)
        self.plug = button("", self.toggle_plug, 110)
        self.reset = button("Reset board", self.reset_board, 210)
        root.add_widget(row(self.link_text, button("Drop once", link.drop, 100),
                            self.plug, self.reset))

        for axis in machine.axes:
            self.axis_rows.append(AxisRow(self, axis))
            root.add_widget(self.axis_rows[-1].widget)
        root.add_widget(row(
            label("Step (mm)", 80), *self.choices("step", STEPS),
            label("Hold (mm/s)", 110, "right"), *self.choices("speed", SPEEDS), height=36))
        across, updown, paged = KEYS[machine.preset]
        root.add_widget(row(label(
            f"Keys: Left/Right = {across}    Down/Up = {updown}    PgDn/PgUp = {paged}"
            "    (held: hold speed; with Shift: one step)", font_size=14), height=22))

        if machine.spindle:
            self.build_spindle(root)
        else:
            root.add_widget(row(label("No spindle (--no-spindle)"), height=30))

        self.build_servo(root)
        self.message_text = label(color=(1, 0.7, 0.2, 1), font_size=14)
        root.add_widget(row(self.message_text, height=22))
        root.add_widget(row(label("Commands from the DRO, newest first (sta polls only counted)",
                                  font_size=13, color=(0.6, 0.6, 0.6, 1)), height=20))
        self.history = Label(halign="left", valign="top", font_size=13,
                             font_name="RobotoMono-Regular")
        self.history.bind(size=lambda w, size: setattr(w, "text_size", size))
        root.add_widget(self.history)
        self.entries = [axis_row.entry for axis_row in self.axis_rows]
        if machine.spindle:
            self.entries.append(self.rpm_entry)
        for entry in self.entries:
            # Start typing and any motion stops.
            entry.bind(focus=lambda _, focused: focused and self.cancel_holds())
        return root

    def choices(self, name, values):
        widgets = []
        for value in values:
            widget = ToggleButton(text=f"{value:g}", group=name, allow_no_selection=False,
                                  state="down" if value == getattr(self, name) else "normal",
                                  size_hint_x=None, width=62)

            def select(_, value=value):
                setattr(self, name, value)

            widget.bind(on_press=select)
            widgets.append(widget)
        return widgets

    def build_spindle(self, root):
        link, spindle = self.link, self.link.machine.spindle
        self.rpm_entry = number_input(f"{spindle.setting:g}", self.set_rpm, 90)
        self.direction = button("", lambda: self.toggle("reverse"), 110)
        self.gearing = button("", lambda: self.toggle("backgear"), 170)
        self.start = button("Start", lambda: self.switch(True), 100)
        self.stop_button = button("Stop", lambda: self.switch(False), 100)
        self.start.disabled = self.stop_button.disabled = link.follow
        self.spindle_text = label(font_size=20)
        self.spindle_detail = label(font_size=14)
        root.add_widget(row(label(f"S  [size=13]input {spindle.index}[/size]", 90,
                                  markup=True, font_size=24),
                            self.spindle_text, height=34))
        root.add_widget(row(label("", 90), self.spindle_detail, height=26))
        root.add_widget(row(
            label("set RPM", 90), self.rpm_entry, button("Set", self.set_rpm, 46),
            button("−100", lambda: self.nudge_rpm(-100), 60),
            button("+100", lambda: self.nudge_rpm(100), 60),
            self.direction, self.gearing, self.start, self.stop_button))

    def build_servo(self, root):
        self.servo_state = label(font_size=18)
        self.servo_steps = label(font_size=16)
        self.servo_motor = label(font_size=13, color=(0.6, 0.6, 0.6, 1))
        root.add_widget(row(label("Servo", 90, font_size=20), self.servo_state, height=28))
        root.add_widget(row(label("", 90), self.servo_steps, height=24))
        root.add_widget(row(label("", 90), self.servo_motor, height=20))

    def refresh_servo(self):
        link = self.link
        s = link.fw.servo()
        sync = ",".join(str(i) for i in range(4) if s["sync"] >> i & 1) or "none"
        self.servo_state.text = (
            f"mode {s['mode']} ({MODES.get(s['mode'], '?')})   "
            f"ENA {'ENABLED' if s['enabled'] else 'disabled'}   DIR {s['direction']:+d}   "
            f"{s['speed']:+.0f} steps/s   sync inputs: {sync}")
        self.servo_steps.text = (
            f"requested {s['requested']}   emitted {s['emitted']}   backlog {s['backlog']}"
            f"   index to go {s['to_go']}")
        self.servo_motor.text = (
            f"motor position {s['motor']} steps = STEP pulses counted, not a measured axis "
            f"(no load, inertia or feedback).   Slipped {1000 * link.slipped:.0f} ms")

    # ── actions ─────────────────────────────────────────────────────
    def set_rpm(self):
        spindle = self.link.machine.spindle
        try:
            value = float(self.rpm_entry.text.strip())
            if not (math.isfinite(value) and 0 <= value <= 6000):
                raise ValueError
            self.link.tick()
            spindle.setting = value
            self.message = ""
        except ValueError:
            self.message = "Enter a spindle setting from 0 to 6000 RPM"
        self.refresh()

    def nudge_rpm(self, delta):
        spindle = self.link.machine.spindle
        self.link.tick()
        spindle.setting = max(0, min(6000, spindle.setting + delta))
        self.rpm_entry.text = f"{spindle.setting:g}"
        self.refresh()

    def toggle(self, name):
        spindle = self.link.machine.spindle
        self.link.tick()
        setattr(spindle, name, not getattr(spindle, name))
        self.refresh()

    def switch(self, running):
        self.link.switch_spindle(running)
        self.refresh()

    def toggle_plug(self):
        self.link.unplug() if self.link.online else self.link.replug()
        self.refresh()

    def reset_board(self):
        """Two presses within three seconds; one stray click must not wipe the board."""
        if time.monotonic() - self.reset_armed < 3:
            self.reset_armed = 0.0
            self.cancel_holds()
            self.link.reset_board()
        else:
            self.reset_armed = time.monotonic()
        self.refresh()

    def cancel_holds(self, *_):
        self.blocked.update(self.keys)
        self.keys.clear()
        for axis_row in self.axis_rows:
            axis_row.cancel()

    def key_down(self, _window, key, _scancode, _codepoint, modifiers):
        names = jog_keys(*KEYS[self.link.machine.preset])
        if key not in names or any(entry.focus for entry in self.entries):
            return False
        if {"ctrl", "alt", "meta"} & set(modifiers):
            return False
        if key in self.keys or key in self.blocked:
            return True     # key repeat from the OS
        name, sign = names[key]
        axis_row = next(r for r in self.axis_rows if r.axis.name == name)
        if "shift" in modifiers:
            self.keys[key] = (axis_row, 0)
            axis_row.step(sign)
        else:
            self.keys[key] = (axis_row, sign)
            axis_row.drive()
        return True

    def key_up(self, _window, key, *_):
        self.blocked.discard(key)
        held = self.keys.pop(key, None)
        if held:
            held[0].drive()

    def focus_changed(self, _, focused):
        if not focused:
            self.cancel_holds()

    # ── lifecycle and display ───────────────────────────────────────
    def on_start(self):
        Window.bind(focus=self.focus_changed, on_minimize=self.cancel_holds,
                    on_hide=self.cancel_holds, on_key_down=self.key_down,
                    on_key_up=self.key_up)
        self.link.restart_clock()
        self.timer = Clock.schedule_interval(lambda _: self.refresh(), 1 / 20)
        self.refresh()
        self.ready.set()

    def on_stop(self):
        self.cancel_holds()
        self.timer.cancel()
        Window.unbind(focus=self.focus_changed, on_minimize=self.cancel_holds,
                      on_hide=self.cancel_holds, on_key_down=self.key_down,
                      on_key_up=self.key_up)

    def refresh(self):
        link = self.link
        link.tick()
        if not link.online:
            state = "UNPLUGGED (board keeps its state)"
        elif not link.connected:
            state = "waiting for the DRO"
        else:
            state = "DRO connected"
            if link.last_poll is not None and time.monotonic() - link.last_poll < 1:
                state += ", polling"
        if link.updating:
            state = "BOARD IN BOOTLOADER, reset it"
        # Polls arrive 50 times a second; a number changing that fast cannot be read.
        now = time.monotonic()
        if now - self.polls_time >= POLL_COUNT_PERIOD:
            self.polls_shown, self.polls_time = link.polls, now
        self.link_text.text = f"Link: {state}    polls {self.polls_shown}  writes {link.writes}"
        self.plug.text = "Unplug" if link.online else "Reconnect"
        armed = time.monotonic() - self.reset_armed < 3
        self.reset.text = "Press again to reset" if armed else "Reset board"
        for axis_row in self.axis_rows:
            axis_row.refresh()
        if link.machine.spindle:
            self.refresh_spindle()
        self.refresh_servo()
        self.message_text.text = self.message
        self.history.text = "\n".join(list(link.log)[:HISTORY])

    def refresh_spindle(self):
        link, spindle = self.link, self.link.machine.spindle
        requested = spindle.setting / spindle.reduction if spindle.backgear else spindle.setting
        if spindle.reverse:
            requested = -requested
        run = "on" if spindle.running else "off"
        self.spindle_text.text = (f"requested {requested:+.0f} RPM   actual {spindle.rpm:+.0f} RPM"
                                  f"   {spindle.state.upper()}  ({'firmware' if link.follow else 'switch'} {run})")
        if not link.fw.has_spindle:
            source = "firmware has no spindle request; local switch"
        else:
            request = "ON" if link.fw.lib.sim_spindle() == 1 else "off"
            source = f"firmware request {request} (mock output), " + (
                "FOLLOWED" if link.follow else "ignored: local switch")
        self.spindle_detail.text = (f"turns {spindle.turns:+.2f}   raw {link.raw(spindle)}"
                                    f"   {source}")
        self.direction.text = "Reverse" if spindle.reverse else "Forward"
        self.gearing.text = (f"Backgear {spindle.reduction:g}:1" if spindle.backgear
                             else "Direct drive")

    async def shot(self, path):
        """Save the panel as a PNG (used by the `shot` script command)."""
        await self.ready.wait()
        self.refresh()
        await asyncio.sleep(0.3)    # let labels lay out
        self.root.export_to_png(str(path))
        if not os.path.isfile(path):
            raise OSError(f"Could not write {path}")
