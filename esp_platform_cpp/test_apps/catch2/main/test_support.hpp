// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <catch2/catch_test_macros.hpp>
#include "esp_platform_cpp/i2c.hpp"

namespace esp_platform_test {
namespace hal = esp::platform::i2c;
using namespace std::chrono_literals;

inline i2c_master_bus_config_t bus_configuration(bool asynchronous = false) {
    i2c_master_bus_config_t config{};
    config.i2c_port = I2C_NUM_0;
#if CONFIG_PLATFORM_TEST_HARDWARE
    config.sda_io_num = GPIO_NUM_5;
    config.scl_io_num = GPIO_NUM_6;
#else
    config.sda_io_num = GPIO_NUM_8;
    config.scl_io_num = GPIO_NUM_18;
#endif
    config.clk_source = I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt = 7;
    config.trans_queue_depth = asynchronous ? 1 : 0;
    config.flags.enable_internal_pullup = true;
    return config;
}

inline i2c_device_config_t device_configuration(std::uint16_t address = 0x42) {
    i2c_device_config_t config{};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = address;
    config.scl_speed_hz = 100'000;
    return config;
}

constexpr std::uint16_t present_address = 0x42;
constexpr std::uint16_t absent_address = 0x43;
constexpr std::array identity_register{std::byte{0x00}};
constexpr std::byte expected_identity{0xA5};
} // namespace esp_platform_test
