"""Serve one Pi connection on loopback. All native calls run on one event loop."""
import asyncio
from collections import deque
import ctypes as c
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

from .machine import wrap32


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
        self.reset()
        self.has_spindle = self.lib.sim_spindle() >= 0

    def reset(self):
        """Factory start: default settings, zero counters, spindle request off."""
        self.lib.sim_init()
        reply = self.feed(b"version\r").decode("ascii", "replace")
        self.lib.sim_disconnect()  # A client must not be able to repeat our command.
        self.version = next((line.partition("=")[2] for line in reply.splitlines()
                             if line.startswith("version=")), "unknown")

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
        self.online = True       # False while the simulated cable is unplugged
        self.updating = False    # firmware left for the bootloader; needs a reset
        self.last_poll = None
        self.log = deque(maxlen=50)
        self.last_event, self.repeats = None, 0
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
            self.fw.lib.sim_set_scale(axis.index, wrap32(axis.counts + self.offsets[axis.index]),
                                      wrap32(axis.speed))

    @property
    def connected(self):
        return self.writer is not None and not self.writer.is_closing()

    def raw(self, axis):
        """Counts the firmware currently reports for this channel."""
        return self.fw.lib.sim_position(axis.index)

    def switch_spindle(self, running):
        """Local on/off switch. Ignored in follow mode, where only firmware decides."""
        if self.machine.spindle and not self.follow:
            self.tick()
            self.machine.spindle.running = running

    def unplug(self):
        if self.online:
            self.online = False
            self.event("Link unplugged")
            self.drop()

    def replug(self):
        if not self.online:
            self.online = True
            self.event("Link plugged in")

    def reset_board(self):
        """Factory-reset the simulated board. The handwheels and spindle stay where they are."""
        self.tick()
        self.drop()
        self.fw.reset()
        self.partial.clear()
        self.updating = False
        for axis in self.machine.channels:
            self.offsets[axis.index] = wrap32(-axis.counts)
        self.event("Board reset to factory settings")
        self.tick()

    def event(self, text):
        line = time.strftime("%H:%M:%S  ") + text
        if self.trace:
            print(line, flush=True)
        # Fold repeats, so a status poll cannot push real commands out of the history.
        if text == self.last_event:
            self.repeats += 1
            line += f"  (x{self.repeats})"
            self.log[0] = line
        else:
            self.last_event, self.repeats = text, 1
            self.log.appendleft(line)

    def receive(self, data):
        self.tick()
        reply = self.fw.feed(data)
        # Board-side position writes change the count origin, not the handwheel.
        for axis in self.machine.channels:
            actual = self.fw.lib.sim_position(axis.index)
            self.offsets[axis.index] = wrap32(actual - axis.counts)
        if b"update=ready" in reply:
            self.updating = True
            self.event("Bootloader is not simulated; reset the board")
        for byte in data:
            if byte in (10, 13):
                if self.partial:
                    command = self.partial.decode("ascii", "replace")
                    self.partial.clear()
                    if command.split("*")[0] == "sta":
                        self.polls += 1
                        self.last_poll = self.last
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
        if not self.online or self.writer is not None:
            writer.close()
            return
        self.writer = writer
        self.event("DRO connected")
        try:
            while data := await reader.read(32):
                if writer.is_closing():
                    break  # Dropped: discard whatever was still buffered.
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
