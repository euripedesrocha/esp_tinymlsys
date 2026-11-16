// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <cstdint>
#include <functional>
#include <string_view>
#include <system_error>

#include <catch2/catch_test_macros.hpp>
#include <mimic++/mimic++.hpp>
#include <platform_test/mock_gptimer.hpp>

#include "esp_platform_cpp/gptimer.hpp"

namespace {
namespace finally = mimicpp::finally;
namespace then = mimicpp::then;
using esp::platform::gptimer;
using mimicpp::matches::_;
using platform_test::mock::timer;
using namespace std::chrono_literals;

auto acquire_timer(gptimer_handle_t handle, std::uint32_t rate = 1'000'000) {
    return timer.new_timer.expect_call(_, _) and
           then::apply_arg<0>([rate](const auto* configuration) {
               REQUIRE(configuration != nullptr);
               CHECK(configuration->clk_src == GPTIMER_CLK_SRC_DEFAULT);
               CHECK(configuration->direction == GPTIMER_COUNT_UP);
               CHECK(configuration->resolution_hz == rate);
               CHECK(configuration->intr_priority == 0);
           }) and
           then::apply_arg<1>([handle](auto* output) {
               REQUIRE(output != nullptr);
               CHECK(*output == nullptr);
               *output = handle;
           }) and
           finally::returns(ESP_OK);
}

auto register_callbacks(gptimer_handle_t handle, esp_err_t result = ESP_OK) {
    return timer.register_callbacks.expect_call(handle, _, _) and
           then::apply_arg<1>([](const auto* callbacks) {
               REQUIRE(callbacks != nullptr);
               CHECK(callbacks->on_alarm != nullptr);
           }) and
           then::apply_arg<2>([](void* context) { CHECK(context != nullptr); }) and
           finally::returns(result);
}

void expect_initialization(mimicpp::ScopedSequence& calls, gptimer_handle_t handle,
                           std::uint32_t rate = 1'000'000) {
    calls += acquire_timer(handle, rate);
    calls += register_callbacks(handle);
    calls += timer.get_resolution.expect_call(handle, _) and
             then::apply_arg<1>([rate](auto* output) {
                 REQUIRE(output != nullptr);
                 CHECK(*output == 0);
                 *output = rate;
             }) and
             finally::returns(ESP_OK);
    calls += timer.enable.expect_call(handle) and finally::returns(ESP_OK);
}

void expect_cleanup(mimicpp::ScopedSequence& calls, gptimer_handle_t handle,
                    esp_err_t disable_error = ESP_OK, esp_err_t delete_error = ESP_OK) {
    calls += timer.stop.expect_call(handle) and finally::returns(ESP_OK);
    calls += timer.disable.expect_call(handle) and finally::returns(disable_error);
    calls += timer.delete_timer.expect_call(handle) and finally::returns(delete_error);
}

void check_error(std::invocable auto&& operation, std::string_view native_name) {
    bool caught = false;
    try {
        operation();
    } catch (const std::system_error& exception) {
        caught = true;
        CHECK(exception.code().value() == ESP_ERR_NO_MEM);
        CHECK(&exception.code().category() == &esp::platform::idf_category());
        CHECK(exception.code().message() == esp_err_to_name(ESP_ERR_NO_MEM));
        CHECK(std::string_view{exception.what()}.find(native_name) != std::string_view::npos);
    }
    REQUIRE(caught);
}
} // namespace

TEST_CASE("GPTimer acquisition failures identify the operation and release acquired handles",
          "[host][gptimer][resource]") {
    SECTION("allocation failure has no handle to delete") {
        SCOPED_EXP timer.new_timer.expect_call(_, _) and finally::returns(ESP_ERR_NO_MEM);
        check_error([] { gptimer owner; }, "gptimer_new_timer");
    }
    SECTION("callback registration failure deletes the acquired handle") {
        int storage{};
        const auto handle = reinterpret_cast<gptimer_handle_t>(&storage);
        mimicpp::ScopedSequence calls;
        calls += acquire_timer(handle);
        calls += register_callbacks(handle, ESP_ERR_NO_MEM);
        calls += timer.delete_timer.expect_call(handle) and finally::returns(ESP_OK);
        check_error([] { gptimer owner; }, "gptimer_register_event_callbacks");
    }
}

TEST_CASE("GPTimer destruction stops then disables then deletes its handle",
          "[host][gptimer][resource]") {
    int storage{};
    const auto handle = reinterpret_cast<gptimer_handle_t>(&storage);
    mimicpp::ScopedSequence calls;
    expect_initialization(calls, handle);
    expect_cleanup(calls, handle);
    {
        gptimer owner;
        CHECK(owner.resolution_hz() == 1'000'000);
    }
}

TEST_CASE("GPTimer cleanup errors preserve the exception already unwinding",
          "[host][gptimer][resource]") {
    esp_err_t disable_error = ESP_OK;
    esp_err_t delete_error = ESP_OK;
    SECTION("disable fails and deletion still runs") { disable_error = ESP_FAIL; }
    SECTION("deletion fails") { delete_error = ESP_ERR_INVALID_STATE; }
    int storage{};
    const auto handle = reinterpret_cast<gptimer_handle_t>(&storage);
    mimicpp::ScopedSequence calls;
    expect_initialization(calls, handle);
    expect_cleanup(calls, handle, disable_error, delete_error);
    struct scope_failure {};
    REQUIRE_THROWS_AS(
        [&] {
            gptimer owner;
            throw scope_failure{};
        }(),
        scope_failure);
}

TEST_CASE("GPTimer rounds positive durations up at its native resolution", "[host][gptimer]") {
    std::uint32_t rate = 1'000'000;
    SECTION("one microsecond ticks") { rate = 1'000'000; }
    SECTION("half microsecond ticks") { rate = 2'000'000; }
    int storage{};
    const auto handle = reinterpret_cast<gptimer_handle_t>(&storage);
    mimicpp::ScopedSequence calls;
    expect_initialization(calls, handle, rate);
    expect_cleanup(calls, handle);
    gptimer owner{{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                   .direction = GPTIMER_COUNT_UP,
                   .resolution_hz = rate,
                   .intr_priority = 0,
                   .flags = {}}};
    const auto tick = std::chrono::nanoseconds{1'000'000'000 / rate};
    CHECK(owner.resolution_hz() == rate);
    CHECK(owner.ticks_for(0ns) == 0);
    CHECK(owner.ticks_for(1ns) == 1);
    CHECK(owner.ticks_for(tick) == 1);
    CHECK(owner.ticks_for(tick + 1ns) == 2);
    CHECK(owner.ticks_for(1ms) == rate / 1000);
    CHECK(owner.ticks_for(1s + 1ns) == rate + 1);
}
