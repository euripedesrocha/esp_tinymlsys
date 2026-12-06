// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <span>
#include <system_error>
#include <type_traits>
#include <utility>
#include <driver/gpio.h>
#include <esp_err.h>
#include "esp_execution.hpp"
#include "esp_execution/ext/async_generator.hpp"
#include "esp_execution/ext/expected.hpp"
#include "esp_execution/ext/io/operations.hpp"
#include "esp_execution/ext/sequence.hpp"
#include "esp_execution/idf/gpio_source.hpp"
#include "esp_execution/idf/i2c_endpoint.hpp"
#include "esp_platform_cpp/i2c.hpp"

// LSM6DS3TR-C datasheet, sections 5.5.6 and 9. FIFO words are read from
// 0x3e/0x3f as individual 16-bit entries; do not assume ordinary register
// auto-increment wraps a long read back to the FIFO data port.
namespace imu_example {
namespace execution = esp::execution;
namespace platform = esp::platform;

inline constexpr std::size_t words_per_sample = 6; // gyro XYZ, then accel XYZ
inline constexpr std::size_t samples_per_batch = 16;
inline constexpr std::size_t watermark_words = samples_per_batch * words_per_sample;
inline constexpr std::size_t batch_bytes = watermark_words * 2;

enum class lsm6ds3_reg : std::uint8_t {
    fifo_ctrl1 = 0x06,
    fifo_ctrl2 = 0x07,
    fifo_ctrl3 = 0x08,
    fifo_ctrl4 = 0x09,
    fifo_ctrl5 = 0x0a,
    int1_ctrl = 0x0d,
    who_am_i = 0x0f,
    ctrl1_xl = 0x10,
    ctrl2_g = 0x11,
    ctrl3_c = 0x12,
    fifo_status1 = 0x3a,
    fifo_data_out_l = 0x3e,
};

enum class lsm6ds3_cfg : std::uint8_t {
    who_am_i = 0x6a,
    int1_disabled = 0x00,
    int1_fifo_threshold = 0x08,               // INT1_FTH (bit 3)
    fifo_mode_bypass = 0x00,                  // FIFO off, resets content/pattern
    fifo_mode_continuous_104hz = 0x20 | 0x06, // ODR_FIFO=104Hz | Continuous
    fifo_decimation_none = 0x08 | 0x01,       // gyro=1x | accel=1x
    fifo_unused_datasets = 0x00,
    ctrl3_bdu_auto_inc = 0x40 | 0x04, // BDU | IF_INC
    odr_104hz_default_scale = 0x40,   // accel ±2g, gyro ±250 dps at 104 Hz
};

template <class Enum>
concept byte_enum =
    std::is_enum_v<Enum> && std::same_as<std::underlying_type_t<Enum>, std::uint8_t>;

constexpr auto as_byte(byte_enum auto value) noexcept -> std::byte {
    return std::byte{std::to_underlying(value)};
}

constexpr auto reg_setting(lsm6ds3_reg reg, std::byte value) noexcept -> std::array<std::byte, 2> {
    return {as_byte(reg), value};
}

constexpr auto reg_setting(lsm6ds3_reg reg, lsm6ds3_cfg value) noexcept
    -> std::array<std::byte, 2> {
    return {as_byte(reg), as_byte(value)};
}

enum class fifo_error : std::uint8_t {
    overrun,
    alignment_lost,
};

inline auto readable_words(std::span<const std::byte, 4> status, std::size_t capacity) noexcept
    -> std::expected<std::size_t, fifo_error> {
    constexpr unsigned fifo_overrun_mask = 0x40U;      // FIFO_STATUS2.OVER_RUN
    constexpr unsigned fifo_diff_high_mask = 0x07U;    // FIFO_STATUS2.DIFF_FIFO[10:8]
    constexpr unsigned fifo_pattern_high_mask = 0x03U; // FIFO_STATUS4.FIFO_PATTERN[9:8]

    const auto high = std::to_integer<unsigned>(status[1]);
    if ((high & fifo_overrun_mask) != 0U) {
        return std::unexpected(fifo_error::overrun);
    }
    const auto pattern = std::to_integer<unsigned>(status[2]) |
                         ((std::to_integer<unsigned>(status[3]) & fifo_pattern_high_mask) << 8U);
    const auto available =
        std::to_integer<unsigned>(status[0]) | ((high & fifo_diff_high_mask) << 8U);
    const auto words = std::min<std::size_t>(available, capacity / 2);
    const auto complete_words = words - (words % words_per_sample);
    // An empty FIFO can expose a stale next-pattern index. Validate alignment
    // only when a complete sample will actually be consumed.
    if (complete_words == 0) {
        return 0;
    }
    if (pattern != 0) {
        return std::unexpected(fifo_error::alignment_lost);
    }
    return complete_words;
}

template <execution::scheduler Destination> class lsm6ds3_fifo {
    template <class... Errors>
    using error_signatures = execution::completion_signatures<
        execution::set_error_t(Errors)..., execution::set_error_t(esp_err_t),
        execution::set_error_t(fifo_error), execution::set_error_t(execution::ext::callback_error),
        execution::set_error_t(std::error_code), execution::set_error_t(std::exception_ptr)>;

    struct task_env {
        using error_types =
            execution::error_types_of_t<decltype(execution::schedule(std::declval<Destination>())),
                                        execution::empty_env, error_signatures>;
    };

public:
    using task_type = execution::task<void, task_env>;
    using batch_stream = execution::ext::async_generator<std::span<const std::byte>, task_env>;

private:
    execution::idf::i2c_endpoint<Destination> endpoint_;
    execution::idf::gpio_interrupt_source<Destination> interrupt_;

    static auto make_device(platform::i2c::master_bus& bus) -> platform::i2c::device {
        return platform::i2c::device{bus,
                                     {
                                         .dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                         .device_address = 0x6a,
                                         .scl_speed_hz = 400'000,
                                         .scl_wait_us = 0,
                                         .flags = {},
                                     }};
    }

    static auto configure_interrupt_pin(gpio_num_t pin) -> gpio_num_t {
        gpio_config_t input{};
        input.pin_bit_mask = 1ULL << pin;
        input.mode = GPIO_MODE_INPUT;
        input.intr_type = GPIO_INTR_DISABLE;
        ESP_ERROR_CHECK(gpio_config(&input));
        return pin;
    }

public:
    lsm6ds3_fifo(platform::i2c::master_bus& bus, gpio_num_t interrupt_pin, Destination destination)
        : endpoint_(make_device(bus), destination),
          interrupt_(configure_interrupt_pin(interrupt_pin), GPIO_INTR_POSEDGE,
                     std::move(destination)) {}

    // Configure sensor registers, arm the host INT1 interrupt, then enable FIFO watermark output.
    auto start() -> task_type {
        static constexpr std::array who_am_i_address{as_byte(lsm6ds3_reg::who_am_i)};
        static constexpr std::array configuration{
            reg_setting(lsm6ds3_reg::int1_ctrl, lsm6ds3_cfg::int1_disabled),
            reg_setting(lsm6ds3_reg::fifo_ctrl5, lsm6ds3_cfg::fifo_mode_bypass),
            reg_setting(lsm6ds3_reg::ctrl3_c, lsm6ds3_cfg::ctrl3_bdu_auto_inc),
            reg_setting(lsm6ds3_reg::ctrl1_xl, lsm6ds3_cfg::odr_104hz_default_scale),
            reg_setting(lsm6ds3_reg::ctrl2_g, lsm6ds3_cfg::odr_104hz_default_scale),
            reg_setting(lsm6ds3_reg::fifo_ctrl1, std::byte{watermark_words & 0xffU}),
            reg_setting(lsm6ds3_reg::fifo_ctrl2, std::byte{(watermark_words >> 8U) & 0x0fU}),
            reg_setting(lsm6ds3_reg::fifo_ctrl3, lsm6ds3_cfg::fifo_decimation_none),
            reg_setting(lsm6ds3_reg::fifo_ctrl4, lsm6ds3_cfg::fifo_unused_datasets),
        };
        static constexpr auto fifo_start =
            reg_setting(lsm6ds3_reg::fifo_ctrl5, lsm6ds3_cfg::fifo_mode_continuous_104hz);
        static constexpr auto interrupt_start =
            reg_setting(lsm6ds3_reg::int1_ctrl, lsm6ds3_cfg::int1_fifo_threshold);

        std::array<std::byte, 1> identity{};
        co_await execution::ext::io::async_query(endpoint_, who_am_i_address, identity);
        if (identity[0] != as_byte(lsm6ds3_cfg::who_am_i)) {
            co_yield execution::with_error(ESP_ERR_INVALID_RESPONSE);
        }
        for (const auto& setting : configuration) {
            co_await execution::ext::io::async_write(endpoint_, setting);
        }
        if (const auto enabled = interrupt_.enable(); !enabled) {
            co_yield execution::with_error(enabled.error());
        }
        co_await execution::ext::io::async_write(endpoint_, fifo_start);
        co_await execution::ext::io::async_write(endpoint_, interrupt_start);
    }

    // Zero-allocation teardown sequence: disable sensor INT1, reset FIFO, disable host interrupt.
    auto stop() {
        static constexpr auto interrupt_stop =
            reg_setting(lsm6ds3_reg::int1_ctrl, lsm6ds3_cfg::int1_disabled);
        static constexpr auto fifo_stop =
            reg_setting(lsm6ds3_reg::fifo_ctrl5, lsm6ds3_cfg::fifo_mode_bypass);
        return execution::ext::sequence(execution::ext::io::async_write(endpoint_, interrupt_stop),
                                        execution::ext::io::async_write(endpoint_, fifo_stop),
                                        execution::just() | execution::then([this]() noexcept {
                                            return interrupt_.disable();
                                        }) | execution::ext::from_expected());
    }

    // Stream complete FIFO batches from one coroutine frame (0 allocations per batch/I2C/IRQ).
    auto batches(std::span<std::byte> buffer) -> batch_stream {
        static constexpr std::array status_address{as_byte(lsm6ds3_reg::fifo_status1)};
        static constexpr std::array data_address{as_byte(lsm6ds3_reg::fifo_data_out_l)};
        std::array<std::byte, 4> status{};

        for (;;) {
            co_await execution::ext::io::async_query(endpoint_, status_address, status);
            const auto words = readable_words(status, buffer.size());
            if (!words) {
                co_yield execution::with_error(words.error());
            }
            if (*words == 0) {
                co_await interrupt_.async_wait();
                continue;
            }
            for (std::size_t word = 0; word < *words; ++word) {
                co_await execution::ext::io::async_query(endpoint_, data_address,
                                                         buffer.subspan(word * 2, 2));
            }
            co_yield std::span<const std::byte>{buffer.first(*words * 2)};
        }
    }
};
} // namespace imu_example
