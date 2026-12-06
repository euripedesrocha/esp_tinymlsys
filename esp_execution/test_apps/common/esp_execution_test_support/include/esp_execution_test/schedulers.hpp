// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <semaphore>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_execution_test/expect.hpp"

namespace esp_execution_test {

enum class dispatch_mode : std::uint8_t { queued, immediate };

// Single-threaded, caller-driven FIFO run_loop for deterministic scheduling tests.
// Tracks active context ID, schedule counts, and pending queued continuations.
struct test_run_loop {
    struct scheduler {
        using scheduler_concept = esp::execution::scheduler_tag;

        test_run_loop* loop = nullptr;
        int* active_context = nullptr;
        dispatch_mode mode = dispatch_mode::queued;

        template <class Receiver> struct operation {
            using operation_state_concept = esp::execution::operation_state_tag;
            test_run_loop* loop;
            int* active_context;
            dispatch_mode mode;
            [[no_unique_address]] Receiver receiver;

            void start() & noexcept;
        };

        struct schedule_sender {
            using sender_concept = esp::execution::sender_tag;
            test_run_loop* loop;
            int* active_context;
            dispatch_mode mode;

            using completion_signatures =
                esp::execution::completion_signatures<esp::execution::set_value_t()>;

            struct attrs {
                test_run_loop* loop;
                int* active_context;
                dispatch_mode mode;

                auto query(esp::execution::get_completion_scheduler_t<esp::execution::set_value_t>)
                    const noexcept -> scheduler {
                    return {loop, active_context, mode};
                }
            };

            auto get_env() const noexcept -> attrs { return {loop, active_context, mode}; }

            auto connect(esp::execution::receiver auto&& receiver) const noexcept {
                return operation<std::decay_t<decltype(receiver)>>{
                    loop, active_context, mode, std::forward<decltype(receiver)>(receiver)};
            }
        };

        auto schedule() const noexcept -> schedule_sender { return {loop, active_context, mode}; }

        auto operator==(const scheduler& other) const noexcept -> bool {
            return loop == other.loop;
        }
    };

    int id = 0;
    int schedule_count = 0;
    std::vector<std::function<void()>> queue{};

    auto get_scheduler(int& active_context, dispatch_mode mode = dispatch_mode::queued) noexcept
        -> scheduler {
        return {this, &active_context, mode};
    }

    auto pending() const noexcept -> std::size_t { return queue.size(); }

    void drain(int& active_context) {
        while (!queue.empty()) {
            auto jobs = std::move(queue);
            queue.clear();
            for (auto& job : jobs) {
                const int prev = active_context;
                active_context = id;
                job();
                active_context = prev;
            }
        }
    }

    auto drain_one(int& active_context) -> bool {
        if (queue.empty()) {
            return false;
        }
        auto job = std::move(queue.front());
        queue.erase(queue.begin());
        const int prev = active_context;
        active_context = id;
        job();
        active_context = prev;
        return true;
    }
};

template <class Receiver> void test_run_loop::scheduler::operation<Receiver>::start() & noexcept {
    ++loop->schedule_count;
    if (mode == dispatch_mode::queued) {
        loop->queue.push_back([this]() { esp::execution::set_value(std::move(receiver)); });
    } else {
        int local = 0;
        int* active = active_context != nullptr ? active_context : &local;
        const int prev = *active;
        *active = loop->id;
        esp::execution::set_value(std::move(receiver));
        *active = prev;
    }
}

// Fallible run_loop whose schedule() advertises set_value_t() and set_error_t(int),
// and can queue or fail individual schedule attempts on demand.
struct fallible_run_loop {
    struct scheduler {
        using scheduler_concept = esp::execution::scheduler_tag;

        fallible_run_loop* loop = nullptr;
        dispatch_mode mode = dispatch_mode::queued;

        template <class Receiver> struct operation {
            using operation_state_concept = esp::execution::operation_state_tag;
            fallible_run_loop* loop;
            dispatch_mode mode;
            [[no_unique_address]] Receiver receiver;

            void start() & noexcept;
        };

        struct schedule_sender {
            using sender_concept = esp::execution::sender_tag;
            fallible_run_loop* loop;
            dispatch_mode mode;

            using completion_signatures =
                esp::execution::completion_signatures<esp::execution::set_value_t(),
                                                      esp::execution::set_error_t(int)>;

            struct attrs {
                fallible_run_loop* loop;
                dispatch_mode mode;

