# XIAO ML Kit IMU Acquisition (`i2c_imu`)

Interrupt-driven IMU FIFO acquisition example for `esp_execution` on the
Seeed Studio XIAO ESP32-S3 Sense with the XIAO ML Kit IMU breakout (LSM6DS3TR-C).

## What It Demonstrates

- Rising-edge GPIO `INT1` wake-up (`idf::gpio_interrupt_source`) coalescing edges while downstream work runs
- Asynchronous I2C FIFO reads (`idf::i2c_endpoint`) scheduled onto a single `freertos::task_context` worker (`imu`)
- Fixed-size stack batch storage (`std::array`) reused across every FIFO drain with zero dynamic allocations

## Hardware & Wiring

Target: **XIAO ESP32-S3 Sense** + **XIAO ML Kit IMU Breakout** ([schematic](https://files.seeedstudio.com/wiki/XIAO_ML_Kit/IMU_Breakout_Board_for_XIAO_SCH.pdf)).

| Signal | Pin / Value | Notes |
|---|---|---|
| I2C SDA | `GPIO 5` | `I2C_NUM_0`, 400 kHz, internal pull-up enabled |
| I2C SCL | `GPIO 6` | `I2C_NUM_0`, 400 kHz, internal pull-up enabled |
| IMU `INT1` | `GPIO 3` | Rising-edge FIFO watermark interrupt |
| I2C Address | `0x6a` | LSM6DS3TR-C (104 Hz accel+gyro, 16-sample / 192-byte FIFO watermark) |

## Quick Start

From this example directory:

```sh
idf.py set-target esp32s3
idf.py build flash monitor
```

Expected serial output:

```text
I (xxx) i2c-imu: Acquisition limit: 0 batches (0 = continuous)
I (xxx) i2c-imu: Batch 1: 192 bytes, gyro X ... on imu
```

## Testing

After building, run the hardware test against an attached board (serial port is auto-detected):

```sh
pytest pytest_i2c_imu.py --app-path . --build-dir build
```

## Configuration

Adjustable compile-time constant in [i2c_imu.cpp](main/i2c_imu.cpp):

- `batch_limit` (`0` = run continuously; nonzero stops after N batches and shuts down the FIFO cleanly)

Sensor register setup and FIFO word framing live in [lsm6ds3_fifo.hpp](main/lsm6ds3_fifo.hpp).
