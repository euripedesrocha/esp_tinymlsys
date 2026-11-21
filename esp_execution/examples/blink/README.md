# Current-task blink example

This example repeatedly delays the current FreeRTOS task and toggles a WS2812 RGB LED using `just`, `then`, and
the project-owned `esp::execution::ext::repeat` extension. It logs each successful on/off transition. See
[blink.cpp](main/blink.cpp).

The `led_gpio` and `blink_interval` constants in the source select GPIO38 and a 500 ms interval for the ESP32-S3-DevKitC-1 v1.1 RGB LED. Use GPIO48 for v1.0. The interval must be at least one FreeRTOS tick.

From the `esp_execution` directory:

```sh
idf.py -C examples/blink set-target esp32s3
idf.py -C examples/blink build flash monitor
```

The manifest uses the repository's local component directories and declares the LED strip dependency.
