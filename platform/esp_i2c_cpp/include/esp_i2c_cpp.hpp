// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <chrono>
#include <concepts>
#include <contracts>
#include <cstddef>
#include <expected>
#include <span>
#include <utility>
#include <driver/i2c_master.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esp_platform_cpp/resource.hpp"

namespace esp::platform::i2c {
class master_bus : private resource<i2c_new_master_bus, i2c_del_master_bus> {
    using base = resource<i2c_new_master_bus, i2c_del_master_bus>;

public:
    explicit master_bus(const i2c_master_bus_config_t& configuration) pre(!xPortInIsrContext());

    using base::invoke;
    using base::operator bool;
};

class device : private resource<i2c_master_bus_add_device, i2c_master_bus_rm_device> {
    using base = resource<i2c_master_bus_add_device, i2c_master_bus_rm_device>;

public:
    device(master_bus& bus, const i2c_device_config_t& configuration) pre(!xPortInIsrContext())
        pre(configuration.scl_speed_hz > 0);

    using base::invoke;
    using base::operator bool;

    [[nodiscard]] auto write(std::span<const std::byte> data,
                             std::chrono::milliseconds timeout) const noexcept
        -> std::expected<void, esp_err_t> pre(!xPortInIsrContext())
            pre(timeout >= std::chrono::milliseconds::zero())
                pre(std::in_range<int>(timeout.count()));
    [[nodiscard]] auto read(std::span<std::byte> data,
                            std::chrono::milliseconds timeout) const noexcept
        -> std::expected<void, esp_err_t> pre(!xPortInIsrContext())
            pre(timeout >= std::chrono::milliseconds::zero())
                pre(std::in_range<int>(timeout.count()));
    // A repeated START joins write and read; no STOP is inserted between them.
    [[nodiscard]] auto transmit_receive(std::span<const std::byte> command,
                                        std::span<std::byte> destination,
                                        std::chrono::milliseconds timeout) const noexcept
        -> std::expected<void, esp_err_t> pre(!xPortInIsrContext())
            pre(timeout >= std::chrono::milliseconds::zero())
                pre(std::in_range<int>(timeout.count()));
};
} // namespace esp::platform::i2c
