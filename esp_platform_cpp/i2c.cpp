// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include "esp_platform_cpp/i2c.hpp"
#include <contracts>
#include <cstdint>
#include <utility>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace esp::platform::i2c {
namespace {
auto native_timeout(std::chrono::milliseconds timeout) noexcept -> int {
    contract_assert(timeout.count() >= 0 && std::in_range<int>(timeout.count()));
    return static_cast<int>(timeout.count());
}
auto transfer_result(esp_err_t result) noexcept -> std::expected<void, esp_err_t> {
    if (result != ESP_OK) {
        return std::unexpected(result);
    }
    return {};
}
} // namespace

master_bus::master_bus(const i2c_master_bus_config_t& configuration) : base(&configuration) {}

device::device(master_bus& bus, const i2c_device_config_t& configuration)
    : base(bus.invoke([](auto handle) { return handle; }), &configuration) {}

auto device::write(std::span<const std::byte> data,
                   std::chrono::milliseconds timeout) const noexcept
    -> std::expected<void, esp_err_t> {
    contract_assert(!xPortInIsrContext());
    return transfer_result(invoke(i2c_master_transmit,
                                  reinterpret_cast<const std::uint8_t*>(data.data()), data.size(),
                                  native_timeout(timeout)));
}

auto device::read(std::span<std::byte> data, std::chrono::milliseconds timeout) const noexcept
    -> std::expected<void, esp_err_t> {
    contract_assert(!xPortInIsrContext());
    return transfer_result(invoke(i2c_master_receive, reinterpret_cast<std::uint8_t*>(data.data()),
                                  data.size(), native_timeout(timeout)));
}

auto device::transmit_receive(std::span<const std::byte> command, std::span<std::byte> destination,
                              std::chrono::milliseconds timeout) const noexcept
    -> std::expected<void, esp_err_t> {
    contract_assert(!xPortInIsrContext());
    return transfer_result(
        invoke(i2c_master_transmit_receive, reinterpret_cast<const std::uint8_t*>(command.data()),
               command.size(), reinterpret_cast<std::uint8_t*>(destination.data()),
               destination.size(), native_timeout(timeout)));
}
} // namespace esp::platform::i2c
