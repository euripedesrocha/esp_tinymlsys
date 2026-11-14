// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <chrono>
#include <concepts>
#include <contracts>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <driver/i2c_master.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace esp::platform::i2c {
class master_bus {
public:
    explicit master_bus(const i2c_master_bus_config_t& configuration);
    ~master_bus() noexcept { contract_assert(!xPortInIsrContext()); }
    master_bus(const master_bus&) = delete;
    master_bus& operator=(const master_bus&) = delete;
    master_bus(master_bus&&) = delete;
    master_bus& operator=(master_bus&&) = delete;

    // Immediately calls action(handle, args...). The action borrows the handle;
    // it must preserve ownership; async transfers retain borrowed buffers until completion.
    decltype(auto) invoke(auto&& action, auto&&... args) const noexcept(
        std::is_nothrow_invocable_v<decltype(action), i2c_master_bus_handle_t, decltype(args)...>)
        requires std::invocable<decltype(action), i2c_master_bus_handle_t, decltype(args)...>
    {
        return std::invoke(std::forward<decltype(action)>(action), handle_.get(),
                           std::forward<decltype(args)>(args)...);
    }

private:
    struct deleter {
        void operator()(i2c_master_bus_handle_t handle) const noexcept;
    };
    std::unique_ptr<i2c_master_bus_t, deleter> handle_;
};

class device {
public:
    device(master_bus& bus, const i2c_device_config_t& configuration) pre(!xPortInIsrContext())
        pre(configuration.scl_speed_hz > 0);
    ~device() noexcept { contract_assert(!xPortInIsrContext()); }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    device(device&&) = delete;
    device& operator=(device&&) = delete;

    [[nodiscard]] auto write(std::span<const std::byte> data,
                             std::chrono::milliseconds timeout) const noexcept
        -> std::expected<void, esp_err_t>;
    [[nodiscard]] auto read(std::span<std::byte> data,
                            std::chrono::milliseconds timeout) const noexcept
        -> std::expected<void, esp_err_t>;
    // A repeated START joins write and read; no STOP is inserted between them.
    [[nodiscard]] auto transmit_receive(std::span<const std::byte> command,
                                        std::span<std::byte> destination,
                                        std::chrono::milliseconds timeout) const noexcept
        -> std::expected<void, esp_err_t>;

    // Execution-context requirements belong to the action.
    // Immediately calls action(handle, args...). The action borrows the handle;
    // it must preserve ownership and the lifetime of any buffers borrowed asynchronously.
    decltype(auto) invoke(auto&& action, auto&&... args) const noexcept(
        std::is_nothrow_invocable_v<decltype(action), i2c_master_dev_handle_t, decltype(args)...>)
        requires std::invocable<decltype(action), i2c_master_dev_handle_t, decltype(args)...>
    {
        return std::invoke(std::forward<decltype(action)>(action), handle_.get(),
                           std::forward<decltype(args)>(args)...);
    }

private:
    struct deleter {
        void operator()(i2c_master_dev_handle_t handle) const noexcept;
    };
    std::unique_ptr<i2c_master_dev_t, deleter> handle_;
};
} // namespace esp::platform::i2c
