"""Drive the servo from the isolated Pi app: sync, index, jog and ENA.

Calls the dispatcher methods the Pi's own controls call, and records what the Pi
reads back after each stage. Needs a turning spindle (`start` in the script).
Used by test_pi.py; output goes to PROBE_OUT/servo.json.
"""
import asyncio
import json
import os
from pathlib import Path
import sys
import traceback

from dro.app import MainApp
from dro.components.home.jogbar import JogBar

OUT = Path(os.environ["PROBE_OUT"])


def find(widget, kind):
    if isinstance(widget, kind):
        return widget
    for child in widget.children:
        if (found := find(child, kind)) is not None:
            return found


async def drive(app):
    from kivy.core.window import Window
    board, servo = app.board, app.servo
    for _ in range(200):
        if board.connected:
            break
        await asyncio.sleep(0.1)
    await asyncio.sleep(1)
    stages = {}

    async def note(name):
        for _ in range(3):        # a reply can be lost to a busy host
            desired = await board.connection.get("servo.desired")   # read only
            if desired.crc_ok:
                break
        stages[name] = {
            "pos": board.fast_data_values["servoCurrent"],
            "desired": desired.as_int("servo.desired"),
            "mode": board.fast_data_values["servoEnable"],
            "to_go": board.fast_data_values["stepsToGo"],
            "shown_mode": servo.servoEnable,
            "shown_position": servo.position,
        }

    async def picture(name):
        await asyncio.sleep(0.2)
        Path(Window.screenshot(name=str(OUT / f"{name}.png"))).replace(OUT / f"{name}.png")

    await note("start")

    spindle = app.get_spindle_axis()                              # ELS-style sync
    spindle.set_sync_ratio(90, 1)
    spindle.toggle_sync(app.axes)
    await asyncio.sleep(2)
    await note("sync")
    spindle.toggle_sync(app.axes)
    await asyncio.sleep(1)
    await note("sync-off")

    servo.divisions = 4
    servo.go_next()                                               # indexing move
    await asyncio.sleep(5)
    await note("indexed")

    app.set_mode(3)                                  # the bar swaps once the servo stops
    for _ in range(100):
        await asyncio.sleep(0.1)
        if (jog := find(app.manager, JogBar)):
            break
    jog.desired_speed = 200
    jog.enable_jog = True
    await asyncio.sleep(2)
    await note("jogging")
    await picture("pi-jog")
    jog.enable_jog = False
    await asyncio.sleep(2.5)
    await note("jog-released")

    servo.toggle_enable()                                         # ENA off
    await asyncio.sleep(1)
    await note("disabled")
    await asyncio.sleep(0.5)
    await note("still")
    (OUT / "servo.json").write_text(json.dumps(stages, indent=1))
    finish()


def finish():
    # Not app.stop(): a label redraw still queued then can crash Kivy on the way out.
    sys.stdout.flush()
    os._exit(0)


async def run_probe(app):
    try:
        await drive(app)
    except Exception:
        traceback.print_exc()               # or the app would sit until the timeout
        sys.stderr.flush()
        finish()


class Probe(MainApp):
    def on_start(self):
        self.probe = asyncio.get_running_loop().create_task(run_probe(self))


asyncio.run(Probe().async_run())
