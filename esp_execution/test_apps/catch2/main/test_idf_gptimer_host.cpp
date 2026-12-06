// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <cstdlib>
#include <exception>
#include <variant>
#include <catch2/catch_test_macros.hpp>
#include <mimic++/mimic++.hpp>
#include <platform_test/mock_gptimer.hpp>
#include "esp_execution/freertos/wait.hpp"
#include "esp_execution/idf/gptimer_sender.hpp"
#include "esp_execution/idf/periodic_timer_source.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_execution/then.hpp"
#include "esp_execution_test/expect.hpp"

namespace {
namespace ex = esp::execution;
namespace finally = mimicpp::finally;
namespace then = mimicpp::then;
using mimicpp::matches::_;
using platform_test::mock::timer;
using namespace std::chrono_literals;
using namespace esp_execution_test;

struct timer_fixture {
    int storage{};
    gptimer_handle_t handle = reinterpret_cast<gptimer_handle_t>(&storage);
    const gptimer_config_t configuration{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                         .direction = GPTIMER_COUNT_UP,
                                         .resolution_hz = 2'000'000,
                                         .intr_priority = 0,
                                         .flags = {}};
    gptimer_event_callbacks_t callbacks{};
    void* context = nullptr;
    mimicpp::ScopedSequence calls;

    void expect_creation() {
        calls += timer.new_timer.expect_call(_, _) and
                 then::apply_arg<0>([this](const auto* config) {
                     CHECK(config->resolution_hz == configuration.resolution_hz);
                     CHECK(config->direction == configuration.direction);
                 }) and
                 then::apply_arg<1>([this](auto* output) { *output = handle; }) and
                 finally::returns(ESP_OK);
        calls += timer.register_callbacks.expect_call(handle, _, _) and
                 then::apply_arg<1>([this](const auto* value) { callbacks = *value; }) and
                 then::apply_arg<2>([this](void* value) { context = value; }) and
                 finally::returns(ESP_OK);
        calls +=
            timer.get_resolution.expect_call(handle, _) and
            then::apply_arg<1>([this](auto* value) { *value = configuration.resolution_hz; }) and
            finally::returns(ESP_OK);
        calls += timer.enable.expect_call(handle) and finally::returns(ESP_OK);
    }

    void expect_counter_reset() {
        calls += timer.set_count.expect_call(handle, 0) and finally::returns(ESP_OK);
    }

    void expect_alarm(std::uint64_t value) {
        calls += timer.set_alarm.expect_call(handle, _) and
                 then::apply_arg<1>([value](const auto* alarm) {
                     REQUIRE(alarm != nullptr);
                     CHECK(alarm->alarm_count == value);
                     CHECK_FALSE(alarm->flags.auto_reload_on_alarm);
                 }) and
                 finally::returns(ESP_OK);
    }

    void expect_stop(esp_err_t result = ESP_OK) {
        calls += timer.stop.expect_call(handle) and finally::returns(result);
    }

    void expect_shot(std::uint64_t ticks) {
        expect_counter_reset();
        expect_alarm(ticks);
        calls += timer.start.expect_call(handle) and finally::returns(ESP_OK);
    }

    void expect_timer_disposal() {
        expect_stop();
        calls += timer.disable.expect_call(handle) and finally::returns(ESP_OK);
        calls += timer.delete_timer.expect_call(handle) and finally::returns(ESP_OK);
    }

    void publish(std::uint64_t count) {
        gptimer_alarm_event_data_t event{};
        event.count_value = count;
        REQUIRE(callbacks.on_alarm != nullptr);
        REQUIRE(context != nullptr);
        callbacks.on_alarm(handle, &event, context);
    }
};
} // namespace

