# app

The application: startup, the state machine, Kconfig options and the default config. It wires a port's six interfaces into `core/` and
holds no product logic of its own.

* `src/mf_app.c`: init, the poll loop, card detect every 2 s, battery every 60 s, the relay session (capability, status and segment
  offers on connect, commands in, notes out).
* `src/main.c`: one thread, polling every 5 ms.
* `Kconfig`, `prj.conf`, `boards/native_sim_native_64.conf`: options; a board's own fragment is in `boards/<dir>/mf.conf`.

The memo gesture is "Tap to talk" by default (tap, speak, tap). "Push to talk" holds the capture while the button is held.
