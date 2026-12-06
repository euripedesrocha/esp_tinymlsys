// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include "esp_execution/ext/repeat.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <memory>
#include <new>
#include <cstdlib>
#include <optional>
#include <span>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <esp_timer.h>

#include "esp_execution.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_freertos_cpp_test/support.hpp"
#include "esp_execution/ext/enum_flags.hpp"
#include "esp_freertos_cpp/event_group.hpp"
#include "esp_execution/idf/gptimer_sender.hpp"

namespace {
template <class Handler>
bool dispatch_alarm(gptimer_handle_t, const gptimer_alarm_event_data_t* event,
                    void* context) noexcept {
    return (*static_cast<Handler*>(context))(*event);
}

namespace execution = esp::execution;
using esp::execution::freertos::task_context;

using esp::freertos::binary_semaphore;
using esp::freertos::clear_on_exit;
using esp::freertos::event_group;
using esp_freertos_cpp_test::join_suspended_task;
using esp_freertos_cpp_test::notify_completion;
using esp_freertos_cpp_test::release;
using esp_freertos_cpp_test::wait_for_completion;
using namespace std::chrono_literals;

enum class phase : EventBits_t { worker_entered = 1 << 0 };

struct result {
    binary_semaphore& done;
    std::atomic_int values = 0;
    std::atomic_int errors = 0;
    std::atomic<execution::freertos::schedule_error> error =
        execution::freertos::schedule_error::queue_timeout;
    std::atomic_int stopped = 0;
    std::atomic_bool from_isr = false;
    std::atomic<TaskHandle_t> task = nullptr;
};

struct receiver {
    using receiver_concept = execution::receiver_tag;
    result& completion;

    void set_value() && noexcept {
        completion.values.fetch_add(1);
        notify();
    }
    void set_error(auto error) && noexcept {
        if constexpr (std::same_as<decltype(error), execution::freertos::schedule_error>) {
            completion.error.store(error);
        }
        completion.errors.fetch_add(1);
        notify();
    }
    void set_stopped() && noexcept {
        completion.stopped.fetch_add(1);
        notify();
    }

private:
    void notify() noexcept {
        completion.from_isr.store(xPortInIsrContext());
        if (!xPortInIsrContext()) {
            completion.task.store(xTaskGetCurrentTaskHandle());
        }
        notify_completion(completion.done);
    }
};

void receive_notification(void* state,
                          execution::freertos::detail::submission_result outcome) noexcept {
    using execution::freertos::schedule_error;
    using execution::freertos::detail::submission_result;
    receiver completion{*static_cast<result*>(state)};
    switch (outcome) {
    case submission_result::accepted:
        std::move(completion).set_value();
        return;
    case submission_result::queue_full:
        std::move(completion).set_error(schedule_error::queue_full);
        return;
    case submission_result::queue_timeout:
        std::move(completion).set_error(schedule_error::queue_timeout);
        return;
    case submission_result::stopped:
        std::move(completion).set_stopped();
        return;
    }
}

struct frame_pool;

struct frame_lease {
    frame_pool* pool;
    std::size_t slot;
    frame_lease(frame_pool& pool, std::size_t slot) noexcept : pool(&pool), slot(slot) {}
    frame_lease(const frame_lease&) = delete;
    frame_lease(frame_lease&& other) noexcept
        : pool(std::exchange(other.pool, nullptr)), slot(other.slot) {}
    ~frame_lease();
    std::span<const std::int16_t> samples() const noexcept;
};

struct frame_pool {
    std::array<std::array<std::int16_t, 4>, 4> samples{};
    std::array<std::atomic_bool, 4> leased{};
    std::atomic_int acquired = 0;
    std::atomic_int released = 0;
    std::atomic_bool acquired_from_isr = false;
    std::atomic_bool released_from_isr = false;
};

frame_lease::~frame_lease() {
    if (pool) {
        if (xPortInIsrContext()) {
            pool->released_from_isr.store(true);
        }
        pool->leased[slot].store(false, std::memory_order_release);
        pool->released.fetch_add(1);
    }
}

std::span<const std::int16_t> frame_lease::samples() const noexcept { return pool->samples[slot]; }

auto acquire_frame(frame_pool& pool) noexcept -> frame_lease {
    if (xPortInIsrContext()) {
        pool.acquired_from_isr.store(true);
    }
    for (std::size_t slot = 0; slot < pool.leased.size(); ++slot) {
        if (!pool.leased[slot].exchange(true, std::memory_order_acq_rel)) {
            const int index = pool.acquired.fetch_add(1) + 1;
            pool.samples[slot].fill(static_cast<std::int16_t>(index));
            return frame_lease{pool, slot};
        }
    }
    std::abort(); // This serial test must return each lease before acquiring the next.
}

struct blocked_receiver {
    using receiver_concept = execution::receiver_tag;
    event_group& progress;
    binary_semaphore& worker_release;
    std::atomic_bool* timed_out;
    void set_value() && noexcept {
        progress.set(std::to_underlying(phase::worker_entered));
        if (!worker_release.try_acquire_for(5s)) {
            timed_out->store(true);
        }
    }
    void set_error(auto) && noexcept {}
    void set_stopped() && noexcept {}
};
} // namespace

