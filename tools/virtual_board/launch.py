"""Run a disposable copy of the Pi app, including its package-local config.ini."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

# Refuse to run unless the isolated copy wins over any installed (editable) `dro`.
BOOT = """
import os, runpy, sys
import dro
copy, script = sys.argv.pop(1), sys.argv.pop(1)
if not os.path.realpath(dro.__file__).startswith(os.path.realpath(copy) + os.sep):
    sys.exit("Pi GUI would import " + dro.__file__ + " instead of the isolated copy")
print("Pi GUI imports", dro.__file__, flush=True)
if script:
    runpy.run_path(script, run_name="__main__")
else:
    runpy.run_module("dro.main", run_name="__main__", alter_sys=True)
"""


# The sample machines' drives; MACHINES.md tells an operator the same values.
SERVO = {
    "mill": dict(elsMode=False, ratioNum=9, ratioDen=40),          # table: 1600 steps a turn
    "lathe": dict(elsMode=True, leadScrewPitch=2.0, leadScrewPitchIn=False,
                  leadScrewPitchSteps=800),
}


def prepare_pi(machine, source, folder, port, blank=False):
    if not (source / "dro" / "main.py").is_file():
        raise ValueError(f"Expected a Pi checkout containing dro/main.py in {source}")
    shutil.copytree(source / "dro", folder / "dro", ignore=shutil.ignore_patterns("__pycache__"))
    # The temporary HOME is empty; give the DXF import something to open.
    drawings = sorted((source / "tests" / "fixtures" / "dxf").glob("*.dxf"))
    if drawings:
        (folder / "dxf-samples").mkdir()
        for drawing in drawings:
            shutil.copy(drawing, folder / "dxf-samples")
    # Blank leaves everything at the app's defaults, which means a serial link; point
    # it at a port that does not exist so it cannot reach a real board meanwhile.
    (folder / "config.ini").write_text(
        "[device]\nserial_port=/dev/drdro-virtual-none\n" if blank else
        f"[device]\ntransport=tcp\nhost=127.0.0.1\ntcp_port={port}\n"
        "current_mode=4\nrefresh_hz=50\n"
    )
    settings = folder / ".config" / "drdro-software"
    settings.mkdir(parents=True)

    def save(name, **values):
        # JSON is a YAML subset. The headless server needs no PyYAML dependency.
        (settings / f"{name}.yaml").write_text(json.dumps(values))

    save("FormatsDispatcher-0", hide_mouse_cursor=False, volume=0, metric_speed_unit="mm/sec")
    if blank:
        return
    save("ServoBar-0", **SERVO[machine.preset])
    if machine.spindle:
        names = [axis.name for axis in machine.axes]
        save("Els-0", spindle_axis_index=len(names), z_axis_index=names.index("Z"),
             x_axis_index=names.index("X"))
    for row, axis in enumerate(machine.channels):
        i = axis.index
        rotary = axis is machine.spindle
        save(f"CoordBar-{i}", inputIndex=i, ratioNum=1 if rotary else axis.sign,
             spindleMode=rotary,
             ratioDen=1 if rotary else axis.per_unit,
             encoder_ppr=axis.per_turn if rotary else 1000)
        save(f"Axis-{i}", axis_name=axis.name, axis_index=row, spindleMode=rotary,
             transform_config={"transform_type": "identity", "contributions": [i]})


@contextmanager
def pi_app(machine, source, folder, port, script=None, blank=False):
    if source is None:
        yield None
        return
    prepare_pi(machine, source, folder, port, blank)
    env = dict(os.environ, HOME=str(folder), KIVY_HOME=str(folder / ".kivy"),
               XDG_CONFIG_HOME=str(folder / ".config"), PYTHONPATH=str(folder))
    # X11 looks for its cookie in HOME, which now points at the temporary folder.
    cookie = Path.home() / ".Xauthority"
    if "XAUTHORITY" not in env and cookie.is_file():
        env["XAUTHORITY"] = str(cookie)
    # The DRO screens are laid out for the 1024x600 panel.
    env.setdefault("KCFG_GRAPHICS_WIDTH", "1024")
    env.setdefault("KCFG_GRAPHICS_HEIGHT", "600")
    process = subprocess.Popen([sys.executable, "-c", BOOT, str(folder),
                                str(script.resolve()) if script else ""], cwd=folder, env=env)
    try:
        yield process
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=4)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
