// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <limits>
#include <new>

#include <catch2/catch_test_macros.hpp>
#include <esp_timer.h>

#include "esp_execution.hpp"
#include "esp_execution/idf/gptimer_sender.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_freertos_cpp_test/support.hpp"

namespace {
namespace execution = esp::execution;
using esp::freertos::binary_semaphore;
using esp::platform::gptimer;
using esp_freertos_cpp_test::notify_completion;
using esp_freertos_cpp_test::wait_for_completion;
using execution::freertos::task_context;
using execution::idf::gptimer_alarm_error;
using execution::idf::gptimer_source;
using namespace std::chrono_literals;

struct completion {
    binary_semaphore& done;
    std::atomic_int values = 0;
    std::atomic_int errors = 0;
    std::atomic_bool from_isr = false;
    std::atomic<TaskHandle_t> task = nullptr;
    std::atomic<std::int64_t> completed_at = 0;
};

struct receiver {
    using receiver_concept = execution::receiver_tag;
    completion& result;

    void set_value() && noexcept {
        result.completed_at.store(esp_timer_get_time());
        result.from_isr.store(xPortInIsrContext());
        result.task.store(xTaskGetCurrentTaskHandle());
        result.values.fetch_add(1);
        notify_completion(result.done);
    }

    void set_error(gptimer_alarm_error) && noexcept {
        result.errors.fetch_add(1);
        notify_completion(result.done);
    }

    void set_stopped() && noexcept { std::abort(); }
    void set_error(std::exception_ptr) && noexcept { std::abort(); }
    void set_error(execution::freertos::schedule_error) && noexcept { std::abort(); }
    void set_error(esp_err_t) && noexcept {
        result.from_isr.store(xPortInIsrContext());
        result.errors.fetch_add(1);
        notify_completion(result.done);
    }
};

auto worker_task(task_context& worker) -> TaskHandle_t {
    binary_semaphore done;
    completion warmup{.done = done};
    auto operation =
        execution::connect(execution::schedule(worker.get_scheduler()), receiver{warmup});
    execution::start(operation);
    wait_for_completion(done);
    return warmup.task.load();
}

} // namespace

TEST_CASE("GPTimer scheduling is lazy, starts before its alarm, and completes once on the worker",
          "[idf][gptimer][scheduler]") {
    constexpr auto delay = 20ms;
    binary_semaphore done;
    completion result{.done = done};
    task_context worker{{.name = "timer_test", .queue_capacity = 4}};
    const auto expected_task = worker_task(worker);
    gptimer_source context{worker,
                           {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                            .direction = GPTIMER_COUNT_UP,
                            .resolution_hz = 1'000'000,
                            .intr_priority = 0,
                            .flags = {}}};
    auto work = context.after(delay);
    auto operation = execution::connect(work, receiver{result});
    vTaskDelay(TickType_t{2});
    REQUIRE(result.values.load() == 0);
    REQUIRE(result.errors.load() == 0);
    const auto started = esp_timer_get_time();
    execution::start(operation);
    wait_for_completion(done);
    REQUIRE(result.completed_at.load() - started >=
            std::chrono::duration_cast<std::chrono::microseconds>(delay).count());
    REQUIRE(result.values.load() == 1);
    REQUIRE(result.errors.load() == 0);
    REQUIRE(result.task.load() == expected_task);
    REQUIRE_FALSE(result.from_isr.load());
    REQUIRE_FALSE(done.try_acquire_for(30ms));
    REQUIRE(result.values.load() == 1);
    REQUIRE(result.errors.load() == 0);
    REQUIRE(result.task.load() == expected_task);
}

