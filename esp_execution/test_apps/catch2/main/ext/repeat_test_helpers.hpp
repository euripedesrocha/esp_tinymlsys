// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <exception>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace esp_execution_test::repeat_helpers {

namespace execution = esp::execution;

enum class terminate_as : std::uint8_t {
    error,
    stopped,
};

struct child_lifetime {
    int constructed = 0;
    int destroyed = 0;
    int live = 0;
    bool replacement_order_valid = true;
};

struct empty_value_completion {
    using signature = execution::set_value_t();

    static void complete(auto&& receiver, int /*unused*/) noexcept {
        execution::set_value(std::forward<decltype(receiver)>(receiver));
    }
};

struct iteration_value_completion {
    using signature = execution::set_value_t(int);

    static void complete(auto&& receiver, int iteration) noexcept {
        execution::set_value(std::forward<decltype(receiver)>(receiver), iteration);
    }
};

template <class ValueCompletion> struct basic_iteration_sender {
    template <class Receiver> class operation {
    public:
        using operation_state_concept = execution::operation_state_tag;

        operation(int& starts, int iterations_before_terminal, terminate_as terminal,
                  Receiver receiver,
                  child_lifetime* lifetime) noexcept(std::is_nothrow_move_constructible_v<Receiver>)
            : iterations_started_(&starts), iterations_before_terminal_(iterations_before_terminal),
              terminal_(terminal), receiver_(std::move(receiver)), lifetime_(lifetime) {
            if (lifetime_ != nullptr) {
                lifetime_->replacement_order_valid &= lifetime_->live == 0;
                lifetime_->constructed += 1;
                lifetime_->live += 1;
            }
        }

        operation(const operation&) = delete;
        operation(operation&&) = delete;
        operation& operator=(const operation&) = delete;
        operation& operator=(operation&&) = delete;

        ~operation() {
            if (lifetime_ != nullptr) {
                lifetime_->destroyed += 1;
                lifetime_->live -= 1;
            }
        }

        void start() & noexcept {
            *iterations_started_ += 1;
            if (*iterations_started_ <= iterations_before_terminal_) {
                ValueCompletion::complete(std::move(receiver_), *iterations_started_);
            } else if (terminal_ == terminate_as::error) {
                execution::set_error(std::move(receiver_), *iterations_started_);
            } else {
                execution::set_stopped(std::move(receiver_));
            }
        }

    private:
        int* iterations_started_;
        int iterations_before_terminal_;
        terminate_as terminal_;
        Receiver receiver_;
        child_lifetime* lifetime_;
    };

    using sender_concept = execution::sender_tag;

    using completion_signatures =
        execution::completion_signatures<typename ValueCompletion::signature,
                                         execution::set_error_t(int), execution::set_stopped_t()>;

    auto get_env() const noexcept -> execution::empty_env { return {}; }

    auto connect(execution::receiver auto&& receiver) const& noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)> &&
        std::is_nothrow_move_constructible_v<std::decay_t<decltype(receiver)>>) {
        using receiver_type = std::decay_t<decltype(receiver)>;
        return operation<receiver_type>{*iterations_started, iterations_before_terminal, terminal,
                                        std::forward<decltype(receiver)>(receiver), lifetime};
    }

    int* iterations_started;
    int iterations_before_terminal;
    terminate_as terminal;
    child_lifetime* lifetime = nullptr;
};

using iteration_sender = basic_iteration_sender<empty_value_completion>;
using numbered_iteration_sender = basic_iteration_sender<iteration_value_completion>;

struct multi_value_sender {
    template <class Receiver> class operation {
    public:
        using operation_state_concept = execution::operation_state_tag;

        operation(Receiver receiver,
                  int* starts) noexcept(std::is_nothrow_move_constructible_v<Receiver>)
            : receiver_(std::move(receiver)), starts_(starts) {}

        operation(const operation&) = delete;
        operation(operation&&) = delete;
        operation& operator=(const operation&) = delete;
        operation& operator=(operation&&) = delete;

        void start() & noexcept {
            if (starts_ == nullptr) {
                execution::set_value(std::move(receiver_), 1, 2);
                return;
            }
            const auto iteration = ++*starts_;
            if (iteration > 4) {
                execution::set_error(std::move(receiver_), iteration);
            } else if (iteration % 2 == 1) {
                execution::set_value(std::move(receiver_), 1);
            } else {
                execution::set_value(std::move(receiver_), 1, 2);
            }
        }

    private:
        Receiver receiver_;
        int* starts_;
    };

    using sender_concept = execution::sender_tag;

    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int),
                                         execution::set_value_t(int, int),
                                         execution::set_error_t(int), execution::set_stopped_t()>;

    auto connect(execution::receiver auto&& receiver) const& noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)> &&
        std::is_nothrow_move_constructible_v<std::decay_t<decltype(receiver)>>) {
        using receiver_type = std::decay_t<decltype(receiver)>;
        return operation<receiver_type>{std::forward<decltype(receiver)>(receiver), starts};
    }

    int* starts = nullptr;
};

struct destroy_outcome {
    int values = 0;
    int errors = 0;
    int error = 0;
    int stopped = 0;
};

struct outcome_destroying_receiver {
    using receiver_concept = execution::receiver_tag;

    detail::expect::destroy_hook* hook;
    destroy_outcome* outcome;

    void set_value() && noexcept {
        ++outcome->values;
        hook->run();
    }
    void set_error(int err) && noexcept {
        ++outcome->errors;
        outcome->error = err;
        hook->run();
    }
    void set_error(std::exception_ptr) && noexcept {
        ++outcome->errors;
        hook->run();
    }
    void set_stopped() && noexcept {
        ++outcome->stopped;
        hook->run();
    }
};

inline auto run_and_destroy_outcome(execution::sender auto&& sender, auto&& driver)
    -> destroy_outcome {
    destroy_outcome outcome{};
    detail::expect::destroy_hook hook{};
    using op_type = decltype(execution::connect(std::forward<decltype(sender)>(sender),
                                                outcome_destroying_receiver{&hook, &outcome}));
    auto* op = new op_type(execution::connect(std::forward<decltype(sender)>(sender),
                                              outcome_destroying_receiver{&hook, &outcome}));
    hook.operation = op;
    hook.destroy = [](void* erased) noexcept { delete static_cast<op_type*>(erased); };
    driver(*op);
    REQUIRE(hook.operation == nullptr);
    return outcome;
}

} // namespace esp_execution_test::repeat_helpers