                auto query(esp::execution::get_completion_scheduler_t<esp::execution::set_value_t>)
                    const noexcept -> scheduler {
                    return {loop, mode};
                }
            };

            auto get_env() const noexcept -> attrs { return {loop, mode}; }

            auto connect(esp::execution::receiver auto&& receiver) const noexcept {
                return operation<std::decay_t<decltype(receiver)>>{
                    loop, mode, std::forward<decltype(receiver)>(receiver)};
            }
        };

        auto schedule() const noexcept -> schedule_sender { return {loop, mode}; }

        auto operator==(const scheduler& other) const noexcept -> bool {
            return loop == other.loop;
        }
    };

    int id = 0;
    int schedule_count = 0;
    bool fail_next = false;
    int fail_code = -1;
    std::vector<std::function<void()>> queue{};

    auto get_scheduler(dispatch_mode mode = dispatch_mode::queued) noexcept -> scheduler {
        return {this, mode};
    }

    auto pending() const noexcept -> std::size_t { return queue.size(); }

    void drain() {
        while (!queue.empty()) {
            auto jobs = std::move(queue);
            queue.clear();
            for (auto& job : jobs) {
                job();
            }
        }
    }

    auto drain_one() -> bool {
        if (queue.empty()) {
            return false;
        }
        auto job = std::move(queue.front());
        queue.erase(queue.begin());
        job();
        return true;
    }
};

template <class Receiver>
void fallible_run_loop::scheduler::operation<Receiver>::start() & noexcept {
    ++loop->schedule_count;
    if (loop->fail_next) {
        loop->fail_next = false;
        esp::execution::set_error(std::move(receiver), loop->fail_code);
        return;
    }
    if (mode == dispatch_mode::queued) {
        loop->queue.push_back([this]() { esp::execution::set_value(std::move(receiver)); });
    } else {
        esp::execution::set_value(std::move(receiver));
    }
}

// Minimal stateless fallible scheduler for negative infallible_scheduler checks.
struct fallible_scheduler {
    using scheduler_concept = esp::execution::scheduler_tag;

    struct schedule_sender {
        using sender_concept = esp::execution::sender_tag;

        using completion_signatures =
            esp::execution::completion_signatures<esp::execution::set_value_t(),
                                                  esp::execution::set_error_t(int)>;

        struct attrs {
            auto query(esp::execution::get_completion_scheduler_t<esp::execution::set_value_t>)
                const noexcept -> fallible_scheduler {
                return {};
            }
        };

        auto get_env() const noexcept -> attrs { return {}; }

        auto connect(esp::execution::receiver auto&& receiver) const noexcept {
            return esp::execution::connect(esp::execution::just(),
                                           std::forward<decltype(receiver)>(receiver));
        }
    };

    auto schedule() const noexcept -> schedule_sender { return {}; }
    auto operator==(const fallible_scheduler&) const noexcept -> bool = default;
};

// One pending completion at a time; the test chooses when the child finishes.
struct deferred_completion {
    void* operation = nullptr;
    void (*complete)(void*, completion_kind) noexcept = nullptr;
    int starts = 0;

    void deliver(completion_kind kind) {
        REQUIRE(operation != nullptr);
        REQUIRE(complete != nullptr);
        auto* pending = std::exchange(operation, nullptr);
        auto callback = std::exchange(complete, nullptr);
        callback(pending, kind);
    }
};

struct deferred_sender {
    using sender_concept = esp::execution::sender_tag;

    using completion_signatures =
        esp::execution::completion_signatures<esp::execution::set_value_t(),
                                              esp::execution::set_error_t(int),
                                              esp::execution::set_stopped_t()>;

    deferred_completion* pending;

    template <class Receiver> class operation {
    public:
        using operation_state_concept = esp::execution::operation_state_tag;

        operation(deferred_completion& pending,
                  Receiver receiver) noexcept(std::is_nothrow_move_constructible_v<Receiver>)
            : pending_(&pending), receiver_(std::move(receiver)) {}

        operation(const operation&) = delete;
        operation(operation&&) = delete;
        operation& operator=(const operation&) = delete;
        operation& operator=(operation&&) = delete;

        void start() & noexcept {
            pending_->starts += 1;
            pending_->operation = this;
            pending_->complete = [](void* erased, completion_kind kind) noexcept {
                // Completion may destroy this child or the whole parent operation.
                auto receiver = std::move(static_cast<operation*>(erased)->receiver_);
                switch (kind) {
                case completion_kind::value:
                    esp::execution::set_value(std::move(receiver));
                    break;
                case completion_kind::error:
                    esp::execution::set_error(std::move(receiver), 42);
                    break;
                case completion_kind::stopped:
                    esp::execution::set_stopped(std::move(receiver));
                    break;
                }
            };
        }

    private:
        deferred_completion* pending_;
        Receiver receiver_;
    };

