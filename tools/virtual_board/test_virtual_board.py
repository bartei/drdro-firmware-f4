"""Headless tests: model, scenarios and the real firmware protocol over TCP.

  python3 -m unittest tools.virtual_board.test_virtual_board
"""
import asyncio
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest import mock

from .launch import prepare_pi
from .link import Firmware, Link
from .machine import Machine, Spindle, wrap32
from .scenario import scenario

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OLD_FIRMWARE = "3ee806d"  # upstream: no spindle request, no live sync


class SpindleModel(unittest.TestCase):
    def test_ramp_integrates_independently_of_tick_size(self):
        whole, split = Spindle(running=True), Spindle(running=True)
        whole.advance(3)                   # 2 s ramp to 1200 RPM, 1 s at speed
        for _ in range(300):
            split.advance(0.01)
        self.assertEqual(whole.rpm, 1200)
        self.assertAlmostEqual(whole.turns, 20 + 20)
        self.assertAlmostEqual(split.turns, whole.turns)
        self.assertEqual(whole.counts, 144000)
        self.assertEqual(whole.speed, 72000)

    def test_stop_ramps_down(self):
        spindle = Spindle(running=True, rpm=1200)
        spindle.running = False
        spindle.advance(1)
        self.assertEqual((spindle.rpm, spindle.state), (600, "ramping down"))
        spindle.advance(5)
        self.assertEqual((spindle.rpm, spindle.state), (0, "stopped"))
        self.assertAlmostEqual(spindle.turns, 20)

    def test_reversal_passes_through_zero(self):
        spindle = Spindle(running=True, rpm=1200)
        spindle.reverse = True
        self.assertEqual(spindle.state, "reversing")
        spindle.advance(2)
        self.assertEqual(spindle.rpm, 0)
        self.assertAlmostEqual(spindle.turns, 20)     # still net forward
        self.assertEqual(spindle.state, "ramping up")
        spindle.advance(2)
        self.assertEqual(spindle.rpm, -1200)
        self.assertAlmostEqual(spindle.turns, 0)

    def test_gear_change(self):
        spindle = Spindle(running=True, rpm=1200)
        spindle.backgear = True
        self.assertEqual(spindle.target, 200)
        spindle.advance(1)
        self.assertEqual(spindle.rpm, 600)
        spindle.advance(2)
        self.assertEqual((spindle.rpm, spindle.state), (200, "at speed"))
        spindle.backgear = False
        self.assertEqual(spindle.state, "ramping up")

    def test_presets(self):
        names = lambda machine: [(c.name, c.index) for c in machine.channels]
        self.assertEqual(names(Machine("mill")), [("X", 0), ("Y", 1), ("Z", 2), ("S", 3)])
        self.assertEqual(names(Machine("lathe")), [("X", 0), ("Z", 1), ("T", 2), ("S", 3)])
        self.assertEqual(names(Machine("lathe", spindle=False)), [("X", 0), ("Z", 1), ("T", 2)])

    def test_held_axis_stops_at_the_limit(self):
        axis = Machine("mill").axes[0]
        axis.rate = 25
        axis.move_to(999_999)
        axis.advance(100)
        self.assertEqual(axis.position, 1_000_000)
        for bad in (float("nan"), float("inf"), 1_000_001):
            self.assertRaises(ValueError, axis.move_to, bad)


class Client:
    def __init__(self, reader, writer):
        self.reader, self.writer = reader, writer

    async def command(self, text):
        self.writer.write(text.encode() + b"\r")
        reply = await asyncio.wait_for(self.reader.readuntil(b"\n\n"), 2)
        return dict(line.split("=", 1) for line in reply.decode().splitlines() if line)


