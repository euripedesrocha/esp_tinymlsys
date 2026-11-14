// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include "esp_platform_cpp/i2c.hpp"
#include "esp_platform_cpp/error.hpp"
#include <contracts>
#include <cstdint>
#include <utility>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace esp::platform::i2c {
namespace {
constexpr auto tag = "platform.i2c";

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

master_bus::master_bus(const i2c_master_bus_config_t& configuration) {
    contract_assert(!xPortInIsrContext());
    i2c_master_bus_handle_t handle = nullptr;
    const auto result = i2c_new_master_bus(&configuration, &handle);
    if (result != ESP_OK) {
        throw std::system_error(make_error_code(result), "i2c_new_master_bus");
    }
    handle_.reset(handle);
}

void master_bus::deleter::operator()(i2c_master_bus_handle_t handle) const noexcept {
    const auto result = i2c_del_master_bus(handle);
    if (result != ESP_OK) {
        ESP_LOGE(tag, "i2c_del_master_bus failed: %s", esp_err_to_name(result));
    }
}

device::device(master_bus& bus, const i2c_device_config_t& configuration) {
    i2c_master_dev_handle_t handle = nullptr;
    const auto result = bus.invoke(i2c_master_bus_add_device, &configuration, &handle);
    if (result != ESP_OK) {
        throw std::system_error(make_error_code(result), "i2c_master_bus_add_device");
    }
    handle_.reset(handle);
}

void device::deleter::operator()(i2c_master_dev_handle_t handle) const noexcept {
    const auto result = i2c_master_bus_rm_device(handle);
    if (result != ESP_OK) {
        ESP_LOGE(tag, "i2c_master_bus_rm_device failed: %s", esp_err_to_name(result));
    }
}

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
