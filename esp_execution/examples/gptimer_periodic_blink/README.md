# Periodic GPTimer Blink (`gptimer_periodic_blink`)

Auto-reload GPTimer blink example for `esp_execution` on the Seeed Studio XIAO ESP32-S3 Sense.

## What It Demonstrates

- Hardware auto-reload GPTimer ticks via `idf::periodic_timer_source`
- Zero-allocation ISR-to-task handoff onto a `freertos::task_context` worker (`periodic-blink`)
- Continuous repetition with `ext::repeat_until`

## Hardware

Target: **XIAO ESP32-S3 Sense** (onboard active-low LED on `GPIO 21`). Requires `CONFIG_GPTIMER_ISR_CACHE_SAFE=n`.

## Quick Start

From this example directory:

```sh
idf.py set-target esp32s3
idf.py build flash monitor
```

Expected serial output:

```text
I (xxx) periodic-blink: Blink limit: 0 toggles (0 = continuous)
I (xxx) periodic-blink: LED on on periodic-blink, tick 1
I (xxx) periodic-blink: LED off on periodic-blink, tick 2
```

## Testing

After building, run the hardware test against an attached board (serial port is auto-detected):

```sh
pytest pytest_periodic_blink.py --app-path . --build-dir build
```

## Configuration

Adjustable compile-time constants in [periodic_blink.cpp](main/periodic_blink.cpp):

- `led_gpio` (`GPIO_NUM_21` default)
- `blink_interval` (`100ms` default)
- `toggle_limit` (`0` = run continuously; nonzero stops cleanly after N toggles)