TEST_CASE("GPTimer immediate and successive schedules use the same context",
          "[idf][gptimer][scheduler]") {
    binary_semaphore done;
    completion result{.done = done};
    task_context worker{{.name = "timer_test", .queue_capacity = 4}};
    const auto expected_task = worker_task(worker);
    gptimer_source context{worker,
                           {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                            .direction = GPTIMER_COUNT_UP,
                            .resolution_hz = 1'000'000,
                            .intr_priority = 0,
                            .flags = {}}};
    auto first = execution::connect(context.after(0ns), receiver{result});
    execution::start(first);
    wait_for_completion(done);
    auto second = execution::connect(context.after(-1ms), receiver{result});
    execution::start(second);
    wait_for_completion(done);
    auto third = execution::connect(context.after(1ns), receiver{result});
    execution::start(third);
    wait_for_completion(done);
    REQUIRE(result.task.load() == expected_task);
    REQUIRE(result.values.load() == 3);
    REQUIRE(result.errors.load() == 0);
    REQUIRE_FALSE(result.from_isr.load());
}

TEST_CASE("GPTimer relative deadlines account for fractional counter ticks",
          "[idf][gptimer][scheduler]") {
    binary_semaphore done;
    completion result{.done = done};
    task_context worker{{.name = "timer_test", .queue_capacity = 4}};
    const auto expected_task = worker_task(worker);
    gptimer_source context{worker,
                           {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                            .direction = GPTIMER_COUNT_UP,
                            .resolution_hz = 2000,
                            .intr_priority = 0,
                            .flags = {}}};
    auto shortest = std::numeric_limits<std::int64_t>::max();
    for (int iteration = 0; iteration < 16; ++iteration) {
        auto operation = execution::connect(context.after(500us), receiver{result});
        const auto started = esp_timer_get_time();
        execution::start(operation);
        wait_for_completion(done);
        shortest = std::min(shortest, result.completed_at.load() - started);
    }
    REQUIRE(shortest >= 500);
    REQUIRE(result.task.load() == expected_task);
    REQUIRE(result.values.load() == 16);
    REQUIRE(result.errors.load() == 0);
}

TEST_CASE("GPTimer busy rejection preserves the accepted deadline", "[idf][gptimer][scheduler]") {
    binary_semaphore done;
    completion result{.done = done};
    task_context worker{{.name = "timer_test", .queue_capacity = 4}};
    const auto expected_task = worker_task(worker);
    gptimer_source context{worker,
                           {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                            .direction = GPTIMER_COUNT_UP,
                            .resolution_hz = 1'000'000,
                            .intr_priority = 0,
                            .flags = {}}};
    auto accepted = execution::connect(context.after(20ms), receiver{result});
    struct rejection_receiver {
        using receiver_concept = execution::receiver_tag;
        bool& rejected;
        binary_semaphore& done;
        void set_value() && noexcept { std::abort(); }
        void set_stopped() && noexcept { std::abort(); }
        void set_error(std::exception_ptr) && noexcept { std::abort(); }
        void set_error(execution::freertos::schedule_error) && noexcept { std::abort(); }
        void set_error(esp_err_t) && noexcept { std::abort(); }
        void set_error(gptimer_alarm_error error) && noexcept {
            rejected = error == gptimer_alarm_error::busy && !xPortInIsrContext();
            notify_completion(done);
        }
    };
    binary_semaphore rejected_done;
    bool rejected = false;
    auto second =
        execution::connect(context.after(0ns), rejection_receiver{rejected, rejected_done});
    execution::start(accepted);
    execution::start(second);
    wait_for_completion(rejected_done);
    const auto busy_rejected = rejected;
    wait_for_completion(done);
    REQUIRE(busy_rejected);
    REQUIRE(result.values.load() == 1);
    REQUIRE(result.errors.load() == 0);
    REQUIRE(result.task.load() == expected_task);
}

