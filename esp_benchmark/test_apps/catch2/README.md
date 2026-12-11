# Native benchmark tests

This Catch2 application exercises `esp_benchmark` clock concepts, built-in and
custom clocks, statistics, table formatting, and
standalone header compilation (`CMAKE_VERIFY_INTERFACE_HEADER_SETS`) across
host, emulator, and hardware targets.

Run commands from the repository root:

```sh
pytest esp_benchmark/test_apps/catch2/pytest_catch2_console.py --run-on host
pytest esp_benchmark/test_apps/catch2/pytest_catch2_console.py --run-on emulator --target esp32s3
pytest esp_benchmark/test_apps/catch2/pytest_catch2_console.py --run-on target --target esp32s31
```

Pass `--port <port>` when multiple boards are attached. A successful run prints
Catch2's `All tests passed` summary (`Catch2 passed: ...`) and pytest reports
`passed`.