class Board(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        cls.firmware = Firmware(ROOT)

    def setUp(self):
        self.firmware.reset()

    async def serve(self, preset="mill", follow=False, firmware=None, **kwargs):
        link = Link(Machine(preset, **kwargs), firmware or self.firmware, follow=follow)
        server = await asyncio.start_server(link.serve_pi, "127.0.0.1", 0)
        self.addAsyncCleanup(self.close, server, link)
        self.port = server.sockets[0].getsockname()[1]
        return link

    async def close(self, server, link):
        link.drop()
        server.close()
        await server.wait_closed()

    async def connect(self):
        reader, writer = await asyncio.open_connection("127.0.0.1", self.port)
        self.addCleanup(writer.close)
        return Client(reader, writer)

    async def assert_refused(self):
        client = await self.connect()
        self.assertEqual(await asyncio.wait_for(client.reader.read(), 2), b"")

    async def test_reconnect_preserves_board_state(self):
        link = await self.serve("lathe")
        link.machine.axes[1].move_to(-2.5)
        client = await self.connect()
        self.assertEqual((await client.command("sta"))["scales.pos"], "0,-2500,0,0")
        await client.command("set scales.sync 1 1")
        link.drop()
        self.assertEqual(await asyncio.wait_for(client.reader.read(), 2), b"")
        client = await self.connect()
        status = await client.command("sta")
        self.assertEqual((status["scales.pos"], status["scales.sync"]), ("0,-2500,0,0", "0,1,0,0"))
        self.assertEqual(link.writes, 1)

    async def test_unplug_refuses_until_replugged(self):
        link = await self.serve()
        client = await self.connect()
        await client.command("sta")
        link.unplug()
        self.assertEqual(await asyncio.wait_for(client.reader.read(), 2), b"")
        await self.assert_refused()
        link.machine.axes[0].move_to(1)       # the handwheel still turns
        link.replug()
        client = await self.connect()
        self.assertEqual((await client.command("sta"))["scales.pos"], "1000,0,0,0")

    async def test_position_write_moves_the_origin_not_the_handwheel(self):
        link = await self.serve()
        axis = link.machine.axes[0]
        axis.move_to(5)
        client = await self.connect()
        await client.command("set scales.pos 0 -100")
        self.assertEqual(link.raw(axis), -100)
        axis.move_to(6)
        link.tick()
        self.assertEqual((axis.position, link.raw(axis)), (6, 900))

    async def test_counts_wrap_like_int32(self):
        link = await self.serve()
        spindle = link.machine.spindle
        client = await self.connect()
        spindle.turns = (2**31 - 10) / spindle.per_turn
        link.tick()
        self.assertEqual((await client.command("sta"))["scales.pos"], f"0,0,0,{2**31 - 10}")
        spindle.turns = (2**31 + 10) / spindle.per_turn
        link.tick()
        self.assertEqual((await client.command("sta"))["scales.pos"], f"0,0,0,{-2**31 + 10}")
        # The offset from a board-side write survives the wrap too.
        await client.command("set scales.pos 3 0")
        spindle.turns += 100 / spindle.per_turn
        link.tick()
        self.assertEqual(link.raw(spindle), 100)
        self.assertEqual(wrap32(2**32 + 5), 5)

    async def test_reset_board(self):
        link = await self.serve()
        axis = link.machine.axes[0]
        axis.move_to(3)
        client = await self.connect()
        await client.command("set servo.max 333")
        await client.command("save")
        link.reset_board()
        self.assertEqual(await asyncio.wait_for(client.reader.read(), 2), b"")
        client = await self.connect()
        self.assertEqual((await client.command("get servo.max"))["servo.max"], "720")
        self.assertEqual((await client.command("sta"))["scales.pos"], "0,0,0,0")
        axis.move_to(3.5)
        link.tick()
        self.assertEqual((await client.command("sta"))["scales.pos"], "500,0,0,0")

    async def test_bootloader_is_flagged_until_reset(self):
        link = await self.serve()
        client = await self.connect()
        self.assertEqual((await client.command("update"))["update"], "ready")
        self.assertTrue(link.updating)
        link.reset_board()
        self.assertFalse(link.updating)
        client = await self.connect()
        self.assertIn("scales.pos", await client.command("sta"))

    async def test_follow_runs_only_on_firmware_request(self):
        link = await self.serve(follow=True)
        spindle = link.machine.spindle
        client = await self.connect()

        def running():
            link.tick()
            return spindle.running

        link.switch_spindle(True)
        self.assertFalse(running())
        await client.command("spindle start")
        self.assertTrue(running())
        await client.command("spindle stop")
        self.assertFalse(running())
        await client.command("spindle release")
        self.assertFalse(running())
        await client.command("spindle start")
        self.assertTrue(running())

    async def test_local_switch_ignores_firmware_request(self):
        link = await self.serve()
        client = await self.connect()
        await client.command("spindle start")
        link.tick()
        self.assertFalse(link.machine.spindle.running)

    async def test_history_folds_repeats(self):
        link = await self.serve()
        client = await self.connect()
        for text in ("version", "spindle", "spindle", "spindle"):
            await client.command(text)
        self.assertRegex(link.log[0], r"spindle  \(x3\)$")
        self.assertRegex(link.log[1], r"version$")

    async def test_no_spindle(self):
        link = await self.serve(spindle=False)
        link.switch_spindle(True)
        client = await self.connect()
        self.assertEqual((await client.command("sta"))["scales.pos"], "0,0,0,0")
        self.assertRaises(ValueError, Link, Machine("mill", spindle=False), self.firmware, False, True)

    async def test_old_firmware(self):
        with TemporaryDirectory() as tmp:
            archive = subprocess.run(["git", "-C", str(ROOT), "archive", OLD_FIRMWARE, "app", "shared"],
                                     capture_output=True)
            if archive.returncode:
                self.skipTest(f"{OLD_FIRMWARE} is not in this repository")
            subprocess.run(["tar", "-x", "-C", tmp], input=archive.stdout, check=True)
            old = Firmware(Path(tmp))
        self.assertFalse(old.has_spindle)
        with self.assertRaisesRegex(ValueError, "spindle requests"):
            Link(Machine("mill"), old, follow=True)
        link = await self.serve("lathe", firmware=old)
        link.machine.axes[0].move_to(1)
        link.switch_spindle(True)             # the local switch still works
        client = await self.connect()
        status = await client.command("sta")
        self.assertEqual(status["scales.pos"].split(",")[0], "-1000")   # lathe X is reversed
        self.assertNotIn("scales.sync", status)
        self.assertEqual((await client.command("spindle"))["error"], "unknown command")


class Scenarios(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        cls.firmware = Firmware(ROOT)

    async def play(self, text, preset="mill", follow=False, shot=None, **kwargs):
        self.firmware.reset()
        self.link = Link(Machine(preset, **kwargs), self.firmware, follow=follow)
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / "s.txt"
            path.write_text(text)
            await scenario(self.link, path, shot)

    async def test_commands(self):
        shots = []

        async def shot(path):
            shots.append(path)

        await self.play("X 1.5\nz -2 # comment\nrpm 900\nstart\nbackgear\nreverse\nunplug\n"
                        "shot Out.png\nquit\n", shot=shot)
        machine = self.link.machine
        self.assertEqual([a.position for a in machine.axes], [1.5, 0, -2])
        self.assertEqual(machine.spindle.target, -150)
        self.assertFalse(self.link.online)
        self.assertEqual(shots, ["Out.png"])
        await self.play("start\nstop\ndirect\nforward\nunplug\nreplug\ndrop\nreset\nquit\n")
        self.assertTrue(self.link.online)

    async def test_demo_runs_on_both_presets(self):
        lines = [line for line in (HERE / "demo.txt").read_text().splitlines()
                 if not line.startswith("wait")]
        for preset in ("mill", "lathe"):
            await self.play("\n".join(lines + ["quit"]), preset)
            self.assertEqual(self.link.machine.axes[0].position, 0)

    async def test_tailstock(self):
        await self.play("t 40\nquit\n", "lathe")
        self.link.tick()
        self.assertEqual(self.link.raw(self.link.machine.axes[2]), 40000)
        with self.assertRaisesRegex(ValueError, "line 1 is invalid"):
            await self.play("t 1\nquit\n")

    async def test_bad_lines_name_the_line(self):
        for text, kwargs in [("y 1", {"preset": "lathe"}), ("start", {"follow": True}),
                             ("start", {"spindle": False}), ("rpm 7000", {}), ("x nan", {}),
                             ("wait -1", {}), ("shot a.png", {}), ("x 1 2", {})]:
            with self.subTest(text), self.assertRaisesRegex(ValueError, "line 1 is invalid"):
                await self.play(text + "\nquit\n", **kwargs)


class Launch(unittest.TestCase):
    def test_pi_profile(self):
        with TemporaryDirectory() as tmp:
            source = Path(tmp) / "source"
            (source / "dro").mkdir(parents=True)
            (source / "dro" / "main.py").write_text("")
            for preset, names in (("mill", "XYZS"), ("lathe", "XZTS")):
                folder = Path(tmp) / preset
                folder.mkdir()
                machine = Machine(preset)
                prepare_pi(machine, source, folder, 4321)
                settings = folder / ".config" / "drdro-software"
                load = lambda name: json.loads((settings / f"{name}.yaml").read_text())
                axes = sorted(load(p.stem)["axis_name"] for p in settings.glob("Axis-*.yaml"))
                self.assertEqual(axes, sorted(names))
                self.assertEqual(load("CoordBar-0")["ratioDen"], 1000)
                self.assertEqual(load("CoordBar-3")["encoder_ppr"], 3600)
                els = load("Els-0")
                self.assertEqual([els[f"{role}_axis_index"] for role in ("spindle", "z", "x")],
                                 [names.index("S"), names.index("Z"), 0])
                self.assertIn("tcp_port=4321", (folder / "config.ini").read_text())

    def test_pi_profile_dxf_samples(self):
        with TemporaryDirectory() as tmp:
            source = Path(tmp) / "source"
            (source / "dro").mkdir(parents=True)
            (source / "dro" / "main.py").write_text("")
            without = Path(tmp) / "without"
            without.mkdir()
            prepare_pi(Machine("mill"), source, without, 4321)
            self.assertFalse((without / "dxf-samples").exists())
            fixtures = source / "tests" / "fixtures" / "dxf"
            fixtures.mkdir(parents=True)
            (fixtures / "part.dxf").write_text("0\nEOF\n")
            (fixtures / "part.LICENSE").write_text("")
            for blank in (False, True):
                folder = Path(tmp) / f"with{blank}"
                folder.mkdir()
                prepare_pi(Machine("mill"), source, folder, 4321, blank)
                self.assertEqual([p.name for p in (folder / "dxf-samples").iterdir()], ["part.dxf"])

    def cli(self, script, *extra):
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / "s.txt"
            path.write_text(script)
            return subprocess.run(
                [sys.executable, "-m", "tools.virtual_board", "mill", "--port", "0",
                 "--script", str(path), *extra], cwd=ROOT, capture_output=True, text=True, timeout=60)

    def test_headless_command(self):
        self.assertEqual(self.cli("x 1\nquit\n").returncode, 0)
        bad = self.cli("bogus\n")
        self.assertEqual(bad.returncode, 1)
        self.assertIn("line 1 is invalid", bad.stderr)

    def test_sigterm_leaves_cleanly(self):
        process = subprocess.Popen([sys.executable, "-u", "-m", "tools.virtual_board", "lathe",
                                    "--port", "0"], cwd=ROOT, stdout=subprocess.PIPE, text=True)
        self.addCleanup(process.stdout.close)
        self.addCleanup(process.kill)
        self.assertIn("listening", process.stdout.readline())
        process.send_signal(signal.SIGTERM)
        self.assertEqual(process.wait(10), 0)


if __name__ == "__main__":
    unittest.main()
