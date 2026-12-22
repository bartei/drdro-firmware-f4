"""Drive the Kivy panel with synthetic touches. Needs Kivy and a display.

  xvfb-run -a /path/to/pi-venv/bin/python -m unittest tools.virtual_board.test_panel
"""
import asyncio
import importlib.util
import os
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from .link import Firmware, Link
from .machine import Machine
from .panel import create_panel

ROOT = Path(__file__).resolve().parents[2]
AVAILABLE = bool(os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")) \
    and importlib.util.find_spec("kivy") is not None


@unittest.skipUnless(AVAILABLE, "needs Kivy and a display (use xvfb-run)")
class Panel(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        cls.firmware = Firmware(ROOT)
        cls.temp = TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)

    async def open(self, preset="mill", **kwargs):
        self.firmware.reset()
        follow = kwargs.pop("follow", False)
        self.link = Link(Machine(preset, **kwargs), self.firmware, follow=follow)
        self.app = create_panel(self.link, Path(self.temp.name) / "kivy")
        window = asyncio.create_task(self.app.async_run(async_lib="asyncio"))
        self.window = window
        self.addAsyncCleanup(self.close, window)
        await asyncio.wait_for(self.app.ready.wait(), 20)
        await asyncio.sleep(0.3)

    async def close_now(self):
        await self.close(self.window)

    async def close(self, window):
        if window.done():
            return
        self.app.stop()
        await asyncio.wait_for(window, 5)

    async def touch(self, widget):
        from kivy.tests.common import UnitTestTouch
        touch = UnitTestTouch(*widget.to_window(*widget.center))
        touch.touch_down()
        return touch

    async def tap(self, widget):
        touch = await self.touch(widget)
        touch.touch_up()
        await asyncio.sleep(0.1)

    async def assert_still(self, axis):
        position = axis.position
        await asyncio.sleep(0.2)
        self.link.tick()
        self.assertEqual((axis.rate, axis.position), (0, position))

    async def test_absolute_entry_and_steps(self):
        await self.open()
        x = self.app.axis_rows[0]
        x.entry.text = "-12.345"
        await self.tap(next(w for w in x.widget.children if getattr(w, "text", "") == "Go"))
        self.assertEqual(x.axis.position, -12.345)
        self.assertEqual(x.counts.text, "mm    raw -12345")
        await self.tap(x.plus)
        self.assertAlmostEqual(x.axis.position, -12.245)
        self.app.step = 10
        await self.tap(x.minus)
        self.assertAlmostEqual(x.axis.position, -22.245)
        x.entry.text = "ten"
        x.go()
        self.assertAlmostEqual(x.axis.position, -22.245)
        self.assertIn("signed position", self.app.message)

    async def test_hold_moves_until_release(self):
        await self.open()
        self.app.speed = 5
        x = self.app.axis_rows[0]
        for button, sign in ((x.forward, 1), (x.back, -1)):
            start = x.axis.position
            touch = await self.touch(button)
            await asyncio.sleep(0.4)
            self.assertEqual(x.axis.rate, sign * 5)
            touch.touch_up()
            await self.assert_still(x.axis)
            self.assertGreater(sign * (x.axis.position - start), 1)

    async def test_release_outside_the_button_stops(self):
        await self.open()
        x = self.app.axis_rows[0]
        touch = await self.touch(x.forward)
        await asyncio.sleep(0.2)
        touch.touch_move(5, 5)
        touch.touch_up()
        await self.assert_still(x.axis)

    async def test_focus_loss_and_minimize_cancel(self):
        await self.open()
        from kivy.core.window import Window
        x = self.app.axis_rows[0]
        for lose in (lambda: setattr(Window, "_focus", False), lambda: Window.dispatch("on_minimize")):
            touch = await self.touch(x.forward)
            await asyncio.sleep(0.2)
            self.assertEqual(x.axis.rate, 1)
            lose()
            await self.assert_still(x.axis)
            Window._focus = True
            await self.assert_still(x.axis)   # focus returning does not resume
            touch.touch_up()

    def key(self, event, name, *modifiers):
        from kivy.core.window import Keyboard, Window
        code = Keyboard.keycodes[name]
        if event == "down":
            Window.dispatch("on_key_down", code, 0, None, list(modifiers))
        else:
            Window.dispatch("on_key_up", code, 0)

    async def test_key_mapping(self):
        expected = {"mill": ("X", "Y", "Z"), "lathe": ("Z", "X", "T")}
        for preset, (across, updown, paged) in expected.items():
            await self.open(preset)
            rows = {r.axis.name: r for r in self.app.axis_rows}
            for name, axis, sign in (("right", across, 1), ("left", across, -1),
                                     ("up", updown, 1), ("down", updown, -1),
                                     ("pageup", paged, 1), ("pagedown", paged, -1)):
                with self.subTest(preset=preset, key=name):
                    self.key("down", name)
                    self.assertEqual({n: r.axis.rate for n, r in rows.items() if r.axis.rate},
                                     {axis: sign * self.app.speed})
                    self.key("up", name)
                    self.assertFalse(any(r.axis.rate for r in rows.values()))
            await self.close_now()

    async def test_key_hold_repeat_and_independent_release(self):
        await self.open()
        x, y, _ = self.app.axis_rows
        self.app.speed = 5
        self.key("down", "right")
        self.key("down", "up")
        for _ in range(20):                      # OS key repeat
            self.key("down", "right")
        await asyncio.sleep(0.4)
        self.assertEqual((x.axis.rate, y.axis.rate), (5, 5))
        self.key("up", "right")                  # one release ends it, whatever the repeats
        self.assertEqual((x.axis.rate, y.axis.rate), (0, 5))
        await self.assert_still(x.axis)
        self.assertTrue(1 < x.axis.position < 4, x.axis.position)
        self.key("up", "up")
        await self.assert_still(y.axis)
        self.key("down", "right")
        self.key("down", "left")
        self.assertEqual(x.axis.rate, 0)         # opposite keys cancel
        self.key("up", "left")
        self.assertEqual(x.axis.rate, 5)
        self.key("up", "right")
        self.assertEqual(x.axis.rate, 0)

    async def test_shift_key_steps_once(self):
        await self.open()
        x = self.app.axis_rows[0]
        self.app.step = 0.01
        for _ in range(5):
            self.key("down", "left", "shift")
        await self.assert_still(x.axis)
        self.assertEqual(x.axis.position, -0.01)
        self.key("up", "left")

    async def test_keys_cancel_on_focus_loss(self):
        await self.open()
        from kivy.core.window import Window
        x = self.app.axis_rows[0]
        self.key("down", "right")
        Window._focus = False
        await self.assert_still(x.axis)
        Window._focus = True
        self.key("down", "right")                # repeat of the still-held key
        await self.assert_still(x.axis)
        self.key("up", "right")
        self.key("down", "right")
        self.assertEqual(x.axis.rate, 1)
        self.key("up", "right")

    async def test_keys_ignored_while_typing(self):
        await self.open()
        x = self.app.axis_rows[0]
        self.key("down", "right")
        x.entry.focus = True                     # starting to type stops motion
        await self.assert_still(x.axis)
        self.key("up", "right")
        for modifiers in ((), ("shift",)):
            self.key("down", "up", *modifiers)
            await self.assert_still(self.app.axis_rows[1].axis)
            self.key("up", "up")
        x.entry.focus = False
        self.key("down", "up", "ctrl")           # window manager shortcuts
        await self.assert_still(self.app.axis_rows[1].axis)

    async def test_spindle_controls(self):
        await self.open(ramp=1e6)
        spindle = self.link.machine.spindle
        await self.tap(self.app.start)
        self.assertTrue(spindle.running)
        await self.tap(self.app.direction)
        await self.tap(self.app.gearing)
        self.assertEqual(spindle.target, -200)
        self.assertIn("requested -200 RPM", self.app.spindle_text.text)
        self.app.rpm_entry.text = "900"
        self.app.set_rpm()
        self.assertEqual(spindle.target, -150)
        self.app.rpm_entry.text = "-1"
        self.app.set_rpm()
        self.assertEqual(spindle.setting, 900)
        await self.tap(self.app.stop_button)
        self.assertFalse(spindle.running)

    async def test_follow_mode_disables_the_local_switch(self):
        await self.open(follow=True)
        self.assertTrue(self.app.start.disabled and self.app.stop_button.disabled)
        await self.tap(self.app.start)
        self.assertFalse(self.link.machine.spindle.running)
        self.firmware.feed(b"spindle start\r")
        await asyncio.sleep(0.2)
        self.assertTrue(self.link.machine.spindle.running)
        self.assertIn("request ON (mock output), FOLLOWED", self.app.spindle_detail.text)

    async def test_link_buttons(self):
        await self.open()
        await self.tap(self.app.plug)
        self.assertFalse(self.link.online)
        self.assertIn("UNPLUGGED", self.app.link_text.text)
        await self.tap(self.app.plug)
        self.assertTrue(self.link.online)
        x = self.app.axis_rows[0]
        await self.tap(x.plus)
        await self.tap(self.app.reset)
        self.assertEqual(self.link.raw(x.axis), 100)      # armed only
        await self.tap(self.app.reset)
        self.assertEqual(self.link.raw(x.axis), 0)
        self.assertIn("Board reset", self.app.history.text)

    async def test_poll_count_updates_once_a_second(self):
        await self.open()
        self.app.polls_time = -float("inf")
        self.link.polls = 5
        self.app.refresh()
        self.assertIn("polls 5 ", self.app.link_text.text)
        self.link.polls, self.link.writes = 500, 2
        await asyncio.sleep(0.5)                      # many refreshes, same number
        self.assertIn("polls 5  writes 2", self.app.link_text.text)
        self.assertEqual(self.link.polls, 500)        # counting itself is not throttled
        await asyncio.sleep(0.8)
        self.assertIn("polls 500 ", self.app.link_text.text)

    async def test_servo_readout(self):
        await self.open()
        self.assertIn("mode 0 (off)", self.app.servo_state.text)
        self.firmware.feed(b"set servo.jog 200\r")
        self.firmware.feed(b"set servo.mode 2\r")
        await asyncio.sleep(0.8)
        self.assertIn("mode 2 (jog)   ENA ENABLED   DIR +1", self.app.servo_state.text)
        self.assertRegex(self.app.servo_steps.text, r"requested [1-9]\d*   emitted [1-9]")
        self.assertIn("counted, not a measured axis", self.app.servo_motor.text)

    async def test_lathe_without_spindle(self):
        await self.open("lathe", spindle=False)
        self.assertEqual([(r.axis.name, r.axis.index) for r in self.app.axis_rows],
                         [("X", 0), ("Z", 1), ("T", 2)])
        self.assertFalse(hasattr(self.app, "spindle_text"))


if __name__ == "__main__":
    unittest.main()
