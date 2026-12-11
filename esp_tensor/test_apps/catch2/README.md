# Native tensor tests

This Catch2 application exercises `esp_tensor` containers, views, shapes, domains, and operations across host, emulator, and hardware targets, and verifies every public header in isolation via `CMAKE_VERIFY_INTERFACE_HEADER_SETS`.

Run commands from the repository root; pytest builds the app for the selected target. The default mode is the emulator (`esp32s3`):

```sh
pytest esp_tensor/test_apps/catch2/pytest_catch2_console.py
```

Select another supported target (`esp32s3`, `esp32c6`, or `esp32p4` / `esp32s31` on hardware — `esp-emu` 0.51.0 does not yet emulate RISC-V PIE instructions in `esp-dsp`):

```sh
pytest esp_tensor/test_apps/catch2/pytest_catch2_console.py --target esp32c6
```

Run the Linux-host tests (with RapidCheck available for `[property]` cases):

```sh
pytest esp_tensor/test_apps/catch2/pytest_catch2_console.py --run-on host
```

Run on an attached hardware target:

```sh
pytest esp_tensor/test_apps/catch2/pytest_catch2_console.py --run-on target
```

Filter Catch2 test cases with `--test-filter`:

```sh
pytest esp_tensor/test_apps/catch2/pytest_catch2_console.py --run-on host --test-filter '[dot]'
```

A successful run prints Catch2's `All tests passed` summary and pytest reports `passed`.
