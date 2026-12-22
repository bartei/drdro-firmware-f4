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
        self.addAsyncCleanup(self.close, window)
        await asyncio.wait_for(self.app.ready.wait(), 20)
        await asyncio.sleep(0.3)

    async def close(self, window):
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

    async def test_lathe_without_spindle(self):
        await self.open("lathe", spindle=False)
        self.assertEqual([(r.axis.name, r.axis.index) for r in self.app.axis_rows],
                         [("X", 0), ("Z", 1), ("T", 2)])
        self.assertFalse(hasattr(self.app, "spindle_text"))


if __name__ == "__main__":
    unittest.main()
