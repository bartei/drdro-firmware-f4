"""Launch the local board with an optional panel and timed test script."""
import argparse
import asyncio
from pathlib import Path
import signal
import sys
import time
from tempfile import TemporaryDirectory

from .launch import pi_app
from .link import Firmware, Link
from .machine import Machine
from .scenario import scenario


def arguments(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("machine", choices=["mill", "lathe"])
    parser.add_argument("--firmware", type=Path, default=Path(__file__).resolve().parents[2],
                        help="STM32 source tree to compile (default: this checkout)")
    parser.add_argument("--panel", action="store_true",
                        help="show the control panel (needs Kivy; default is headless)")
    parser.add_argument("--pi", type=Path, help="also launch an isolated copy of this Pi checkout")
    parser.add_argument("--pi-script", type=Path,
                        help="run this Python file inside the Pi copy instead of dro.main (tests)")
    parser.add_argument("--pi-blank", action="store_true",
                        help="start the Pi copy unconfigured, to practise entering MACHINES.md")
    parser.add_argument("--port", type=int, default=5555, help="localhost TCP port")
    parser.add_argument("--no-spindle", action="store_true", help="omit S from the panel and Pi profile")
    parser.add_argument("--rpm", type=float, default=1200, help="initial direct-drive setting")
    parser.add_argument("--ramp", type=float, default=600, help="spindle acceleration in RPM/s")
    parser.add_argument("--gear", type=float, default=6, help="backgear reduction factor")
    parser.add_argument("--follow-spindle", action="store_true",
                        help="take on/off from the firmware spindle request instead of the local switch")
    parser.add_argument("--trace", action="store_true", help="print connection events and non-poll commands")
    parser.add_argument("--script", type=Path, help="read a text scenario (see README)")
    args = parser.parse_args(argv)
    if not 0 <= args.port <= 65535:
        parser.error("port must be in 0..65535")
    if not 0 <= args.rpm <= 6000 or not 0 < args.ramp <= 1e6 or not 1 <= args.gear <= 1000:
        parser.error("expected 0–6000 RPM, a positive ramp up to 1e6 and a gear ratio from 1 to 1000")
    if (args.pi_script or args.pi_blank) and not args.pi:
        parser.error("--pi-script and --pi-blank require --pi")
    return args


async def run(args):
    machine = Machine(args.machine, spindle=not args.no_spindle,
                      rpm=args.rpm, ramp=args.ramp, gear=args.gear)
    link = Link(machine, Firmware(args.firmware.resolve()), args.trace, args.follow_spindle)
    # Leave through the cleanup below on Ctrl-C or kill, so no Pi copy is orphaned.
    interrupted = asyncio.Event()
    for number in (signal.SIGINT, signal.SIGTERM):
        asyncio.get_running_loop().add_signal_handler(number, interrupted.set)

    server = await asyncio.start_server(link.serve_pi, "127.0.0.1", args.port)
    port = server.sockets[0].getsockname()[1]
    print(f"Virtual {args.machine} listening on 127.0.0.1:{port}", flush=True)

    started, cpu = time.monotonic(), time.process_time()

    async def clock(child):
        while True:
            link.tick()
            if child and child.poll() is not None:
                if child.returncode not in (0, -signal.SIGINT):
                    raise RuntimeError("The Pi application exited with an error")
                return
            await asyncio.sleep(.01)

    async with server:
        with TemporaryDirectory(prefix="drdro-sim-") as tmp:
            pi_folder = Path(tmp) / "pi"
            pi_folder.mkdir()
            if args.pi_blank:
                print(f"Blank Pi settings: in Setup > Connection choose tcp, 127.0.0.1, {port}",
                      flush=True)
            with pi_app(machine, args.pi, pi_folder, port, args.pi_script,
                        args.pi_blank) as child:
                tasks = [asyncio.create_task(clock(child)),
                         asyncio.create_task(interrupted.wait())]
                panel = window = None
                try:
                    if args.panel:
                        from .panel import create_panel  # Kivy only when asked for.
                        panel = create_panel(link, Path(tmp) / "kivy")
                        window = asyncio.create_task(panel.async_run(async_lib="asyncio"))
                        tasks.append(window)
                    if args.script:
                        shot = panel.shot if panel else None
                        tasks.append(asyncio.create_task(scenario(link, args.script, shot)))
                    done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
                    for task in done:
                        task.result()
                finally:
                    link.online = False
                    link.drop()
                    if window and not window.done():
                        panel.stop()
                        await asyncio.wait([window], timeout=3)
                    for task in tasks:
                        task.cancel()
                    await asyncio.gather(*tasks, return_exceptions=True)
                    used = 100 * (time.process_time() - cpu) / max(1e-3, time.monotonic() - started)
                    print(link.servo_text())
                    print(f"{link.timing_text()}, simulator process {used:.0f}% CPU", flush=True)


if __name__ == "__main__":
    try:
        asyncio.run(run(arguments()))
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError, RuntimeError) as error:
        sys.exit(str(error))