TEST_CASE("Periodic source owns a stable timer through explicit unique ownership and repeated "
          "waits",
          "[host][gptimer][periodic]") {
    timer_fixture fixture;
    fixture.expect_creation();
    fixture.expect_counter_reset();
    fixture.calls += timer.set_alarm.expect_call(fixture.handle, _) and
                     then::apply_arg<1>([](const auto* alarm) {
                         CHECK(alarm->alarm_count == 200'000);
                         CHECK(alarm->reload_count == 0);
                         CHECK(alarm->flags.auto_reload_on_alarm);
                     }) and
                     finally::returns(ESP_OK);
    fixture.calls += timer.start.expect_call(fixture.handle) and finally::returns(ESP_OK);
    // Native timer teardown runs before the source's latch is released.
    fixture.expect_timer_disposal();

    auto source = std::make_unique<ex::idf::periodic_timer_source<ex::inline_scheduler>>(
        fixture.configuration, 100ms, ex::inline_scheduler{});
    auto moved = std::move(source);
    fixture.publish(11);
    expect_value(moved->async_wait(), std::uint64_t{11});

    auto second =
        connect_capture<std::uint64_t, ex::freertos::isr_latch_error>(moved->async_wait());
    second.start();
    REQUIRE_FALSE(second.done());
    fixture.publish(22);
    REQUIRE(second.value() == 22);
    moved.reset();
}

TEST_CASE("Periodic source construction failures release only acquired timer resources",
          "[host][gptimer][periodic][faults]") {
    timer_fixture fixture;
    SECTION("timer allocation fails") {
        fixture.calls += timer.new_timer.expect_call(_, _) and finally::returns(ESP_ERR_NO_MEM);
        REQUIRE_THROWS_AS(
            (ex::idf::periodic_timer_source{fixture.configuration, 100ms, ex::inline_scheduler{}}),
            std::system_error);
    }
    SECTION("alarm setup fails after native timer creation") {
        fixture.expect_creation();
        fixture.expect_counter_reset();
        fixture.calls +=
            timer.set_alarm.expect_call(fixture.handle, _) and finally::returns(ESP_FAIL);
        fixture.expect_timer_disposal();
        REQUIRE_THROWS_AS(
            (ex::idf::periodic_timer_source{fixture.configuration, 100ms, ex::inline_scheduler{}}),
            std::system_error);
    }
}

namespace {
struct alarm_result {
    unsigned values = 0;
    TaskHandle_t task = nullptr;
    std::variant<std::monostate, esp_err_t, ex::idf::gptimer_alarm_error,
                 ex::freertos::schedule_error>
        error;
};

struct alarm_receiver {
    using receiver_concept = ex::receiver_tag;
    alarm_result& result;
    void set_value() && noexcept {
        result.task = xTaskGetCurrentTaskHandle();
        ++result.values;
    }
    void set_error(esp_err_t error) && noexcept { result.error = error; }
    void set_error(ex::idf::gptimer_alarm_error error) && noexcept { result.error = error; }
    void set_error(ex::freertos::schedule_error error) && noexcept { result.error = error; }
    void set_stopped() && noexcept { std::abort(); }
};

void wait_for_worker(ex::freertos::task_context& worker) {
    auto barrier = ex::schedule(worker.get_scheduler()) |
                   ex::upon_error([](ex::freertos::schedule_error) noexcept { std::abort(); });
    REQUIRE(ex::freertos::wait(barrier).has_value());
}
} // namespace

TEST_CASE("GPTimer worker serializes successive alarms and rejects overlap",
          "[host][gptimer][oneshot]") {
    timer_fixture fixture;
    fixture.expect_creation();
    fixture.expect_shot(2);
    fixture.expect_stop();
    fixture.expect_shot(1);
    fixture.expect_stop();
    fixture.expect_timer_disposal();

    ex::freertos::task_context worker{{.name = "timer_host"}};
    ex::idf::gptimer_source source{worker, fixture.configuration};
    alarm_result accepted;
    alarm_result rejected;
    auto first = ex::connect(source.after(1ns), alarm_receiver{accepted});
    auto overlapping = ex::connect(source.after(1ns), alarm_receiver{rejected});

    ex::start(first);
    ex::start(overlapping);
    wait_for_worker(worker);
    REQUIRE(std::get<ex::idf::gptimer_alarm_error>(rejected.error) ==
            ex::idf::gptimer_alarm_error::busy);
    CHECK(accepted.values == 0);

    fixture.publish(2);
    wait_for_worker(worker);
    CHECK(accepted.values == 1);
    CHECK(accepted.task != nullptr);
    CHECK(accepted.task != xTaskGetCurrentTaskHandle());

    auto next = ex::connect(source.after(0ns), alarm_receiver{accepted});
    ex::start(next);
    wait_for_worker(worker);
    fixture.publish(1);
    wait_for_worker(worker);
    CHECK(accepted.values == 2);
    CHECK(std::holds_alternative<std::monostate>(accepted.error));
}

TEST_CASE("GPTimer alarm posted during native start completes after arming",
          "[host][gptimer][oneshot]") {
    timer_fixture fixture;
    alarm_result result;
    fixture.expect_creation();
    fixture.expect_counter_reset();
    fixture.expect_alarm(1);
    fixture.calls += timer.start.expect_call(fixture.handle) and then::apply_arg<0>([&](auto) {
                         fixture.publish(1);
                         CHECK(result.values == 0);
                     }) and
                     finally::returns(ESP_OK);
    fixture.expect_stop();
    fixture.expect_timer_disposal();

    ex::freertos::task_context worker{{.name = "timer_host"}};
    ex::idf::gptimer_source source{worker, fixture.configuration};
    auto operation = ex::connect(source.after(0ns), alarm_receiver{result});
    ex::start(operation);
    wait_for_worker(worker); // Native start has returned.
    wait_for_worker(worker); // Any notification posted during start has been consumed.
    CHECK(result.values == 1);
}

TEST_CASE("GPTimer worker releases an alarm request after setup failure",
          "[host][gptimer][oneshot][faults]") {
    timer_fixture fixture;
    fixture.expect_creation();
    SECTION("counter reset fails") {
        fixture.calls +=
            timer.set_count.expect_call(fixture.handle, 0) and finally::returns(ESP_FAIL);
    }
    SECTION("alarm configuration fails") {
        fixture.expect_counter_reset();
        fixture.calls +=
            timer.set_alarm.expect_call(fixture.handle, _) and finally::returns(ESP_FAIL);
    }
    SECTION("timer start fails") {
        fixture.expect_counter_reset();
        fixture.expect_alarm(1);
        fixture.calls += timer.start.expect_call(fixture.handle) and finally::returns(ESP_FAIL);
    }
    fixture.expect_shot(1);
    fixture.expect_stop();
    fixture.expect_timer_disposal();

    ex::freertos::task_context worker{{.name = "timer_host"}};
    ex::idf::gptimer_source source{worker, fixture.configuration};
    alarm_result rejected;
    auto failed = ex::connect(source.after(0ns), alarm_receiver{rejected});
    ex::start(failed);
    wait_for_worker(worker);
    REQUIRE(std::get<esp_err_t>(rejected.error) == ESP_FAIL);

    alarm_result accepted;
    auto next = ex::connect(source.after(0ns), alarm_receiver{accepted});
    ex::start(next);
    wait_for_worker(worker);
    fixture.publish(1);
    wait_for_worker(worker);
    CHECK(accepted.values == 1);
    CHECK(rejected.values == 0);
}

TEST_CASE("GPTimer worker reports a stop failure and avoids rearming the timer",
          "[host][gptimer][oneshot][faults]") {
    timer_fixture fixture;
    fixture.expect_creation();
    fixture.expect_shot(1);
    fixture.expect_stop(ESP_FAIL);
    fixture.expect_timer_disposal();

    ex::freertos::task_context worker{{.name = "timer_host"}};
    ex::idf::gptimer_source source{worker, fixture.configuration};
    alarm_result result;
    auto operation = ex::connect(source.after(0ns), alarm_receiver{result});
    ex::start(operation);
    wait_for_worker(worker);
    fixture.publish(1);
    wait_for_worker(worker);
    REQUIRE(std::get<esp_err_t>(result.error) == ESP_FAIL);
    CHECK(result.values == 0);

    alarm_result retry;
    auto next = ex::connect(source.after(0ns), alarm_receiver{retry});
    ex::start(next);
    wait_for_worker(worker);
    CHECK(std::get<esp_err_t>(retry.error) == ESP_FAIL);
}