TEST_CASE("interrupt handoff creates and processes frame leases on the task",
          "[freertos][isr][pipeline][lifetime]") {
    binary_semaphore done;
    task_context context{
        {.name = "irq_processing", .stack_size = 4096, .priority = 5, .queue_capacity = 4}};
    const auto scheduler = context.get_scheduler();
    result warmup{done};
    auto warmup_operation = execution::connect(execution::schedule(scheduler), receiver{warmup});
    execution::start(warmup_operation);
    wait_for_completion(done);
    const auto worker = warmup.task.load();
    REQUIRE(worker != xTaskGetCurrentTaskHandle());

    execution::idf::gptimer_source timer{context,
                                         {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                          .direction = GPTIMER_COUNT_UP,
                                          .resolution_hz = 1'000'000,
                                          .intr_priority = 0,
                                          .flags = {}}};
    frame_pool pool;
    result completion{done};
    int processed = 0;
    int checksum = 0;
    bool correct_task = true;
    {
        auto work =
            execution::idf::schedule_after(timer, 1ms, context.get_scheduler()) |
            execution::then([&pool]() noexcept { return acquire_frame(pool); }) |
            execution::let_value([&](frame_lease& frame) noexcept {
                correct_task &= !xPortInIsrContext() && xTaskGetCurrentTaskHandle() == worker;
                return execution::schedule(scheduler) |
                       execution::then(
                           [&frame, &processed, &checksum, &correct_task, worker]() noexcept {
                               correct_task &=
                                   !xPortInIsrContext() && xTaskGetCurrentTaskHandle() == worker;
                               for (auto sample : frame.samples()) {
                                   checksum += sample;
                               }
                               ++processed;
                           });
            }) |
            execution::ext::repeat_n(64);
        auto operation = execution::connect(work, receiver{completion});
        execution::start(operation);
        wait_for_completion(done);
        REQUIRE(completion.values.load() == 1);
        REQUIRE(completion.errors.load() == 0);
        REQUIRE(completion.stopped.load() == 0);
        REQUIRE(completion.task.load() == worker);
        REQUIRE_FALSE(completion.from_isr.load());
        REQUIRE(processed == 64);
        REQUIRE(checksum == 4 * (64 * 65 / 2));
        REQUIRE(correct_task);
        REQUIRE_FALSE(pool.acquired_from_isr.load());
    }
    result reuse{done};
    auto next = execution::connect(
        execution::idf::schedule_after(timer, 0ns, context.get_scheduler()), receiver{reuse});
    execution::start(next);
    wait_for_completion(done);
    REQUIRE(reuse.values.load() == 1);
    REQUIRE(reuse.errors.load() == 0);
    REQUIRE(pool.acquired.load() == 64);
    REQUIRE(pool.released.load() == 64);
    REQUIRE_FALSE(pool.released_from_isr.load());
    for (auto& leased : pool.leased) {
        REQUIRE_FALSE(leased.load());
    }
}

