# esp_contracts

Shared C++26 (`-fcontracts` / `-freflection`) evaluation policy and violation-handling support for ESP-IDF components and applications.

## Requirements

- ESP-IDF `>= 6.0`
- GCC 16 with C++26 contracts and reflection support

## Configuration

Under `Component config -> ESP Contracts` (`idf.py menuconfig`):

- **Default C++26 contract evaluation semantic** (`ESP_CONTRACTS_DEFAULT_SEMANTIC`): sets `-fcontract-evaluation-semantic=` uniformly across all C++ translation units using `esp_contracts` (`enforce`, `quick_enforce`, `observe`, or `ignore`; defaults to `enforce`). Using one semantic avoids mixed-TU COMDAT/ODR mismatches on inline functions and templates.
- **Default violation handler** (`ESP_CONTRACTS_DEFAULT_HANDLER`, default `y`): provides `handle_contract_violation()` backed by `esp::contracts::default_handle_violation()`, which formats and logs structured violation metadata (`kind`, `semantic`, `mode`, `predicate`, `location`, `function`, ISR-safely on ESP targets) and aborts only when `violation.is_terminating()` is true (preserving `observe` mode). Disable this option to supply a custom `handle_contract_violation()` in your application.

## Public Header

- [`include/esp_contracts.hpp`](include/esp_contracts.hpp): `esp::contracts::format_violation()`, `esp::contracts::log_violation()`, `esp::contracts::default_handle_violation()`, `esp::contracts::enum_name()`

## License

See [LICENSE](LICENSE) (Apache-2.0).
