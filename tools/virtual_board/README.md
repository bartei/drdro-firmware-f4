# Virtual drDRO board

From the firmware root use Python 3.10+, Linux and a C compiler. The server
builds the current firmware protocol at startup and listens on loopback.

```sh
python3 -m tools.virtual_board mill --trace --script tools/virtual_board/demo.txt
```

Connect the Pi app to 127.0.0.1 port 5555 over TCP. Alternatively use the Pi
virtualenv and add `--pi /path/to/pi` to run an isolated copy with temporary
settings. Close it or press Ctrl-C to finish. Use `lathe` for X/Z/reserved/S,
`mill` for X/Y/Z/S. S stays on input 4 unless omitted with `--no-spindle`.
Linear channels use 1000 counts/mm. S uses 3600 counts/revolution.

Scenario lines set absolute mm positions (`x 5`, `y 0`, `z -1.25`), wait seconds
(`wait 2`), or control S with `rpm 900`, `start`, `stop`, `direct`, `backgear`,
`reverse` or `forward`. Use `drop` to disconnect or `quit` to finish. Otherwise
the final state holds. Use `--ramp 600` for RPM/s and `--gear 6` for 6:1 reduction.
With `--follow-spindle` on compatible firmware, omit start/stop from scripts.
The Pi spindle request then controls rotation. Speed and gearing stay local.

Select another source tree with `--firmware PATH`. See [native](native/README.md)
for limitations. This is an encoder simulator. No physics, servo step generation,
hardware timing or flashing. The graphical control panel is pending.