TEST_CASE("the interrupt scheduler yields to a higher-priority worker on the interrupted core",
          "[freertos][isr][yield]") {
    binary_semaphore done;
    struct yield_probe {
        binary_semaphore& done;
        BaseType_t core;
        bool worker_ran_before_resume = true;
        bool all_completed = true;
        unsigned observations = 0;
    } probe{done, xPortGetCoreID()};
    TaskHandle_t producer = nullptr;
    const auto created = xTaskCreatePinnedToCore(
        [](void* state) {
            auto& probe = *static_cast<yield_probe*>(state);
            {
                constexpr auto producer_priority = tskIDLE_PRIORITY + 1;
                task_context context{{.name = "irq_yield_worker",
                                      .priority = producer_priority + 1,
                                      .core_id = probe.core,
                                      .queue_capacity = 1}};
                binary_semaphore completed;
                for (int attempt = 0; attempt < 64 && probe.observations < 8; ++attempt) {
                    std::atomic_bool worker_ran = false;
                    std::atomic_bool alarm_fired = false;
                    result completion{completed};
                    auto work =
                        execution::schedule(context.get_scheduler()) |
                        execution::then([&worker_ran]() noexcept { worker_ran.store(true); });
                    auto operation = execution::connect(std::move(work), receiver{completion});

                    auto handler = [&](const gptimer_alarm_event_data_t&) noexcept {
                        execution::start(operation);
                        alarm_fired.store(true, std::memory_order_release);
                        return false;
                    };
                    esp::platform::gptimer timer{{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                                  .direction = GPTIMER_COUNT_UP,
                                                  .resolution_hz = 1'000'000,
                                                  .intr_priority = 0,
                                                  .flags = {}},
                                                 dispatch_alarm<decltype(handler)>,
                                                 &handler};
                    if (!timer.set_alarm({.alarm_count = 100, .reload_count = 0, .flags = {}})) {
                        std::abort();
                    }
                    // Let the worker block and start just after a tick. The next ordinary
                    // tick must not be what makes an otherwise missing ISR yield look correct.
                    vTaskDelay(TickType_t{1});
                    const auto started = esp_timer_get_time();
                    const auto started_tick = xTaskGetTickCount();
                    if (!timer.start()) {
                        std::abort();
                    }
                    while (!alarm_fired.load(std::memory_order_acquire)) {
                        if (esp_timer_get_time() - started > 1'000'000) {
                            std::abort();
                        }
                    }
                    // No blocking/yielding API between ISR return and this observation.
                    // A correct ISR yield lets the higher-priority worker run first.
                    const bool ran_before_resume = worker_ran.load();
                    if (xTaskGetTickCount() == started_tick) {
                        ++probe.observations;
                        probe.worker_ran_before_resume &= ran_before_resume;
                    }
                    wait_for_completion(completed);
                    if (!timer.stop()) {
                        std::abort();
                    }
                    probe.all_completed &= completion.values.load() == 1 &&
                                           completion.errors.load() == 0 &&
                                           completion.stopped.load() == 0;
                }
            }
            release(probe.done);
            vTaskSuspend(nullptr);
        },
        "irq_yield_producer", 4096, &probe, tskIDLE_PRIORITY + 1, &producer, probe.core);
    REQUIRE(created == pdPASS); // No producer exists on failure.
    wait_for_completion(done);
    join_suspended_task(producer);

    REQUIRE(probe.observations == 8);
    REQUIRE(probe.all_completed);
    REQUIRE(probe.worker_ran_before_resume);
}

