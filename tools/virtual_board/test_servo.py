"""Servo output from the firmware's own ISR and tasks. Time is stepped, not slept.

  python3 -m unittest tools.virtual_board.test_servo
"""
import os
from pathlib import Path
import time
import unittest

from .link import Firmware, Link, MAX_CATCHUP
from .machine import Machine

# DRO_FIRMWARE runs the same checks against another tree.
ROOT = Path(os.environ.get("DRO_FIRMWARE") or Path(__file__).resolve().parents[2])


class Servo(unittest.TestCase):
    source = ROOT

    @classmethod
    def setUpClass(cls):
        cls.fw = Firmware(cls.source)

    def setUp(self):
        self.fw.reset()
        self.link = Link(Machine("mill", rpm=60, ramp=1e6), self.fw)

    def command(self, text):
        reply = self.fw.feed(text.encode() + b"\r").decode()
        self.assertNotIn("error=", reply, text)
        return dict(line.split("=", 1) for line in reply.splitlines() if line)

    def run_for(self, seconds):
        for _ in range(round(seconds / 0.01)):
            self.link.advance(0.01)
            state = self.fw.servo()
            # Every step the firmware counts must be a pulse on the pins.
            self.assertEqual(state["emitted"], state["motor"])
        return state

    def sync_x(self, num, den):
        for text in (f"set scales.num 0 {num}", f"set scales.den 0 {den}", "set scales.sync 0 1"):
            self.command(text)

    def test_startup_is_disabled_and_still(self):
        self.link.machine.spindle.running = True
        self.link.machine.axes[0].move_to(1)
        state = self.run_for(0.5)
        self.assertEqual((state["mode"], state["enabled"], state["motor"], state["requested"]),
                         (0, 0, 0, 0))
        # Speed comes from the firmware's speed task, not from Python.
        self.assertEqual(self.command("sta")["scales.speed"], "0,0,0,3600")

    def test_sync_follows_an_encoder(self):
        self.sync_x(1, 4)
        axis = self.link.machine.axes[0]
        axis.rate = 1                       # 1000 counts/s -> 250 steps/s
        state = self.run_for(2)
        self.assertEqual((state["mode"], state["enabled"], state["direction"]), (1, 1, 1))
        self.assertAlmostEqual(state["requested"], 500, delta=2)
        self.assertLess(abs(state["backlog"]), 5)
        self.assertAlmostEqual(state["speed"], 250, delta=20)
        axis.rate = -1
        state = self.run_for(1)
        self.assertEqual(state["direction"], -1)
        axis.rate = 0
        state = self.run_for(0.5)
        self.assertEqual((state["backlog"], state["speed"]), (0, 0))
        self.assertAlmostEqual(state["motor"], 250, delta=2)

    def test_a_typed_position_is_exact_under_sync(self):
        self.sync_x(1, 4)
        self.run_for(0.3)
        self.link.machine.axes[0].move_to(2)      # 2000 counts at once
        state = self.run_for(2)
        self.assertEqual((state["requested"], state["emitted"]), (500, 500))

    def test_requested_runs_ahead_of_emitted_at_the_speed_limit(self):
        self.sync_x(1, 1)
        self.run_for(0.2)
        self.link.machine.axes[0].move_to(1)      # 1000 steps wanted, 720 steps/s allowed
        state = self.run_for(0.5)
        self.assertEqual(state["requested"], 1000)
        self.assertAlmostEqual(state["backlog"], 640, delta=15)
        self.assertEqual(self.run_for(1)["backlog"], 0)

    def test_jog_ramps_up_and_stops(self):
        self.command("set servo.acc 1000")
        self.command("set servo.jog 300")
        self.command("set servo.mode 2")
        state = self.run_for(1)
        self.assertEqual((state["mode"], state["enabled"]), (2, 1))
        self.assertAlmostEqual(state["emitted"], 255, delta=10)     # 0.3 s ramp
        self.assertAlmostEqual(state["speed"], 300, delta=20)
        self.command("set servo.jog 0")
        stopped = self.run_for(1)
        self.assertEqual(stopped["speed"], 0)
        self.assertEqual(self.run_for(0.5)["motor"], stopped["motor"])

    def test_indexing_move_arrives(self):
        self.command("set servo.mode 1")
        self.command("set servo.tgt -100")
        state = self.run_for(4)
        self.assertEqual((state["to_go"], state["motor"], state["direction"]), (0, -100, -1))
        self.assertEqual(self.command("sta")["servo.pos"], str(2**32 - 100))

    def test_ena_disable_stops_pulses(self):
        self.command("set servo.jog 300")
        self.command("set servo.mode 2")
        self.run_for(1)
        self.command("set servo.mode 0")
        state = self.run_for(0.2)
        self.assertEqual(state["enabled"], 0)
        self.assertEqual(self.run_for(0.5)["motor"], state["motor"])

    def test_board_reset_clears_the_servo(self):
        self.sync_x(1, 1)
        self.link.machine.axes[0].rate = 1
        self.run_for(0.5)
        self.link.reset_board()
        state = self.run_for(0.5)
        self.assertEqual((state["mode"], state["requested"], state["motor"], state["enabled"]),
                         (0, 0, 0, 0))
        self.assertAlmostEqual(self.link.raw(self.link.machine.axes[0]), 500, delta=12)

    def test_row_stage_engage_cancel(self):
        if b"error=unknown command" in self.fw.feed(b"row\r"):
            self.skipTest("firmware has no row command")
        self.link.machine.axes[0].rate = 1              # 1000 counts/s
        stage = "row stage 1/4 off off off"
        staged = self.command(stage)["row.staged"]
        state = self.run_for(0.5)
        self.assertEqual((state["mode"], state["requested"]), (0, 0))   # staging is inert
        self.assertEqual(self.command(f"row engage {staged}")["row.active"], staged)
        state = self.run_for(1)
        self.assertEqual((state["mode"], state["enabled"]), (1, 1))
        self.assertAlmostEqual(state["emitted"], 250, delta=3)
        self.assertLess(state["backlog"], 5)
        self.assertEqual(self.command("row cancel")["row.active"], "0")
        cancelled = self.run_for(0.5)
        self.assertEqual((cancelled["sync"], cancelled["backlog"]), (0, 0))
        self.assertEqual(self.run_for(0.5)["motor"], cancelled["motor"])
        # Mode 0 from any host also cancels the row and stops the pulses.
        self.command(f"row engage {self.command(stage)['row.staged']}")
        self.run_for(0.5)
        self.command("set servo.mode 0")
        stopped = self.run_for(0.3)
        self.assertEqual((stopped["mode"], stopped["enabled"], stopped["sync"]), (0, 0, 0))
        self.assertEqual(self.run_for(0.5)["motor"], stopped["motor"])

    def test_a_stall_is_slipped_and_counted(self):
        self.link.last = time.monotonic() - 2
        self.link.tick()
        self.assertAlmostEqual(self.link.simulated, MAX_CATCHUP, delta=0.001)
        self.assertAlmostEqual(self.link.slipped, 2 - MAX_CATCHUP, delta=0.05)

    def test_real_time_pacing(self):
        start = self.link.last = time.monotonic()
        while time.monotonic() - start < 0.5:
            time.sleep(0.01)
            self.link.tick()
        self.assertAlmostEqual(self.link.simulated, self.link.last - start, delta=0.001)
        self.assertEqual(self.link.slipped, 0)


if __name__ == "__main__":
    unittest.main()