    auto connect(esp::execution::receiver auto&& receiver) const& noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)> &&
        std::is_nothrow_move_constructible_v<std::decay_t<decltype(receiver)>>) {
        return operation<std::decay_t<decltype(receiver)>>{
            *pending, std::forward<decltype(receiver)>(receiver)};
    }
};

struct manual_scheduler {
    using scheduler_concept = esp::execution::scheduler_tag;
    deferred_completion* pending;

    struct schedule_sender : deferred_sender {
        auto get_env() const noexcept {
            return esp::execution::prop{
                esp::execution::get_completion_scheduler<esp::execution::set_value_t>,
                manual_scheduler{pending}};
        }
    };

    auto schedule() const noexcept { return schedule_sender{{.pending = pending}}; }
    friend bool operator==(manual_scheduler, manual_scheduler) noexcept = default;
};

enum class completion_timing : std::uint8_t { before_start_returns, after_start_returns };

// A single worker delivers completions. Each publication transfers the pending
// child to that worker; no test assertions execute on the worker thread.
struct threaded_completion {
    completion_timing timing;
    std::binary_semaphore ready{0};
    std::binary_semaphore delivered{0};
    std::binary_semaphore start_returned{0};
    int starts = 0;
    void* operation = nullptr;
    void (*complete)(void*, completion_kind) noexcept = nullptr;

    void deliver(completion_kind kind) {
        ready.acquire();
        auto* pending = operation;
        auto callback = complete;
        callback(pending, kind);
        if (timing == completion_timing::before_start_returns) {
            delivered.release();
        }
    }

    void run(auto& operation, int values_before_terminal, completion_kind terminal) {
        std::jthread worker([&] {
            if (timing == completion_timing::after_start_returns) {
                start_returned.acquire();
            }
            for (int iteration = 0; iteration < values_before_terminal; ++iteration) {
                deliver(completion_kind::value);
            }
            deliver(terminal);
        });
        esp::execution::start(operation);
        if (timing == completion_timing::after_start_returns) {
            start_returned.release();
        }
        worker.join();
    }
};

struct threaded_sender {
    using sender_concept = esp::execution::sender_tag;

    using completion_signatures =
        esp::execution::completion_signatures<esp::execution::set_value_t(),
                                              esp::execution::set_error_t(int),
                                              esp::execution::set_stopped_t()>;

    threaded_completion& pending;

    template <class Receiver> class operation {
    public:
        using operation_state_concept = esp::execution::operation_state_tag;

        operation(threaded_completion& pending,
                  Receiver receiver) noexcept(std::is_nothrow_move_constructible_v<Receiver>)
            : pending_(pending), receiver_(std::move(receiver)) {}

        operation(const operation&) = delete;
        operation(operation&&) = delete;
        operation& operator=(const operation&) = delete;
        operation& operator=(operation&&) = delete;

        void start() & noexcept {
            // Keep all state needed after publication outside this operation:
            // completion can destroy the child before start returns.
            auto& pending = pending_;
            pending.starts += 1;
            pending.operation = this;
            pending.complete = [](void* erased, completion_kind kind) noexcept {
                auto receiver = std::move(static_cast<operation*>(erased)->receiver_);
                switch (kind) {
                case completion_kind::value:
                    esp::execution::set_value(std::move(receiver));
                    break;
                case completion_kind::error:
                    esp::execution::set_error(std::move(receiver), 42);
                    break;
                case completion_kind::stopped:
                    esp::execution::set_stopped(std::move(receiver));
                    break;
                }
            };
            pending.ready.release();
            if (pending.timing == completion_timing::before_start_returns) {
                pending.delivered.acquire();
            }
        }

    private:
        threaded_completion& pending_;
        Receiver receiver_;
    };

    auto connect(esp::execution::receiver auto&& receiver) const& noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)> &&
        std::is_nothrow_move_constructible_v<std::decay_t<decltype(receiver)>>) {
        return operation<std::decay_t<decltype(receiver)>>{
            pending, std::forward<decltype(receiver)>(receiver)};
    }
};

} // namespace esp_execution_test
