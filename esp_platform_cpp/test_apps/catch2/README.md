# Native platform tests

This Catch2 app checks the `esp_platform_cpp` GPTimer, I2C, and event
registration wrappers against the emulator or hardware. Test sources are in
[main](main/). For Linux unit tests, including resource tests, see the
[host test README](../host/README.md).

## Emulator

Use the workspace ESP-IDF environment with the ESP emulator installed. From
the repository root, run:

```sh
pytest esp_platform_cpp/test_apps/catch2/pytest_platform_console.py -v
```

By default, this builds and runs the `core` suite in the emulator. The run
ends with pytest reporting `passed`.

## Hardware

Connect a XIAO ESP32-S3 Sense ML kit with its IMU connected over I2C (SDA GPIO 5,
SCL GPIO 6). From the repository root, run:

```sh
pytest esp_platform_cpp/test_apps/catch2/pytest_platform_console.py --run-on target -v
```

This selects the hardware suite and lets pytest detect the serial port.
A successful run ends with pytest reporting `passed`.
