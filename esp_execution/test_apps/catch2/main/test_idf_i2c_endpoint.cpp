// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <catch2/catch_test_macros.hpp>
#include "esp_execution.hpp"
#include "esp_execution/ext/io/operations.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"
#include "esp_execution/idf/i2c_endpoint.hpp"

namespace {
namespace ex = esp::execution;
void query_identity(std::uint16_t address, gpio_num_t sda, gpio_num_t scl, std::byte expected) {
    esp::platform::i2c::master_bus bus{
        {.i2c_port = I2C_NUM_0,
         .sda_io_num = sda,
         .scl_io_num = scl,
         .clk_source = I2C_CLK_SRC_DEFAULT,
         .glitch_ignore_cnt = 7,
         .intr_priority = 0,
         .trans_queue_depth = 1,
         .flags = {.enable_internal_pullup = true, .allow_pd = false}}};
    esp::platform::i2c::device device{bus,
                                      {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                       .device_address = address,
                                       .scl_speed_hz = 400'000,
                                       .scl_wait_us = 0,
                                       .flags = {}}};
    ex::freertos::task_context worker{{.name = "i2c-test", .queue_capacity = 4}};
    ex::idf::i2c_endpoint endpoint{std::move(device), worker.get_scheduler()};
    constexpr std::array command{std::byte{0x0f}};
    std::array<std::byte, 1> reply{};
    bool failed = false;
    bool from_isr = true;
    unsigned completed = 0;
    auto transfer = ex::ext::io::async_query(endpoint, command, reply) | ex::then([&]() noexcept {
                        from_isr = xPortInIsrContext();
                        ++completed;
                    }) |
                    ex::ext::repeat_n(8) | ex::upon_error([&](auto) noexcept { failed = true; });
    REQUIRE(ex::freertos::wait(std::move(transfer)));
    REQUIRE_FALSE(failed);
    REQUIRE_FALSE(from_isr);
    REQUIRE(completed == 8);
    REQUIRE(reply[0] == expected);
}
} // namespace

TEST_CASE("Emulated I2C queries complete once on the selected task", "[.][i2c][device]") {
    query_identity(0x42, GPIO_NUM_8, GPIO_NUM_18, std::byte{0xa5});
}
TEST_CASE("XIAOML I2C queries complete once on the selected task", "[.][i2c][hardware]") {
    query_identity(0x6a, GPIO_NUM_5, GPIO_NUM_6, std::byte{0x6a});
}

TEST_CASE("Async I2C transfers cross the hardware FIFO boundary", "[.][i2c][device]") {
    i2c_master_bus_config_t configuration{};
    configuration.i2c_port = I2C_NUM_0;
    configuration.sda_io_num = GPIO_NUM_8;
    configuration.scl_io_num = GPIO_NUM_18;
    configuration.clk_source = I2C_CLK_SRC_DEFAULT;
    configuration.trans_queue_depth = 1;
    configuration.flags.enable_internal_pullup = true;
    esp::platform::i2c::master_bus bus{configuration};
    i2c_device_config_t peripheral{};
    peripheral.device_address = 0x42;
    peripheral.scl_speed_hz = 100'000;
    esp::platform::i2c::device device{bus, peripheral};
    ex::freertos::task_context worker{{.name = "i2c-fifo-test", .queue_capacity = 4}};
    ex::idf::i2c_endpoint endpoint{std::move(device), worker.get_scheduler()};
    std::array<std::byte, 66> command{};
    command[0] = std::byte{0x40};
    for (std::size_t index = 1; index < command.size(); ++index) {
        command[index] = std::byte(index);
    }
    constexpr std::array address{std::byte{0x40}};
    std::array<std::byte, 65> response{};
    bool failed = false;
    auto work =
        ex::ext::io::async_write(endpoint, command) |
        ex::let_value([&] { return ex::ext::io::async_query(endpoint, address, response); }) |
        ex::upon_error([&](auto) noexcept { failed = true; });
    REQUIRE(ex::freertos::wait(std::move(work)));
    REQUIRE_FALSE(failed);
    REQUIRE(std::equal(response.begin(), response.end(), command.begin() + 1));
}
