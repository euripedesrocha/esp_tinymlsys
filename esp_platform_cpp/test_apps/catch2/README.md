# Native platform tests

This Catch2 app checks the `esp_platform_cpp` GPTimer, I2C, and event registration wrappers on the
emulator or a XIAO ESP32-S3 Sense ML kit. Test sources are in [main](main/).

## Emulator

Use the workspace ESP-IDF environment with the ESP emulator installed. From the
repository root, run:

```sh
pytest esp_platform_cpp/test_apps/catch2/pytest_platform_console.py -v
```

By default, this runs the `core` and `faults` suites in the emulator. To run
only one suite, add `--suite core` or `--suite faults` to the command.

## Hardware

Connect a XIAO ESP32-S3 Sense ML kit with its IMU connected over I2C (SDA GPIO 5,
SCL GPIO 6). From the repository root, run:

```sh
pytest esp_platform_cpp/test_apps/catch2/pytest_platform_console.py --run-on target -v
```

This selects the hardware suite and lets pytest detect the serial port.
A successful run ends with pytest reporting `passed`.
