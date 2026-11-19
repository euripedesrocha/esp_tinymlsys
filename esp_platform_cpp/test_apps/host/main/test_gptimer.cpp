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

struct captured_isr {
    gptimer_alarm_cb_t callback = nullptr;
    void* context = nullptr;
};

auto register_callbacks(gptimer_handle_t handle, esp_err_t result = ESP_OK,
                        captured_isr* capture = nullptr) {
    return timer.register_callbacks.expect_call(handle, _, _) and
           then::apply_arg<1>([capture](const auto* callbacks) {
               REQUIRE(callbacks != nullptr);
               CHECK(callbacks->on_alarm != nullptr);
               if (capture != nullptr) {
                   capture->callback = callbacks->on_alarm;
               }
           }) and
           then::apply_arg<2>([capture](void* context) {
               if (capture != nullptr) {
                   capture->context = context;
               }
           }) and
           finally::returns(result);
}

void expect_initialization(mimicpp::ScopedSequence& calls, gptimer_handle_t handle,
                           std::uint32_t rate = 1'000'000, captured_isr* capture = nullptr) {
    calls += acquire_timer(handle, rate);
    if (capture != nullptr) {
        calls += register_callbacks(handle, ESP_OK, capture);
    }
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
                    esp_err_t disable_error = ESP_OK, esp_err_t delete_error = ESP_OK,
                    esp_err_t stop_error = ESP_OK) {
    calls += timer.stop.expect_call(handle) and finally::returns(stop_error);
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
        const auto handler = [](gptimer_handle_t, const gptimer_alarm_event_data_t*,
                                void*) noexcept { return false; };
        check_error(
            [&] {
                gptimer owner{gptimer_config_t{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                               .direction = GPTIMER_COUNT_UP,
                                               .resolution_hz = 1'000'000,
                                               .intr_priority = 0,
                                               .flags = {}},
                              handler};
            },
            "gptimer_register_event_callbacks");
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
    esp_err_t stop_error = ESP_OK;
    esp_err_t disable_error = ESP_OK;
    esp_err_t delete_error = ESP_OK;
    SECTION("stop fails and remaining cleanup still runs") { stop_error = ESP_FAIL; }
    SECTION("disable fails and deletion still runs") { disable_error = ESP_FAIL; }
    SECTION("deletion fails") { delete_error = ESP_ERR_INVALID_STATE; }
    int storage{};
    const auto handle = reinterpret_cast<gptimer_handle_t>(&storage);
    mimicpp::ScopedSequence calls;
    expect_initialization(calls, handle);
    expect_cleanup(calls, handle, disable_error, delete_error, stop_error);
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
    CHECK(owner.ticks_for(9'000'000'000s) == 9'000'000'000ULL * rate);
}

TEST_CASE("GPTimer registers the supplied native callback and user context directly",
          "[host][gptimer]") {
    int storage{};
    const auto handle = reinterpret_cast<gptimer_handle_t>(&storage);
    captured_isr isr;
    mimicpp::ScopedSequence calls;
    expect_initialization(calls, handle, 1'000'000, &isr);
    calls += timer.start.expect_call(handle) and finally::returns(ESP_OK);
    expect_cleanup(calls, handle);
    struct callback_state {
        gptimer_handle_t handle;
        unsigned delivered = 0;
    } state{handle};
    const auto handler = +[](gptimer_handle_t timer, const gptimer_alarm_event_data_t* event,
                             void* context) noexcept {
        auto& state = *static_cast<callback_state*>(context);
        CHECK(timer == state.handle);
        CHECK(event->count_value == 42);
        CHECK(event->alarm_value == 40);
        ++state.delivered;
        return true;
    };
    gptimer owner{gptimer_config_t{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                   .direction = GPTIMER_COUNT_UP,
                                   .resolution_hz = 1'000'000,
                                   .intr_priority = 0,
                                   .flags = {}},
                  handler, &state};
    CHECK(isr.callback == handler);
    CHECK(isr.context == &state);
    REQUIRE(owner.start());
    const gptimer_alarm_event_data_t event{.count_value = 42, .alarm_value = 40};
    CHECK(isr.callback(handle, &event, isr.context));
    CHECK(isr.callback(handle, &event, isr.context));
    CHECK(state.delivered == 2);
}
