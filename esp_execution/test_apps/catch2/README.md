# Native execution tests

This Catch2 application exercises ESP-IDF-backed `esp_execution` sources and handoffs. Run commands from the repository
root; pytest builds the app for the selected target. The default mode is the emulator:

```sh
pytest esp_execution/test_apps/catch2/pytest_catch2_console.py
```

Run the Linux-host tests with:

```sh
pytest esp_execution/test_apps/catch2/pytest_catch2_console.py --run-on host
```

For hardware, connect a supported ESP32-S3 target and let pytest select its serial port:

```sh
pytest esp_execution/test_apps/catch2/pytest_catch2_console.py --run-on target
```

The emulator's virtual I2C device is selected with `--virtual-i2c` (it runs the `[i2c][device]` cases):

```sh
pytest esp_execution/test_apps/catch2/pytest_catch2_console.py --run-on emulator --virtual-i2c
```

To run only hardware I2C endpoint cases on the attached target:

```sh
pytest esp_execution/test_apps/catch2/pytest_catch2_console.py --run-on target --test-filter '[i2c][hardware]'
```

A successful run prints Catch2's `All tests passed` summary and pytest reports the test passed.
