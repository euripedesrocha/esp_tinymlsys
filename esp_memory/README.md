# esp-memory

`esp-memory` is a small ESP-IDF component published as `euripedesrocha/esp_memory`
that exposes `std::pmr::memory_resource`
implementations backed by `heap_caps_*` allocation.

The public API under `esp::memory` covers two headers:

- [`include/esp_memory_resource.hpp`](include/esp_memory_resource.hpp): `resource`, `accelerator_resource`, `accelerator_alignment()`, `accelerator_capabilities()`, `capabilities`, `get_caps()`
- [`include/esp_memory_block_pool_resource.hpp`](include/esp_memory_block_pool_resource.hpp): `block_pool_resource`, `block_size`, `number_of_blocks`, `pool_failure_reason`, `pool_failure`, `pool_failure_handler`, `allocation_failure`

This component is meant to support higher-level DSP, ML, and systems code that
needs STL/PMR-friendly access to Espressif heap capabilities and alignment
rules.

> [!WARNING]
> This component is still a work in progress and has not been published to the
> ESP Component Registry yet.

## Requirements

- ESP-IDF `>= 6.0`
- C++26 with `-fcontracts` (GCC 16)
- `CONFIG_COMPILER_CXX_EXCEPTIONS=y`
- Application-defined `handle_contract_violation(const std::contracts::contract_violation&) noexcept`

## Install

Add the component from the ESP Component Registry:

```yaml
dependencies:
  euripedesrocha/esp_memory: "^0.1.0"
```

Or add it locally during development:

```yaml
dependencies:
  euripedesrocha/esp_memory:
    override_path: ../../path/to/esp_memory
```

## API Overview

### `esp::memory::resource`

`resource` is a `std::pmr::memory_resource` that allocates with Espressif heap
capabilities.

```cpp
#include <memory_resource>
#include <vector>

#include "esp_memory_resource.hpp"

esp::memory::resource mem{
    esp::memory::capabilities::dma | esp::memory::capabilities::internal};

std::pmr::vector<std::byte> buffer{&mem};
buffer.resize(1024);
```

### `esp::memory::accelerator_resource`

`accelerator_resource` is a `resource` with a target-aware minimum alignment
suited for vectorized or accelerator-oriented buffers.

Today the policy is:

- `ESP32-S3`: minimum 16-byte alignment
- `ESP32-P4`: minimum 16-byte alignment
- other targets: `alignof(std::max_align_t)`

The requested alignment from the caller is still honored when it is stronger
than the resource minimum.

```cpp
esp::memory::accelerator_resource mem{
    esp::memory::capabilities::dma | esp::memory::capabilities::internal |
    esp::memory::accelerator_capabilities()};
```

### `esp::memory::accelerator_alignment()`

Use this when you need the same target-aware alignment outside PMR allocation,
for example with static storage, `std::array`, monotonic buffers, or pool
backing storage.

```cpp
#include <array>
#include <cstddef>

#include "esp_memory_resource.hpp"

alignas(esp::memory::accelerator_alignment()) std::array<std::byte, 1024> scratch{};
```

### `esp::memory::block_pool_resource`

`block_pool_resource` is a lock-free, fixed-size `std::pmr::memory_resource`
pool (1 to 32 blocks) that pre-allocates all blocks from an upstream memory
resource during construction and serves checkout/return atomically without
further upstream heap calls.

```cpp
#include "esp_memory_block_pool_resource.hpp"
#include "esp_memory_resource.hpp"

esp::memory::resource dma_mem{
    esp::memory::capabilities::dma | esp::memory::capabilities::internal};

esp::memory::block_pool_resource pool{
    esp::memory::block_size{256},
    esp::memory::number_of_blocks{4},
    dma_mem};
```

When constructed with an `esp::memory::resource&`, block alignment is raised to
at least `source.minimum_alignment()`. Internal pool metadata is allocated from
8-bit internal RAM on ESP-IDF so the pool object itself may live in PSRAM.

## Failure Semantics

Allocation is strict.

- `esp::memory::resource` enforces `bytes > 0` and power-of-two `alignment`
  via C++26 contracts (mirroring ESP-IDF's `heap_caps_aligned_alloc`) and
  throws `std::bad_alloc` if the requested capabilities or alignment cannot be
  satisfied.
- `esp::memory::block_pool_resource` checks constructor arguments,
  deallocation ownership/double-free, and teardown invariants via C++26
  contracts, and invokes its `pool_failure_handler` (default:
  `allocation_failure`, which throws `std::bad_alloc`) on upstream allocation
  failures, exhaustion, or unsupported requests.

## Validation

The repo includes:

- a static-analysis and warning-policy app under [test_apps/verify](test_apps/verify)
- functional tests for real hardware under [test_apps/catch2](test_apps/catch2)

Run the static validation flow with:

```sh
idf.py -C test_apps/verify verify
```

That command runs a GCC `-fanalyzer` + `-Werror` build covering both
`esp_memory_resource.cpp` and `esp_memory_block_pool_resource.hpp`
(`clang-tidy` is skipped while `esp-clang` does not support C++26 `-fcontracts`).

Run the hardware-backed functional tests with:

```sh
pytest test_apps/catch2/pytest_catch2_console.py -v
```

## Example

A simple PMR example is available under [examples/memory_resource](examples/memory_resource).

## Notes

- This component is allocator-focused. It does not provide containers or DSP/ML
  algorithms by itself.
- `accelerator_capabilities()` currently maps to `MALLOC_CAP_SIMD` when the
  target and ESP-IDF expose it.
- The public namespace is `esp::memory`.

## License

See [LICENSE](LICENSE) (Apache-2.0).
