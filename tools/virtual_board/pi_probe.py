"""Run the isolated Pi app, record what it shows, take a picture and exit.

Used by test_pi.py and for screenshots:
  PROBE_OUT=dir python -m tools.virtual_board mill --pi P --pi-script tools/virtual_board/pi_probe.py
"""
import asyncio
import json
import os
from pathlib import Path

import dro
from dro.app import MainApp
from dro.components import appsettings

OUT = Path(os.environ["PROBE_OUT"])


def snapshot(app):
    return {
        "dro": dro.__file__,
        "config": appsettings.config_path,
        "home": os.environ["HOME"],
        "connected": app.board.connected,
        "endpoint": app.board.connection.description,
        "firmware": app.board.firmware_version,
        "els": [app.els.spindle_axis_index, app.els.z_axis_index, app.els.x_axis_index],
        "axes": [{"name": a.axis_name, "input": a.transform.primary_input,
                  "spindle": a.spindleMode, "position": a.scaledPosition, "speed": a.speed}
                 for a in app.axes],
        "ratios": [[i.ratioNum, i.ratioDen, i.spindleMode, i.encoder_ppr] for i in app.inputs],
    }


async def drive(app):
    from kivy.core.window import Window
    for _ in range(200):
        if app.board.connected:
            break
        await asyncio.sleep(0.1)
    await asyncio.sleep(float(os.environ.get("PROBE_WAIT", "5")))
    (OUT / "pi.json").write_text(json.dumps(snapshot(app), indent=1))
    # Kivy appends a number to the name it is given.
    Path(Window.screenshot(name=str(OUT / "pi.png"))).replace(OUT / "pi.png")
    app.stop()


class Probe(MainApp):
    def on_start(self):
        self.probe = asyncio.get_running_loop().create_task(drive(self))


asyncio.run(Probe().async_run())