TEST_CASE("GPTimer rejects an unrepresentable deadline and remains reusable",
          "[idf][gptimer][scheduler]") {
    // A 64-bit counter covers every nanosecond duration at this resolution.
    if (gptimer::max_count() == std::numeric_limits<std::uint64_t>::max()) {
        return;
    }
    binary_semaphore done;
    completion result{.done = done};
    task_context worker{{.name = "timer_test", .queue_capacity = 4}};
    const auto expected_task = worker_task(worker);
    gptimer_source context{worker,
                           {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                            .direction = GPTIMER_COUNT_UP,
                            .resolution_hz = 2'000'000,
                            .intr_priority = 0,
                            .flags = {}}};
    struct range_receiver {
        using receiver_concept = execution::receiver_tag;
        bool& rejected;
        binary_semaphore& done;
        void set_value() && noexcept { std::abort(); }
        void set_stopped() && noexcept { std::abort(); }
        void set_error(std::exception_ptr) && noexcept { std::abort(); }
        void set_error(execution::freertos::schedule_error) && noexcept { std::abort(); }
        void set_error(esp_err_t) && noexcept { std::abort(); }
        void set_error(gptimer_alarm_error error) && noexcept {
            rejected = error == gptimer_alarm_error::deadline_out_of_range;
            notify_completion(done);
        }
    };
    binary_semaphore rejected_done;
    bool rejected = false;
    auto invalid = execution::connect(context.after(std::chrono::nanoseconds::max()),
                                      range_receiver{rejected, rejected_done});
    execution::start(invalid);
    wait_for_completion(rejected_done);
    REQUIRE(rejected);
    auto valid = execution::connect(context.after(0ns), receiver{result});
    execution::start(valid);
    wait_for_completion(done);
    REQUIRE(result.values.load() == 1);
    REQUIRE(result.errors.load() == 0);
    REQUIRE(result.task.load() == expected_task);
}

TEST_CASE("GPTimer completion can destroy its operation and immediately schedule another deadline",
          "[idf][gptimer][scheduler][lifetime]") {
    binary_semaphore done;
    completion result{.done = done};
    task_context worker{{.name = "timer_test", .queue_capacity = 4}};
    const auto expected_task = worker_task(worker);
    gptimer_source timer{worker,
                         {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                          .direction = GPTIMER_COUNT_UP,
                          .resolution_hz = 1'000'000,
                          .intr_priority = 0,
                          .flags = {}}};
    auto next = execution::connect(timer.after(1ms), receiver{result});
    struct destruction_record {
        void* operation = nullptr;
        void (*destroy)(void*) noexcept = nullptr;
        bool destroyed = false;
    } record;
    struct destroying_receiver {
        using receiver_concept = execution::receiver_tag;
        destruction_record& record;
        decltype(next)& following;

        void set_value() && noexcept {
            auto& state = record;
            auto& next = following;
            state.destroy(std::exchange(state.operation, nullptr));
            state.destroyed = true;
            execution::start(next);
        }
        void set_stopped() && noexcept { std::abort(); }
        void set_error(std::exception_ptr) && noexcept { std::abort(); }
        void set_error(execution::freertos::schedule_error) && noexcept { std::abort(); }
        void set_error(esp_err_t) && noexcept { std::abort(); }
        void set_error(gptimer_alarm_error) && noexcept { std::abort(); }
    };
    using operation_type =
        decltype(execution::connect(timer.after(1ms), destroying_receiver{record, next}));
    alignas(operation_type) std::byte storage[sizeof(operation_type)];
    auto* first = ::new (static_cast<void*>(storage))
        operation_type(execution::connect(timer.after(1ms), destroying_receiver{record, next}));
    record.operation = first;
    record.destroy = [](void* state) noexcept {
        std::destroy_at(static_cast<operation_type*>(state));
    };

    execution::start(*first);
    wait_for_completion(done);
    REQUIRE(record.destroyed);
    REQUIRE(record.operation == nullptr);
    REQUIRE(result.values.load() == 1);
    REQUIRE(result.errors.load() == 0);
    REQUIRE(result.task.load() == expected_task);
    REQUIRE_FALSE(result.from_isr.load());
}
