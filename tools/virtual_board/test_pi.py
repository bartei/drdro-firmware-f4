"""End to end: the real Pi GUI against the simulator. Needs Kivy and a display.

  DRO_PI=/path/to/pi-checkout xvfb-run -a /path/to/pi-venv/bin/python \
      -m unittest tools.virtual_board.test_pi

DRO_SHOTS=dir keeps the screenshots and the probe's readings.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PI = os.environ.get("DRO_PI")


def state(checkout):
    config = checkout / "config.ini"
    status = subprocess.run(["git", "-C", str(checkout), "status", "--porcelain"],
                            capture_output=True, text=True).stdout
    return status, config.read_bytes() if config.exists() else None


@unittest.skipUnless(PI, "set DRO_PI to a Pi checkout")
class PiGui(unittest.TestCase):
    def check(self, preset, names, *extra):
        pi = Path(PI).resolve()
        before = state(pi)
        with TemporaryDirectory() as tmp:
            home = Path(tmp) / "home"
            home.mkdir()
            out = Path(os.environ.get("DRO_SHOTS", tmp)).resolve() / preset
            out.mkdir(parents=True, exist_ok=True)
            # test_panel configures Kivy through the environment; do not pass that on.
            env = {key: value for key, value in os.environ.items()
                   if not key.startswith(("KIVY_", "KCFG_")) or key == "KIVY_AUDIO"}
            env.update(HOME=str(home), PROBE_OUT=str(out))
            script = Path(tmp) / "s.txt"
            tailstock = "t 40\n" if preset == "lathe" else ""
            script.write_text(tailstock + (HERE / "screenshots.txt").read_text()
                              .replace("panel.png", str(out / "panel.png")))
            result = subprocess.run(
                [sys.executable, "-m", "tools.virtual_board", preset, "--port", "0", "--panel",
                 "--pi", str(pi), "--pi-script", str(HERE / "pi_probe.py"),
                 "--script", str(script), *extra],
                cwd=ROOT, env=env, capture_output=True, text=True, timeout=90)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            port = result.stdout.split("listening on 127.0.0.1:")[1].split()[0]
            seen = json.loads((out / "pi.json").read_text())
            # Nothing written to HOME, neither by the panel nor by the DRO.
            self.assertFalse((home / ".config" / "drdro-software").exists())
            self.assertFalse((home / ".kivy").exists())
            self.assertTrue((out / "panel.png").is_file() and (out / "pi.png").is_file())
        self.assertEqual(state(pi), before)
        self.assertNotIn(str(pi), seen["dro"])
        self.assertEqual(Path(seen["config"]).parent, Path(seen["dro"]).parents[1])
        self.assertEqual(seen["home"], str(Path(seen["config"]).parent))
        self.assertTrue(seen["connected"])
        self.assertIn(f"127.0.0.1:{port}", seen["endpoint"])
        self.assertEqual([a["name"] for a in seen["axes"]], names)
        for axis in seen["axes"]:
            self.assertEqual(axis["spindle"], axis["name"] == "S", axis)
        return seen, {a["name"]: a for a in seen["axes"]}

    def check_spindle_preset(self, preset, names):
        seen, axes = self.check(preset, names)
        self.assertEqual(seen["els"], [names.index("S"), names.index("Z"), 0])
        self.assertAlmostEqual(axes["X"]["position"], 12.5)
        self.assertAlmostEqual(axes["Z"]["position"], -3.25)
        self.assertAlmostEqual(abs(axes["S"]["speed"]), 1200, delta=5)
        self.assertEqual(seen["ratios"][3][2:], [True, 3600])
        return axes

    def test_servo(self):
        """Sync, index, jog and ENA from the Pi, pulsed by the firmware's ISR."""
        with TemporaryDirectory() as tmp:
            home = Path(tmp) / "home"
            home.mkdir()
            out = Path(os.environ.get("DRO_SHOTS", tmp)).resolve() / "servo"
            out.mkdir(parents=True, exist_ok=True)
            env = {key: value for key, value in os.environ.items()
                   if not key.startswith(("KIVY_", "KCFG_")) or key == "KIVY_AUDIO"}
            env.update(HOME=str(home), PROBE_OUT=str(out))
            script = Path(tmp) / "s.txt"
            script.write_text(f"start\nwait 5\nshot {out / 'panel.png'}\n")
            result = subprocess.run(
                [sys.executable, "-m", "tools.virtual_board", "mill", "--port", "0", "--panel",
                 "--trace", "--rpm", "60", "--pi", str(Path(PI).resolve()),
                 "--pi-script", str(HERE / "pi_servo_probe.py"), "--script", str(script)],
                cwd=ROOT, env=env, capture_output=True, text=True, timeout=90)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            (out / "trace.log").write_text(result.stdout)
            seen = json.loads((out / "servo.json").read_text())
        start, sync, off = seen["start"], seen["sync"], seen["sync-off"]
        self.assertEqual((start["pos"], start["mode"]), (0, 0))
        # The firmware enables the drive for sync and the Pi adopts it.
        self.assertEqual((sync["mode"], sync["shown_mode"]), (1, 1))
        self.assertGreater(sync["pos"], 300)
        self.assertLess(sync["desired"] - sync["pos"], 20)
        self.assertEqual(off["pos"], off["desired"])
        move = seen["indexed"]["desired"] - off["desired"]
        self.assertEqual((move, seen["indexed"]["to_go"]), (81, 0))   # a quarter turn
        self.assertEqual(seen["indexed"]["pos"], seen["indexed"]["desired"])
        self.assertEqual(seen["jogging"]["mode"], 2)
        self.assertGreater(seen["jogging"]["pos"], seen["indexed"]["pos"] + 100)
        released = seen["jog-released"]
        self.assertEqual(released["pos"], released["desired"])
        self.assertEqual((seen["disabled"]["mode"], seen["disabled"]["shown_mode"]), (0, 0))
        self.assertEqual(seen["still"]["pos"], seen["disabled"]["pos"])
        self.assertEqual(seen["still"]["shown_position"], seen["still"]["pos"])
        summary = [line for line in result.stdout.splitlines() if line.startswith("servo mode")][-1]
        final = dict(word.split("=") for word in summary.split()[1:])
        self.assertEqual((final["ena"], final["mode"]), ("off", "off"))
        self.assertEqual(int(final["pulses"]), seen["still"]["pos"])   # counted on the pins

    def test_mill(self):
        self.check_spindle_preset("mill", ["X", "Y", "Z", "S"])

    def test_lathe(self):
        axes = self.check_spindle_preset("lathe", ["X", "Z", "T", "S"])
        self.assertAlmostEqual(axes["T"]["position"], 40)


if __name__ == "__main__":
    unittest.main()
