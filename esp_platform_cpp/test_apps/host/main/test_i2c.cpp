// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <system_error>

#include <catch2/catch_test_macros.hpp>
#include <mimic++/mimic++.hpp>
#include <platform_test/mock_i2c.hpp>

#include "esp_platform_cpp/i2c.hpp"

namespace {
namespace hal = esp::platform::i2c;
namespace finally = mimicpp::finally;
namespace then = mimicpp::then;
using mimicpp::matches::_;
using platform_test::mock::i2c;
using namespace std::chrono_literals;

auto bus_configuration() -> i2c_master_bus_config_t {
    i2c_master_bus_config_t configuration{};
    return configuration;
}

auto device_configuration() -> i2c_device_config_t {
    i2c_device_config_t configuration{};
    configuration.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    configuration.device_address = 0x42;
    configuration.scl_speed_hz = 100'000;
    return configuration;
}

auto acquire_bus(const i2c_master_bus_config_t& configuration, i2c_master_bus_handle_t handle) {
    return i2c.new_bus.expect_call(&configuration, _) and
           then::apply_arg<1>([handle](auto* output) {
               REQUIRE(output != nullptr);
               CHECK(*output == nullptr);
               *output = handle;
           }) and
           finally::returns(ESP_OK);
}

auto acquire_device(i2c_master_bus_handle_t bus, const i2c_device_config_t& configuration,
                    i2c_master_dev_handle_t handle) {
    return i2c.add_device.expect_call(bus, &configuration, _) and
           then::apply_arg<2>([handle](auto* output) {
               REQUIRE(output != nullptr);
               CHECK(*output == nullptr);
               *output = handle;
           }) and
           finally::returns(ESP_OK);
}

void check_error(std::invocable auto&& operation, esp_err_t error, std::string_view native_name) {
    bool caught = false;
    try {
        operation();
    } catch (const std::system_error& exception) {
        caught = true;
        CHECK(exception.code().value() == error);
        CHECK(&exception.code().category() == &esp::platform::idf_category());
        CHECK(exception.code().message() == esp_err_to_name(error));
        CHECK(std::string_view{exception.what()}.find(native_name) != std::string_view::npos);
    }
    REQUIRE(caught);
}
} // namespace

TEST_CASE("I2C acquisition failures release only acquired resources and preserve the error",
          "[host][i2c][resource]") {
    const auto bus_config = bus_configuration();
    const auto device_config = device_configuration();
    int bus_storage{};
    const auto bus_handle = reinterpret_cast<i2c_master_bus_handle_t>(&bus_storage);

    SECTION("bus acquisition has no resource to release") {
        SCOPED_EXP i2c.new_bus.expect_call(&bus_config, _) and finally::returns(ESP_ERR_NO_MEM);
        check_error([&] { hal::master_bus bus{bus_config}; }, ESP_ERR_NO_MEM, "i2c_new_master_bus");
    }
    SECTION("device acquisition releases its already acquired bus") {
        esp_err_t cleanup_result = ESP_OK;
        SECTION("bus cleanup succeeds") {}
        SECTION("bus cleanup failure preserves the primary acquisition error") {
            cleanup_result = ESP_FAIL;
        }
        mimicpp::ScopedSequence calls;
        calls += acquire_bus(bus_config, bus_handle);
        calls += i2c.add_device.expect_call(bus_handle, &device_config, _) and
                 finally::returns(ESP_ERR_NO_MEM);
        calls += i2c.delete_bus.expect_call(bus_handle) and finally::returns(cleanup_result);
        check_error(
            [&] {
                hal::master_bus bus{bus_config};
                hal::device device{bus, device_config};
            },
            ESP_ERR_NO_MEM, "i2c_master_bus_add_device");
    }
}

TEST_CASE("I2C destruction continues from device removal to bus deletion after cleanup errors",
          "[host][i2c][resource]") {
    esp_err_t device_error = ESP_OK;
    esp_err_t bus_error = ESP_OK;
    SECTION("device removal fails") { device_error = ESP_ERR_INVALID_STATE; }
    SECTION("bus deletion fails") { bus_error = ESP_FAIL; }
    const auto bus_config = bus_configuration();
    const auto device_config = device_configuration();
    int bus_storage{}, device_storage{};
    const auto bus_handle = reinterpret_cast<i2c_master_bus_handle_t>(&bus_storage);
    const auto device_handle = reinterpret_cast<i2c_master_dev_handle_t>(&device_storage);
    mimicpp::ScopedSequence calls;
    calls += acquire_bus(bus_config, bus_handle);
    calls += acquire_device(bus_handle, device_config, device_handle);
    calls += i2c.remove_device.expect_call(device_handle) and finally::returns(device_error);
    calls += i2c.delete_bus.expect_call(bus_handle) and finally::returns(bus_error);
    {
        hal::master_bus bus{bus_config};
        hal::device device{bus, device_config};
    }
}

TEST_CASE("I2C transfers forward buffers and timeouts and preserve native results", "[host][i2c]") {
    const auto bus_config = bus_configuration();
    const auto device_config = device_configuration();
    int bus_storage{}, device_storage{};
    const auto bus_handle = reinterpret_cast<i2c_master_bus_handle_t>(&bus_storage);
    const auto device_handle = reinterpret_cast<i2c_master_dev_handle_t>(&device_storage);
    mimicpp::ScopedSequence lifetime;
    lifetime += acquire_bus(bus_config, bus_handle);
    lifetime += acquire_device(bus_handle, device_config, device_handle);
    lifetime += i2c.remove_device.expect_call(device_handle) and finally::returns(ESP_OK);
    lifetime += i2c.delete_bus.expect_call(bus_handle) and finally::returns(ESP_OK);
    hal::master_bus bus{bus_config};
    hal::device device{bus, device_config};
    const std::array command{std::byte{0x10}, std::byte{0xA5}};
    std::array<std::byte, 3> destination{};
    const auto* command_data = reinterpret_cast<const std::uint8_t*>(command.data());
    auto* destination_data = reinterpret_cast<std::uint8_t*>(destination.data());

    SECTION("write") {
        esp_err_t result = ESP_OK;
        SECTION("success") {}
        SECTION("native error") { result = ESP_ERR_TIMEOUT; }
        SCOPED_EXP i2c.transmit.expect_call(device_handle, command_data, command.size(), 17) and
            finally::returns(result);
        const auto written = device.write(command, 17ms);
        CHECK(written.has_value() == (result == ESP_OK));
        if (!written) {
            CHECK(written.error() == result);
        }
    }
    SECTION("read") {
        esp_err_t result = ESP_OK;
        SECTION("success") {}
        SECTION("native error") { result = ESP_ERR_TIMEOUT; }
        SCOPED_EXP i2c.receive.expect_call(device_handle, destination_data, destination.size(),
                                           23) and
            finally::returns(result);
        const auto read = device.read(destination, 23ms);
        CHECK(read.has_value() == (result == ESP_OK));
        if (!read) {
            CHECK(read.error() == result);
        }
    }
    SECTION("transmit and receive") {
        esp_err_t result = ESP_OK;
        SECTION("success") {}
        SECTION("native error") { result = ESP_ERR_TIMEOUT; }
        SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, command_data, command.size(),
                                                    destination_data, destination.size(), 31) and
            finally::returns(result);
        const auto transferred = device.transmit_receive(command, destination, 31ms);
        CHECK(transferred.has_value() == (result == ESP_OK));
        if (!transferred) {
            CHECK(transferred.error() == result);
        }
    }
}
