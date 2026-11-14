// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <span>

#include <catch2/catch_test_macros.hpp>

#include "esp_platform_cpp/i2c.hpp"
#include "hal/i2c_ll.h"
#include "test_support.hpp"

using namespace esp_platform_test;

#if CONFIG_PLATFORM_TEST_EMULATOR
TEST_CASE("Simulated I2C registers survive combined and separate synchronous transfers",
          "[i2c][.][device][hal]") {
    for (unsigned bus_lifetime = 0; bus_lifetime != 2; ++bus_lifetime) {
        hal::master_bus bus{bus_configuration(false)};
        for (unsigned device_lifetime = 0; device_lifetime != 2; ++device_lifetime) {
            CAPTURE(bus_lifetime, device_lifetime);
            hal::device device{bus, device_configuration()};
            REQUIRE(bus.invoke(i2c_master_probe, present_address, 100) == ESP_OK);
            std::array<std::byte, 1> reply{};
            REQUIRE(device.transmit_receive(identity_register, reply, 100ms));
            REQUIRE(reply[0] == expected_identity);

            reply.fill(std::byte{0});
            REQUIRE(device.write(identity_register, 100ms));
            REQUIRE(device.read(reply, 100ms));
            REQUIRE(reply[0] == expected_identity);
        }
    }
}

TEST_CASE("Synchronous I2C NACK errors preserve subsequent transfers", "[i2c][.][device][hal]") {
    hal::master_bus bus{bus_configuration(false)};
    hal::device present{bus, device_configuration()};
    hal::device absent{bus, device_configuration(absent_address)};
    REQUIRE(bus.invoke(i2c_master_probe, absent_address, 100) == ESP_ERR_NOT_FOUND);
    std::array<std::byte, 1> reply{};

    std::expected<void, esp_err_t> transfer;
    const auto started = xTaskGetTickCount();
    SECTION("write to an absent device") { transfer = absent.write(identity_register, 100ms); }
    SECTION("read from an absent device") { transfer = absent.read(reply, 100ms); }
    SECTION("combined write/read to an absent device") {
        transfer = absent.transmit_receive(identity_register, reply, 100ms);
    }

    REQUIRE_FALSE(transfer);
    REQUIRE(transfer.error() == ESP_ERR_INVALID_RESPONSE);
    REQUIRE(xTaskGetTickCount() - started < pdMS_TO_TICKS(500));

    REQUIRE(present.transmit_receive(identity_register, reply, 100ms));
    REQUIRE(reply[0] == expected_identity);
}

TEST_CASE("HAL I2C payloads cross multiple FIFO refill and drain boundaries",
          "[i2c][.][device][hal]") {
    constexpr std::size_t first_register = 0x20;
    constexpr std::size_t transfer_size = (2 * I2C_LL_FIFO_LEN) + 1;
    static_assert(first_register + transfer_size < 256);

    std::array<std::byte, transfer_size + 1> write_request{};
    write_request[0] = static_cast<std::byte>(first_register);
    for (std::size_t index = 1; index != write_request.size(); ++index) {
        write_request[index] = static_cast<std::byte>(index);
    }
    const auto expected_data = std::span{write_request}.subspan(1);
    constexpr std::array register_pointer{static_cast<std::byte>(first_register)};
    std::array<std::byte, transfer_size> reply{};

    hal::master_bus bus{bus_configuration(false)};
    hal::device device{bus, device_configuration()};
    REQUIRE(device.write(write_request, 100ms));
    REQUIRE(device.transmit_receive(register_pointer, reply, 100ms));
    REQUIRE(std::ranges::equal(reply, expected_data));
}

#endif

#if CONFIG_PLATFORM_TEST_HARDWARE
TEST_CASE("XIAOML sensor responds across synchronous device and bus lifetimes",
          "[i2c][.][hardware][hal]") {
    constexpr std::array command{std::byte{0x0F}};
    const auto check_identity = [&](hal::master_bus& bus) {
        hal::device sensor{bus, device_configuration(0x6A)};
        std::array<std::byte, 1> reply{};
        REQUIRE(bus.invoke(i2c_master_probe, 0x6A, 100) == ESP_OK);
        REQUIRE(sensor.transmit_receive(command, reply, 100ms));
        REQUIRE(reply[0] == std::byte{0x6A});
    };

    SECTION("a device can be removed and recreated on the same bus") {
        hal::master_bus bus{bus_configuration(false)};
        check_identity(bus);
        check_identity(bus);
    }

    SECTION("a bus can be deleted and recreated on the same controller") {
        {
            hal::master_bus bus{bus_configuration(false)};
            check_identity(bus);
        }
        {
            hal::master_bus bus{bus_configuration(false)};
            check_identity(bus);
        }
    }
}

#endif
