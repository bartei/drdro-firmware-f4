#!/usr/bin/env python3
"""Exercise the native adapter against a selected firmware source tree."""

import argparse
import ctypes
from pathlib import Path
import tempfile
import time
import unittest

from build import build


class NativeAdapterTests(unittest.TestCase):
    firmware: Path
    live_sync: bool
    spindle: bool
    follow: bool
    row: bool

    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="drdro-native-test-")
        cls.addClassCleanup(cls.temp.cleanup)
        library = Path(cls.temp.name) / "board.so"
        build(cls.firmware, library, "v1.2.3-test.1")
        cls.board = ctypes.CDLL(str(library))
        cls.board.sim_init.restype = None
        cls.board.sim_feed.argtypes = (
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t,
        )
        cls.board.sim_feed.restype = ctypes.c_int
        cls.board.sim_set_scale.argtypes = ctypes.c_int, ctypes.c_int32, ctypes.c_int32
        cls.board.sim_set_scale.restype = None
        cls.board.sim_position.argtypes = (ctypes.c_int,)
        cls.board.sim_position.restype = ctypes.c_int32
        cls.board.sim_spindle.restype = ctypes.c_int
        cls.board.sim_disconnect.restype = None

    def setUp(self):
        self.board.sim_init()

    def feed(self, data: bytes, capacity: int = 8192) -> bytes:
        output = ctypes.create_string_buffer(capacity)
        size = self.board.sim_feed(data, len(data), output, capacity)
        self.assertGreaterEqual(size, 0)
        return output.raw[:size]

    def response(self, data: bytes) -> dict[str, str]:
        output = self.feed(data)
        self.assertTrue(output.endswith(b"\n\n"), output)
        *body_lines, checksum = output[:-2].split(b"\n")
        crc = 0
        for line in body_lines:
            for byte in line + b"\n":
                crc ^= byte
        self.assertEqual(checksum, f"crc={crc:02X}".encode())
        return dict(line.decode().split("=", 1) for line in body_lines)

    def test_encoder_and_protocol_writes(self):
        for index in range(4):
            self.board.sim_set_scale(index, -3 * index, index * 400)
        reply = self.response(b"sta\r")
        self.assertEqual(reply["scales.pos"], "0,-3,-6,-9")
        self.assertEqual(reply["scales.speed"], "0,400,800,1200")
        self.assertEqual(self.response(b"set scales.pos 2 -100\r"), {})
        self.assertEqual(self.board.sim_position(2), -100)
        self.assertEqual(self.response(b"get scales.pos\r")["scales.pos"], "0,-3,-100,-9")
        self.assertEqual(self.response(b"set scales.speed 0 10\r")["error"], "read-only")
        self.assertEqual(self.response(b"set scales.pos 4 10\r")["error"], "bad index")
        self.board.sim_set_scale(-1, 10, 10)
        self.assertEqual(self.board.sim_position(0), 0)

    def test_wire_fragments_and_repeat(self):
        self.assertEqual(self.feed(b"ver"), b"")
        self.assertEqual(self.response(b"sion\r\n")["version"], "v1.2.3-test.1")
        self.assertEqual(self.response(b"\r")["version"], "v1.2.3-test.1")
        self.assertEqual(self.response(b"sta*00\r")["error"], "bad checksum")
        crc = ord("s") ^ ord("t") ^ ord("a")
        self.assertIn("scales.pos", self.response(f"sta*{crc:02X}\r".encode()))

    def test_disconnect_discards_partial_and_repeat(self):
        self.response(b"set scales.pos 0 321\r")
        self.feed(b"set scales.pos 0 999")
        self.board.sim_disconnect()
        self.assertEqual(self.response(b"\r")["error"], "no previous command")
        self.assertEqual(self.board.sim_position(0), 321)

    def test_firmware_fields(self):
        self.assertEqual(self.response(b"set scales.sync 1 1\r"), {})
        status = self.response(b"sta\r")
        self.assertEqual("scales.sync" in status, self.live_sync)
        if self.live_sync:
            self.assertEqual(status["scales.sync"], "0,1,0,0")
        settings = self.response(b"settings\r")
        self.assertEqual("servo.desired" in settings, self.live_sync)
        self.assertNotIn("servo.desired", status)

    def test_persistence_and_reset(self):
        self.assertEqual(self.response(b"get scales.den\r")["scales.den"], "100,100,100,100")
        self.response(b"set servo.max 333\r")
        self.assertEqual(self.response(b"save\r")["save"], "ok")
        self.response(b"set servo.max 444\r")
        self.assertEqual(self.response(b"load\r")["load"], "ok")
        self.assertEqual(self.response(b"get servo.max\r")["servo.max"], "333")
        self.response(b"set servo.max 555\r")
        self.response(b"save\r")
        self.board.sim_set_scale(0, 50, 5)
        self.assertEqual(self.response(b"reset\r\n")["reset"], "ok")
        self.assertEqual(self.board.sim_position(0), 0)
        self.assertEqual(self.response(b"get servo.max\r")["servo.max"], "555")
        self.board.sim_init()
        self.assertEqual(self.response(b"get servo.max\r")["servo.max"], "720")

    def test_buffer_overflow(self):
        output = ctypes.create_string_buffer(1)
        self.assertEqual(self.board.sim_feed(b"sta\r", 4, output, 1), -1)
        self.assertIn("scales.pos", self.response(b"sta\r"))

    def test_unavailable_bootloader(self):
        self.assertEqual(self.response(b"update\r")["update"], "ready")
        self.assertEqual(self.feed(b"sta\r"), b"")
        self.board.sim_init()
        self.assertIn("scales.pos", self.response(b"sta\r"))

    def test_following_error(self):
        if not self.follow:
            self.assertEqual(self.response(b"link\r")["error"], "unknown command")
            return
        report = self.response(b"link 2 1 1 10\r")
        self.assertEqual(report["link.valid"], "1")
        self.assertEqual(report["link.error"], "0")
        self.board.sim_set_scale(2, 11, 0)
        report = self.response(b"link\r")
        self.assertEqual(report["link.error"], "11")
        self.assertEqual(report["link.alarm"], "1")
        self.assertEqual(self.response(b"\r")["link.error"], "11")
        self.response(b"set scales.pos 2 0\r")
        self.assertEqual(self.response(b"link\r")["link.valid"], "0")
        self.response(b"link 2 1 1 10\r")
        self.assertEqual(self.response(b"link off\r")["link.valid"], "0")

    def test_row(self):
        if not self.row:
            self.assertEqual(self.response(b"row\r")["error"], "unknown command")
            return
        self.assertEqual(self.response(b"row stage 1/3 off off off\r")["row.staged"], "1")
        self.assertEqual(self.response(b"row engage 1\r")["row.sync"], "1,0,0,0")
        self.assertEqual(self.response(b"get servo.mode\r")["servo.mode"], "1")
        self.assertEqual(self.response(b"load\r")["error"], "row engaged")
        self.assertEqual(self.response(b"set servo.mode 0\r"), {})
        self.assertEqual(self.response(b"row\r")["row.active"], "0")
        self.assertEqual(self.response(b"get servo.mode\r")["servo.mode"], "0")

        # Sync saved on by a legacy client loads and boots off.
        self.response(b"set scales.sync 1 1\r")
        self.response(b"save\r")
        self.assertEqual(self.response(b"load\r")["load"], "ok")
        self.assertEqual(self.response(b"get scales.sync\r")["scales.sync"], "0,0,0,0")
        self.response(b"set scales.sync 1 1\r")
        self.response(b"save\r")
        self.response(b"reset\r")
        self.assertEqual(self.response(b"get scales.sync\r")["scales.sync"], "0,0,0,0")
        self.assertEqual(self.response(b"row engage 1\r")["error"], "stale stage")

    def test_spindle(self):
        self.assertEqual(self.board.sim_spindle(), 0 if self.spindle else -1)
        if not self.spindle:
            self.assertEqual(self.response(b"spindle\r")["error"], "unknown command")
            return
        self.assertEqual(self.response(b"spindle start\r")["spindle.run"], "1")
        self.assertEqual(self.board.sim_spindle(), 1)
        self.assertEqual(self.response(b"spindle stop\r")["spindle.run"], "0")
        self.assertEqual(self.response(b"spindle start\r")["error"], "stop held")
        self.assertEqual(self.response(b"spindle release\r")["spindle.run"], "0")
        self.assertEqual(self.board.sim_spindle(), 0)
        self.assertEqual(self.feed(b"spindle start"), b"")
        time.sleep(1.05)
        self.assertIn("error", self.response(b"\r"))
        self.assertEqual(self.board.sim_spindle(), 0)
        self.feed(b"spindle start")
        self.board.sim_disconnect()
        self.assertEqual(self.response(b"\r")["error"], "no previous command")
        self.assertEqual(self.board.sim_spindle(), 0)
        self.response(b"spindle start\r")
        self.response(b"save\r")
        self.response(b"reset\r")
        self.assertEqual(self.board.sim_spindle(), 0)
        self.response(b"spindle start\r")
        self.board.sim_init()
        self.assertEqual(self.board.sim_spindle(), 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", required=True, type=Path)
    parser.add_argument("--live-sync", action="store_true", help="expect v1.9 sync and desired fields")
    parser.add_argument("--spindle", action="store_true", help="expect spindle command support")
    parser.add_argument("--follow", action="store_true", help="expect advisory following error")
    parser.add_argument("--row", action="store_true", help="expect the row command")
    args, remaining = parser.parse_known_args()
    NativeAdapterTests.firmware = args.firmware
    NativeAdapterTests.live_sync = args.live_sync
    NativeAdapterTests.spindle = args.spindle
    NativeAdapterTests.follow = args.follow
    NativeAdapterTests.row = args.row
    unittest.main(argv=[__file__, *remaining])
