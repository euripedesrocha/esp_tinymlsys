# esp_benchmark

C++26 microbenchmarks for ESP-IDF components. Measure individual calls or
batches, calculate sample statistics, and compare results against a baseline.

## Supported Targets & Requirements

- **Targets:** ESP-IDF targets (verified on `esp32s3`, `esp32s31`, `esp32c6`) and `linux` host builds
- **Toolchain & IDF:** ESP-IDF `>= 6.0`, GCC 16 with C++26 `-fcontracts`, `CONFIG_COMPILER_CXX_EXCEPTIONS=y`
- **Dependencies:** `esp_contracts`, `esp_platform_cpp`, `esp_hw_support`, and `esp_timer`. Non-Linux ESP targets also require `freertos`.

Include [esp_benchmark.hpp](include/esp_benchmark.hpp) for clocks, typed quantities, statistics, and table formatting.

## Clocks & Core Pinning

- `measure<Clock>()` and `run<Clock>()` accept any `benchmark_clock` — any standard `std::chrono` clock or custom clock exposing `now()` and `operator-` returning a typed `measurement_value` or `paired_measurement`.
- **Presentation / units live on the returned value type:** standard `std::chrono` clocks return `Clock::duration` (formatted via C++20/26 `<chrono>`, including `"{:%q}"` for `"ns"`, `"us"`, `"ms"`, `"s"`). Hardware clocks use `counter_duration<Unit, Rep>` and `counter_time_point<Clock>` (aliases `cycles` and `instructions`, plus `paired_measurement<cycles, instructions>`), each with a `std::formatter` specialization.
- **Single-core constraint:** `requires_single_core<Clock>` defaults to `false` for all `std::chrono` clocks and cross-core clocks, and is specialized to `true` for per-core clocks (`cycle_clock`, `raw_cycle_clock`, `instruction_clock`, propagated via `||` for `paired_clock`). When `true`, `measure()` and `run()` require a single-core context (`pre(...)`) and verify the core ID did not change across measurement (`contract_assert(...)`).
- `cycle_clock` (`default_clock` on ESP targets): reads 64-bit `rdcycle`/`rdcycleh` paired with `instruction_clock` (`rdinstret`/`rdinstreth`, returning `paired_measurement<cycles, instructions>` for IPC) on RV32 `Zicntr` targets (`esp32s31`, `esp32p4`), or unsigned 32-bit `esp_cpu_get_cycle_count()` (returning `counter_duration<"cyc", std::uint32_t>`, implicitly widening to `cycles`) on other ESP targets. Pin benchmark tasks with `preferred_core_id()` (`1` on dual-core ESP32-S31 where the 128-bit PIE coprocessor lives only on core 1; `0` elsewhere).
- `wall_clock` (`default_clock` on `linux` host): `esp_timer_clock` (`esp_timer_get_time()`, `std::chrono::microseconds`, `"us"`) on ESP targets, `std::chrono::steady_clock` on host. Suitable for multi-core, ISR/DMA, or sleep-spanning workloads.

## Quick Start

```cpp
#include <algorithm>
#include <print>
#include <vector>
#include "esp_benchmark.hpp"

const esp::benchmark::config cfg{.warmup_iterations = 100, .measured_iterations = 1000};
std::vector<esp::benchmark::entry> rows{
    {.name = "reference", .measurement = esp::benchmark::run(cfg, reference_workload)},
    {.name = "candidate", .measurement = esp::benchmark::run(cfg, candidate_workload)},
};

std::ranges::stable_sort(rows, {}, [](const auto& row) { return row.measurement.average(); });
std::println("{}", esp::benchmark::table{rows, "reference"});
```

## Measuring workloads

`run()` defaults to `timing_mode::sample` and stores one sample per invocation. Use `timing_mode::batch` to time the whole loop with one pair of counter reads and no sample storage. Both modes report per-call averages. With zero measured iterations, `run()` performs warmup and returns zero totals without reading the counters.

```cpp
using namespace esp::benchmark;
const auto batch = run({.mode = timing_mode::batch}, workload);
```

For direct control over the timed region, `measure()` invokes a callable once and returns the clock's typed measurement directly (`counter_duration<"cyc", std::uint32_t>` on 32-bit cycle-counter targets, `paired_measurement<cycles, instructions>` on `Zicntr` targets, or `Clock::duration`). `repeat()` invokes the same callable the requested number of times.

```cpp
using namespace esp::benchmark;
const auto single = measure(workload);
const auto loop = measure([&] { repeat(100, workload); });
const auto wall = measure<std::chrono::steady_clock>(workload);
std::println("single={} loop={} wall={}", single, loop, wall);
```

On targets with a 32-bit cycle counter, each timed interval must take fewer than 2³² cycles (about 17.9 seconds at 240 MHz). This limit applies to the whole loop in batch mode. Unsigned subtraction handles crossing zero within that interval. Totals accumulate in 64 bits. For longer intervals, select `wall_clock`.

Return the computed value so the harness can pass it to `do_not_optimize()`. For a void workload, call `esp::benchmark::do_not_optimize(output)` inside each invocation. Checking a final call count alone allows the compiler to collapse the loop. Use varying inputs when a constant result could be computed once.

Cycle and instruction counters are read sequentially. For short operations, compare against an empty region on the same target and use a batch to spread the counter overhead across iterations. Reported totals include that overhead.

Use `result::summary()` to get sample standard deviation, median and p95 with one sorted copy. All rows in a table must share a unit. Formatting mixed units throws `std::format_error`.

## Tests

See [test_apps/catch2/README.md](test_apps/catch2/README.md) for host, emulator, and target Catch2 commands.

## License

See [LICENSE](LICENSE) (Apache-2.0).
