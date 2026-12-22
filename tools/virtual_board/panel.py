"""Kivy control panel for the virtual board. Runs on the simulator's asyncio loop.

Every control changes the Machine or the Link, the same objects scripts drive.
The panel holds no machine state of its own.
"""
import os


def create_panel(link, kivy_home):
    """Return a PanelApp. Kivy is configured here, before its first import."""
    os.environ["KIVY_HOME"] = str(kivy_home)     # never the operator's ~/.kivy
    os.environ["KIVY_NO_ARGS"] = "1"             # the command line is ours
    os.environ["KIVY_NO_FILELOG"] = "1"
    os.environ["KCFG_KIVY_LOG_LEVEL"] = "warning"
    os.environ["KCFG_KIVY_EXIT_ON_ESCAPE"] = "0"
    os.environ["KCFG_GRAPHICS_WIDTH"] = "1000"
    os.environ["KCFG_GRAPHICS_HEIGHT"] = "720"
    # A right click otherwise leaves a fake touch down, which would hold an axis moving.
    os.environ["KCFG_INPUT_MOUSE"] = "mouse,disable_multitouch"
    try:
        import kivy  # noqa: F401
    except ImportError:
        raise RuntimeError("--panel needs Kivy; run with the Pi virtualenv's python") from None
    from .panel_app import PanelApp
    return PanelApp(link)