TEST_CASE("one worker delivers ISR queue rejection and stops both queues",
          "[freertos][isr][handoff][rejection]") {
    const bool post_notification = GENERATE(false, true);
    CAPTURE(post_notification);
    bool shutting_down = false;
    SECTION("the worker delivers a deferred queue_full") {}
    SECTION("shutdown discards queued work and the pending error") { shutting_down = true; }

    event_group progress;
    binary_semaphore worker_release, alarm_done, queued_done, rejected_done;
    std::optional<task_context> context{
        std::in_place, task_context::config{.name = "handoff_reject", .queue_capacity = 1}};
    const auto scheduler = context->get_scheduler();
    std::atomic_bool timed_out = false;
    result queued{queued_done};
    result rejected{rejected_done};
    auto blocker = execution::connect(execution::schedule(scheduler),
                                      blocked_receiver{progress, worker_release, &timed_out});
    auto accepted_operation = execution::connect(execution::schedule(scheduler), receiver{queued});
    auto rejected_operation = execution::connect(
        execution::just() | execution::continues_on(scheduler), receiver{rejected});
    auto handler = [&](const gptimer_alarm_event_data_t&) noexcept {
        if (post_notification) {
            esp::execution::freertos::detail::post_to_task_context(*context, &rejected,
                                                                   receive_notification);
        } else {
            execution::start(rejected_operation);
        }
        notify_completion(alarm_done);
        return false;
    };
    esp::platform::gptimer timer{{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                  .direction = GPTIMER_COUNT_UP,
                                  .resolution_hz = 1'000'000,
                                  .intr_priority = 0,
                                  .flags = {}},
                                 dispatch_alarm<decltype(handler)>,
                                 &handler};
    REQUIRE(timer.set_alarm({.alarm_count = 1000, .reload_count = 0, .flags = {}}));

    execution::start(blocker);
    if (!progress.wait_all_for(std::to_underlying(phase::worker_entered), 5s,
                               clear_on_exit::clear)) {
        std::abort();
    }
    execution::start(accepted_operation);
    if (!timer.start()) {
        std::abort();
    }
    wait_for_completion(alarm_done);
    if (!timer.stop()) {
        std::abort();
    }
    const bool error_was_pending =
        rejected.values.load() == 0 && rejected.errors.load() == 0 && rejected.stopped.load() == 0;

    TaskHandle_t finisher = nullptr;
    if (shutting_down) {
        const auto created = xTaskCreate(
            [](void* argument) {
                static_cast<task_context*>(argument)->finish();
                vTaskSuspend(nullptr);
            },
            "handoff_finish", 4096, &context.value(), tskIDLE_PRIORITY + 1, &finisher);
        if (created != pdPASS) {
            std::abort();
        }
        // finish() has closed admission when it blocks on insertion of the stop marker.
        const auto started = xTaskGetTickCount();
        while (eTaskGetState(finisher) != eBlocked) {
            if (xTaskGetTickCount() - started >= pdMS_TO_TICKS(1000)) {
                std::abort();
            }
            vTaskDelay(1);
        }
    }
    release(worker_release);
    wait_for_completion(queued_done);
    wait_for_completion(rejected_done);
    if (shutting_down) {
        join_suspended_task(finisher);
    }
    context.reset();

    REQUIRE_FALSE(timed_out.load());
    REQUIRE(error_was_pending);
    REQUIRE_FALSE(queued.from_isr.load());
    REQUIRE_FALSE(rejected.from_isr.load());
    REQUIRE(queued.task.load() != xTaskGetCurrentTaskHandle());
    REQUIRE(rejected.task.load() == queued.task.load());
    REQUIRE(queued.errors.load() == 0);
    REQUIRE(rejected.values.load() == 0);
    if (shutting_down) {
        REQUIRE(queued.values.load() == 0);
        REQUIRE(queued.stopped.load() == 1);
        REQUIRE(rejected.errors.load() == 0);
        REQUIRE(rejected.stopped.load() == 1);
    } else {
        REQUIRE(queued.values.load() == 1);
        REQUIRE(queued.stopped.load() == 0);
        REQUIRE(rejected.errors.load() == 1);
        REQUIRE(rejected.error.load() == execution::freertos::schedule_error::queue_full);
        REQUIRE(rejected.stopped.load() == 0);
    }
}
