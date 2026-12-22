"""Serve one Pi connection on loopback. All native calls run on one event loop."""
import asyncio
from collections import deque
import ctypes as c
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time


class Firmware:
    def __init__(self, source):
        # Always rebuild from the requested tree, even if it has uncommitted edits.
        with TemporaryDirectory(prefix="drdro-native-") as tmp:
            library = Path(tmp) / "board.so"
            build = Path(__file__).parent / "native" / "build.py"
            subprocess.run([sys.executable, str(build), "--firmware", str(source),
                            "--output", str(library)], check=True)
            self.lib = c.CDLL(str(library))
        self.lib.sim_init.restype = None
        self.lib.sim_disconnect.restype = None
        self.lib.sim_set_scale.argtypes = [c.c_int, c.c_int32, c.c_int32]
        self.lib.sim_set_scale.restype = None
        self.lib.sim_feed.argtypes = [c.c_char_p, c.c_size_t, c.c_void_p, c.c_size_t]
        self.lib.sim_feed.restype = c.c_int
        self.lib.sim_position.argtypes = [c.c_int]
        self.lib.sim_position.restype = c.c_int32
        self.lib.sim_spindle.restype = c.c_int
        self.output = c.create_string_buffer(65536)
        self.lib.sim_init()

    def feed(self, data):
        n = self.lib.sim_feed(data, len(data), self.output, len(self.output))
        if n < 0:
            raise BufferError("Firmware response exceeds the native buffer")
        return self.output.raw[:n]


class Link:
    def __init__(self, machine, firmware, trace=False, follow=False):
        self.machine = machine
        self.fw = firmware
        self.trace = trace
        self.follow = follow
        if follow and (not machine.spindle or self.fw.lib.sim_spindle() < 0):
            raise ValueError("--follow-spindle requires S and firmware with spindle requests")
        self.last = time.monotonic()
        self.writer = None
        self.log = deque(maxlen=50)
        self.polls = 0
        self.writes = 0
        self.partial = bytearray()
        self.offsets = [0] * 4

    def tick(self):
        now = time.monotonic()
        if self.follow:
            self.machine.spindle.running = self.fw.lib.sim_spindle() == 1
        self.machine.advance(now - self.last)
        self.last = now
        for axis in self.machine.channels:
            self.fw.lib.sim_set_scale(axis.index, axis.counts + self.offsets[axis.index],
                                      axis.speed)

    def event(self, text):
        line = time.strftime("%H:%M:%S  ") + text
        self.log.appendleft(line)
        if self.trace:
            print(line, flush=True)

    def receive(self, data):
        self.tick()
        reply = self.fw.feed(data)
        # Board-side position writes change the count origin, not the handwheel.
        for axis in self.machine.channels:
            actual = self.fw.lib.sim_position(axis.index)
            self.offsets[axis.index] = actual - axis.counts
        for byte in data:
            if byte in (10, 13):
                if self.partial:
                    command = self.partial.decode("ascii", "replace")
                    self.partial.clear()
                    if command.split("*")[0] == "sta":
                        self.polls += 1
                    else:
                        if command.startswith("set "):
                            self.writes += 1
                        self.event(command)
            elif len(self.partial) < 256:
                self.partial.append(byte)
        return reply

    def drop(self):
        if self.writer:
            self.writer.close()

    async def serve_pi(self, reader, writer):
        if self.writer is not None:
            writer.close()
            return
        self.writer = writer
        self.event("DRO connected")
        try:
            while data := await reader.read(32):
                reply = self.receive(data)
                if reply:
                    writer.write(reply)
                    await writer.drain()
        except ConnectionError:
            pass
        finally:
            self.fw.lib.sim_disconnect()
            self.partial.clear()
            self.writer = None
            writer.close()
            self.event("DRO disconnected")
