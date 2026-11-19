// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>

#include <catch2/catch_test_macros.hpp>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esp_freertos_cpp/semaphore.hpp"
#include "esp_platform_cpp/gptimer.hpp"

namespace {
template <class Handler>
bool dispatch_alarm(gptimer_handle_t, const gptimer_alarm_event_data_t* event,
                    void* context) noexcept {
    return (*static_cast<Handler*>(context))(*event);
}

using esp::freertos::binary_semaphore;
using esp::platform::gptimer;
using namespace std::chrono_literals;

// A timeout must not unwind state that a task or ISR may still be using.
void wait_for_completion(binary_semaphore& semaphore) {
    if (!semaphore.try_acquire_for(5s)) {
        std::fputs("Timed out waiting for completion; cannot safely unwind\n", stderr);
        std::abort();
    }
}
} // namespace

TEST_CASE("GPTimer counter access respects its native resolution and limits", "[idf][gptimer]") {
    std::uint32_t rate = 1'000'000;
    SECTION("one microsecond ticks") { rate = 1'000'000; }
    SECTION("half microsecond ticks") { rate = 2'000'000; }
    gptimer timer{{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                   .direction = GPTIMER_COUNT_UP,
                   .resolution_hz = rate,
                   .intr_priority = 0,
                   .flags = {}}};

    REQUIRE(timer.resolution_hz() == rate);
    REQUIRE(timer.set_count(timer.max_count()).has_value());
    const auto maximum = timer.count();
    REQUIRE(maximum.has_value());
    REQUIRE(*maximum == timer.max_count());
    REQUIRE(timer.set_count(0).has_value());
    const auto reset = timer.count();
    REQUIRE(reset.has_value());
    REQUIRE(*reset == 0);
}

TEST_CASE("GPTimer preserves the native counting direction", "[idf][gptimer]") {
    gptimer timer{{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                   .direction = GPTIMER_COUNT_DOWN,
                   .resolution_hz = 1'000'000,
                   .intr_priority = 0,
                   .flags = {}}};
    const auto initial = gptimer::max_count() / 2;
    REQUIRE(timer.set_count(initial).has_value());
    REQUIRE(timer.start().has_value());
    vTaskDelay(TickType_t{1});
    REQUIRE(timer.stop().has_value());
    const auto current = timer.count();
    REQUIRE(current.has_value());
    REQUIRE(*current < initial);
}

TEST_CASE("GPTimer preserves driver alarm configuration errors", "[idf][gptimer][error]") {
    gptimer timer;
    const gptimer_alarm_config_t invalid{
        .alarm_count = 10,
        .reload_count = 10,
        .flags = {.auto_reload_on_alarm = true},
    };
    const auto rejected = timer.set_alarm(invalid);
    REQUIRE_FALSE(rejected.has_value());
    REQUIRE(rejected.error() == ESP_ERR_INVALID_ARG);
    REQUIRE(timer.clear_alarm().has_value());
}

TEST_CASE("GPTimer native teardown precedes release of periodic callback state",
          "[idf][gptimer][handler][teardown]") {
    binary_semaphore done;
    std::atomic_uint calls = 0;
    std::atomic_bool correct_event = true;
    auto handler = [&](const gptimer_alarm_event_data_t& event) noexcept -> bool {
        if (!xPortInIsrContext() || event.alarm_value != 1000) {
            correct_event.store(false);
        }
        if (calls.fetch_add(1) == 0) {
            const auto released = done.release_from_isr();
            contract_assert(released.released);
            return released.task_woken;
        }
        return false;
    };
    {
        gptimer timer{gptimer_config_t{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                       .direction = GPTIMER_COUNT_UP,
                                       .resolution_hz = 1'000'000,
                                       .intr_priority = 0,
                                       .flags = {}},
                      dispatch_alarm<decltype(handler)>, &handler};
        const gptimer_alarm_config_t periodic{
            .alarm_count = 1000, .reload_count = 0, .flags = {.auto_reload_on_alarm = true}};
        REQUIRE(timer.set_alarm(periodic));
        REQUIRE(timer.start());
        wait_for_completion(done);
    }
    const auto calls_at_destruction = calls.load();
    vTaskDelay(TickType_t{2});
    REQUIRE(calls.load() == calls_at_destruction);
    REQUIRE(calls_at_destruction >= 1);
    REQUIRE(correct_event.load());
}

// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <sdkconfig.h>

#if !CONFIG_FREERTOS_UNICORE

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <optional>

#include <catch2/catch_test_macros.hpp>
#include <esp_timer.h>

#include "esp_platform_cpp/gptimer.hpp"

namespace {
using esp::freertos::binary_semaphore;
using esp::platform::gptimer;
using namespace std::chrono_literals;

void release(binary_semaphore& semaphore) noexcept {
    const bool released = semaphore.release();
    contract_assert(released);
}

// Completion can be signaled before its producer stops using borrowed state.
void join_suspended_task(TaskHandle_t task) {
    const auto started = xTaskGetTickCount();
    while (eTaskGetState(task) != eSuspended) {
        if (xTaskGetTickCount() - started >= pdMS_TO_TICKS(5000)) {
            std::abort();
        }
        vTaskDelay(TickType_t{1});
    }
    vTaskDelete(task);
}

constexpr BaseType_t controller_core = 0;
constexpr BaseType_t interrupt_core = 1;
constexpr std::int64_t gate_timeout_us = 100'000;

enum class callback_phase { executing, pending };

// Bounded spins are necessary while the other core's interrupts are held.
// A timeout cannot safely unwind a live ISR or its borrowed test state.
void wait_for_flag(const std::atomic_bool& flag) {
    const auto started = esp_timer_get_time();
    while (!flag.load()) {
        if (esp_timer_get_time() - started >= gate_timeout_us) {
            std::abort();
        }
    }
}

void require_success(std::expected<void, esp_err_t> result) {
    if (!result) {
        std::abort();
    }
}

struct observation {
    bool scenario_ready = false;
    bool teardown_waited = false;
    bool callback_finished_at_return = false;
    bool callback_was_remote_isr = false;
    unsigned callback_calls = 0;
    unsigned calls_after_teardown = 0;
};

struct fixture {
    callback_phase phase;
    binary_semaphore ready{};
    binary_semaphore mask_request{};
    binary_semaphore destroy_request{};
    binary_semaphore destroyed{};
    std::atomic_bool interrupts_masked = false;
    std::atomic_bool callback_entered = false;
    std::atomic_bool callback_finished = false;
    std::atomic_bool gate_open = false;
    std::atomic_bool destroy_called = false;
    std::atomic_bool destroy_returned = false;
    std::atomic_uint calls = 0;
    bool remote_isr = false;
    bool finished_at_return = false;
    portMUX_TYPE interrupt_mask = portMUX_INITIALIZER_UNLOCKED;
    std::optional<gptimer> timer{};

