# esp_execution

C++26 sender/receiver vocabulary, portable extensions, and FreeRTOS / ESP-IDF scheduling and ISR resources for embedded systems on ESP-IDF (embedded targets and the Linux host target).

> [!WARNING]
> This is an experimental research and learning component, not a complete or conforming `std::execution` implementation.

## Requirements

- ESP-IDF `>= 6.0`
- A C++26 compiler supporting `-fcontracts` and `-freflection` (enabled by the component's `CMakeLists.txt`)
- All builds depend on `esp_contracts`, `freertos`, `esp_freertos_cpp`, and `log`.
  Embedded builds also depend on `esp_platform_cpp`, `esp_gptimer_cpp`,
  `esp_i2c_cpp`, `esp_system`, and `esp_driver_gpio`.
- Driver Kconfig constraints:
  - `idf::gptimer_source` requires `CONFIG_SOC_GPTIMER_SUPPORTED` and `CONFIG_GPTIMER_ISR_CACHE_SAFE=n`
  - `idf::i2c_endpoint` requires `CONFIG_SOC_I2C_SUPPORTED` and `CONFIG_I2C_ISR_IRAM_SAFE=n`

## Header Layout

Public headers are the source of truth for signatures, ownership, and ISR contracts:

| Namespace | Entry Point | Scope |
|---|---|---|
| `esp::execution` | [`include/esp_execution.hpp`](include/esp_execution.hpp) | Standard-derived C++26 `[exec]` vocabulary (`prop`, `env`, `read_env`, `write_env`, `just`, `then`, `upon_error`, `upon_stopped`, `let_value`, `let_error`, `let_stopped`, `continues_on`, `starts_on`, `affine`, `as_awaitable`, `task`, `inline_scheduler`, `connect`, `start`) |
| `esp::execution::ext` | [`include/esp_execution/ext/`](include/esp_execution/ext) | Portable extensions: `repeat.hpp`, `sequence.hpp`, `expected.hpp`, `async_generator.hpp`, `next.hpp`, `callback_sender.hpp`, `io/primitives.hpp`, `io/operations.hpp`, `enum_flags.hpp` |
| `esp::execution::freertos` | [`include/esp_execution/freertos/`](include/esp_execution/freertos) | FreeRTOS execution resources: `task_context.hpp`, `isr_latch.hpp`, `wait.hpp` |
| `esp::execution::idf` | [`include/esp_execution/idf/`](include/esp_execution/idf) | ESP-IDF peripheral sources & endpoints: `gptimer_sender.hpp`, `periodic_timer_source.hpp`, `gpio_source.hpp`, `i2c_endpoint.hpp` |

## Quick Start

Add `esp_execution` via local `override_path` in your app's `idf_component.yml`, then compose work lazily and start it once connected:

```cpp
#include "esp_execution.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"

namespace ex = esp::execution;

ex::freertos::task_context worker{{.name = "worker", .queue_capacity = 4}};
auto work = ex::just(40) |
            ex::continues_on(worker.get_scheduler()) |
            ex::then([](int value) noexcept { return value + 2; }) |
            ex::upon_error([](auto) noexcept { return -1; });
auto result = ex::freertos::wait(std::move(work)); // std::optional<std::tuple<int>> (42)
```

When a sender completes from an ISR, transition onto a task scheduler (e.g. `continues_on(worker.get_scheduler())`) before running task-only work. Operation states are immovable; keep borrowed contexts, sources, and buffers alive until completion.

## Examples

| Example | Demonstrates |
|---|---|
| [`examples/basic`](examples/basic/README.md) | Minimal `just \| then` with an explicit receiver |
| [`examples/blink`](examples/blink/README.md) | Current-task periodic LED blink using `ext::repeat` |
| [`examples/gptimer_blink`](examples/gptimer_blink/README.md) | One-shot `idf::gptimer_source` ISR-to-task LED blink |
| [`examples/gptimer_ping_pong`](examples/gptimer_ping_pong/README.md) | Alternating timer completions across two `freertos::task_context` workers |
| [`examples/gptimer_periodic_blink`](examples/gptimer_periodic_blink/README.md) | Auto-reload `idf::periodic_timer_source` on XIAO ESP32-S3 Sense |
| [`examples/i2c_imu`](examples/i2c_imu/README.md) | Interrupt-driven LSM6DS3TR-C FIFO acquisition using `idf::gpio_interrupt_source` and `idf::i2c_endpoint` |

## Tests

See [`test_apps/catch2/README.md`](test_apps/catch2/README.md) for host, emulator, virtual-I2C, and hardware test commands. Default emulator run from the repository root:

```sh
pytest esp_execution/test_apps/catch2/pytest_catch2_console.py
```

## References & License

- [N5054 C++ Working Draft](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2026/n5054.pdf) / [`[exec]`](https://eel.is/c++draft/exec)
- Licensed under [Apache-2.0](LICENSE)
