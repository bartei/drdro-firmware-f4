"""Launch the local board with an optional timed test script."""
import argparse
import asyncio
import math
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from .launch import pi_app
from .link import Firmware, Link
from .machine import Machine


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("machine", choices=["mill", "lathe"])
    parser.add_argument("--firmware", type=Path, default=Path(__file__).resolve().parents[2],
                        help="STM32 source tree to compile (default: this checkout)")
    parser.add_argument("--pi", type=Path, help="also launch an isolated copy of this Pi checkout")
    parser.add_argument("--port", type=int, default=5555, help="localhost TCP port")
    parser.add_argument("--no-spindle", action="store_true", help="omit S from the panel and Pi profile")
    parser.add_argument("--rpm", type=float, default=1200, help="initial direct-drive setting")
    parser.add_argument("--ramp", type=float, default=600, help="spindle acceleration in RPM/s")
    parser.add_argument("--gear", type=float, default=6, help="backgear reduction factor")
    parser.add_argument("--follow-spindle", action="store_true",
                        help="take on/off from the firmware spindle request instead of the local switch")
    parser.add_argument("--trace", action="store_true", help="print connection events and non-poll commands")
    parser.add_argument("--script", type=Path, help="read a text scenario (see README)")
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error("port must be in 0..65535")
    if not 0 <= args.rpm <= 6000 or not 0 < args.ramp <= 1e6 or not 1 <= args.gear <= 1000:
        parser.error("expected 0–6000 RPM, a positive ramp up to 1e6 and a gear ratio from 1 to 1000")
    return args


async def scenario(link, path):
    axes = {axis.name.lower(): axis for axis in link.machine.axes}
    spindle = link.machine.spindle
    for n, line in enumerate(path.read_text().splitlines(), 1):
        fields = line.split("#")[0].lower().split()
        if not fields:
            continue
        link.tick()
        try:
            if len(fields) == 2:
                key, value = fields[0], float(fields[1])
                if not math.isfinite(value):
                    raise ValueError
                if key == "wait" and value >= 0:
                    await asyncio.sleep(value)
                elif key in axes:
                    axes[key].move_to(value)
                elif key == "rpm" and spindle and 0 <= value <= 6000:
                    spindle.setting = value
                else:
                    raise ValueError
            elif fields == ["drop"]:
                link.drop()
            elif fields == ["quit"]:
                return
            elif spindle and fields in (["start"], ["stop"]) and not link.follow:
                spindle.running = fields == ["start"]
            elif spindle and fields in (["backgear"], ["direct"]):
                spindle.backgear = fields == ["backgear"]
            elif spindle and fields in (["reverse"], ["forward"]):
                spindle.reverse = fields == ["reverse"]
            else:
                raise ValueError
        except ValueError:
            raise ValueError(f"{path} line {n} is invalid for this machine: {line}") from None
    await asyncio.Future()  # Hold the final state until Ctrl-C.


async def run(args):
    machine = Machine(args.machine, spindle=not args.no_spindle,
                      rpm=args.rpm, ramp=args.ramp, gear=args.gear)
    link = Link(machine, Firmware(args.firmware.resolve()), args.trace, args.follow_spindle)
    server = await asyncio.start_server(link.serve_pi, "127.0.0.1", args.port)
    port = server.sockets[0].getsockname()[1]
    print(f"Virtual {args.machine} listening on 127.0.0.1:{port}", flush=True)

    async def clock(child):
        while True:
            link.tick()
            if child and child.poll() is not None:
                if child.returncode:
                    raise RuntimeError("The Pi application exited with an error")
                return
            await asyncio.sleep(.01)

    async with server:
        with TemporaryDirectory(prefix="drdro-pi-") as tmp, pi_app(machine, args.pi, Path(tmp), port) as child:
            tasks = [asyncio.create_task(clock(child))]
            if args.script:
                tasks.append(asyncio.create_task(scenario(link, args.script)))
            try:
                done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
                for task in done:
                    task.result()
            finally:
                link.drop()
                for task in tasks:
                    task.cancel()
                await asyncio.gather(*tasks, return_exceptions=True)


if __name__ == "__main__":
    try:
        asyncio.run(run(arguments()))
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError, RuntimeError) as error:
        sys.exit(str(error))