    bool operator()(const gptimer_alarm_event_data_t&) noexcept {
        remote_isr = xPortInIsrContext() && xPortGetCoreID() == interrupt_core;
        calls.fetch_add(1);
        callback_entered.store(true);
        if (phase == callback_phase::executing) {
            wait_for_flag(gate_open);
        }
        callback_finished.store(true);
        return false;
    }
};

void initialize_on_interrupt_core(void* argument) {
    auto& state = *static_cast<fixture*>(argument);
    state.timer.emplace(gptimer_config_t{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                         .direction = GPTIMER_COUNT_UP,
                                         .resolution_hz = 1'000'000,
                                         .intr_priority = 1,
                                         .flags = {}},
                        dispatch_alarm<fixture>, &state);
    release(state.ready);

    if (state.phase == callback_phase::pending) {
        wait_for_completion(state.mask_request);
        portENTER_CRITICAL(&state.interrupt_mask);
        state.interrupts_masked.store(true);
        wait_for_flag(state.gate_open);
        portEXIT_CRITICAL(&state.interrupt_mask);
    }
    vTaskSuspend(nullptr);
}

void destroy_on_controller_core(void* argument) {
    auto& state = *static_cast<fixture*>(argument);
    wait_for_completion(state.destroy_request);
    state.destroy_called.store(true);
    state.timer.reset();
    state.finished_at_return = state.callback_finished.load();
    state.destroy_returned.store(true);
    release(state.destroyed);
    vTaskSuspend(nullptr);
}

auto exercise_remote_teardown(callback_phase phase) -> observation {
    fixture state{.phase = phase};
    TaskHandle_t initializer = nullptr;
    const auto initialized =
        xTaskCreatePinnedToCore(initialize_on_interrupt_core, "timer_irq_setup", 4096, &state,
                                tskIDLE_PRIORITY + 2, &initializer, interrupt_core);
    if (initialized != pdPASS) {
        std::abort();
    }
    wait_for_completion(state.ready);

    TaskHandle_t destroyer = nullptr;
    const auto created =
        xTaskCreatePinnedToCore(destroy_on_controller_core, "timer_teardown", 4096, &state,
                                tskIDLE_PRIORITY + 3, &destroyer, controller_core);
    if (created != pdPASS) {
        std::abort();
    }

    if (phase == callback_phase::pending) {
        release(state.mask_request);
        wait_for_flag(state.interrupts_masked);
    }
    const auto deadline = state.timer->ticks_for(1ms);
    const gptimer_alarm_config_t alarm{.alarm_count = deadline, .reload_count = 0, .flags = {}};
    require_success(state.timer->set_alarm(alarm));
    require_success(state.timer->start());

    observation result{};
    if (phase == callback_phase::executing) {
        wait_for_flag(state.callback_entered);
        result.scenario_ready = !state.callback_finished.load();
    } else {
        const auto started = esp_timer_get_time();
        while (true) {
            const auto count = state.timer->count();
            if (!count) {
                std::abort();
            }
            if (*count >= deadline) {
                break;
            }
            if (esp_timer_get_time() - started >= gate_timeout_us) {
                std::abort();
            }
        }
        // The counter passed an enabled one-shot alarm while its IRQ was masked.
        result.scenario_ready = state.interrupts_masked.load() && !state.callback_entered.load();
    }

    release(state.destroy_request);
    wait_for_flag(state.destroy_called);
    const auto started = esp_timer_get_time();
    while (!state.destroy_returned.load() && eTaskGetState(destroyer) != eBlocked) {
        if (esp_timer_get_time() - started >= gate_timeout_us) {
            std::abort();
        }
    }
    result.teardown_waited = !state.destroy_returned.load() && eTaskGetState(destroyer) == eBlocked;
    state.gate_open.store(true);
    wait_for_completion(state.destroyed);
    join_suspended_task(destroyer);
    join_suspended_task(initializer);

    result.callback_finished_at_return = state.finished_at_return;
    result.callback_was_remote_isr = state.remote_isr;
    result.callback_calls = state.calls.load();
    vTaskDelay(TickType_t{2});
    result.calls_after_teardown = state.calls.load();
    return result;
}

struct controller_state {
    callback_phase phase;
    binary_semaphore& done;
    observation result{};
};

void control_teardown_scenario(void* argument) {
    auto& state = *static_cast<controller_state*>(argument);
    state.result = exercise_remote_teardown(state.phase);
    release(state.done);
    vTaskSuspend(nullptr);
}
} // namespace

TEST_CASE("GPTimer native teardown handles an executing or pending remote interrupt",
          "[idf][gptimer][teardown][multicore]") {
    callback_phase phase = callback_phase::executing;
    SECTION("callback is executing during teardown") { phase = callback_phase::executing; }
    SECTION("interrupt is pending during teardown") { phase = callback_phase::pending; }

    binary_semaphore done;
    controller_state state{.phase = phase, .done = done};
    TaskHandle_t controller = nullptr;
    const auto created =
        xTaskCreatePinnedToCore(control_teardown_scenario, "timer_teardown_control", 8192, &state,
                                tskIDLE_PRIORITY + 2, &controller, controller_core);
    REQUIRE(created == pdPASS);
    wait_for_completion(done);
    join_suspended_task(controller);

    REQUIRE(state.result.scenario_ready);
    REQUIRE(state.result.teardown_waited);
    REQUIRE(state.result.calls_after_teardown == state.result.callback_calls);
    if (phase == callback_phase::executing) {
        REQUIRE(state.result.callback_finished_at_return);
        REQUIRE(state.result.callback_was_remote_isr);
        REQUIRE(state.result.callback_calls == 1);
    } else {
        // Native disabling may suppress a pending alarm instead of delivering it.
        REQUIRE(state.result.callback_calls <= 1);
    }
}

#endif // !CONFIG_FREERTOS_UNICORE
