// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <cstdint>
#include <exception>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"

namespace esp_execution_test {

enum class completion_kind : std::uint8_t { value, error, stopped };

namespace detail::expect {

struct destroy_hook {
    void* operation = nullptr;
    void (*destroy)(void*) noexcept = nullptr;

    void run() noexcept {
        if (operation != nullptr && destroy != nullptr) {
            auto* op = std::exchange(operation, nullptr);
            destroy(op);
        }
    }
};

template <class Env, class... Expected> struct expect_value_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env;
    std::tuple<Expected...> expected;
    int* completions;
    destroy_hook* destroy = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_value(auto&&... actual) && noexcept
        requires(sizeof...(actual) == sizeof...(Expected))
    {
        ++(*completions);
        if constexpr (sizeof...(Expected) > 0U) {
            CHECK(std::forward_as_tuple(actual...) == expected);
        }
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_error(auto&&) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_value, got set_error");
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_stopped() && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_value, got set_stopped");
        if (destroy != nullptr) {
            destroy->run();
        }
    }
};

template <class Env, class ExpectedError> struct expect_error_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env;
    ExpectedError expected;
    int* completions;
    destroy_hook* destroy = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_value(auto&&...) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_error, got set_value");
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_error(auto&& actual) && noexcept {
        ++(*completions);
        if constexpr (std::equality_comparable_with<decltype(actual), ExpectedError>) {
            CHECK(actual == expected);
        } else {
            FAIL_CHECK("Received unexpected error type");
        }
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_stopped() && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_error, got set_stopped");
        if (destroy != nullptr) {
            destroy->run();
        }
    }
};

template <class Env> struct expect_stopped_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env;
    int* completions;
    destroy_hook* destroy = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_value(auto&&...) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_stopped, got set_value");
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_error(auto&&) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_stopped, got set_error");
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_stopped() && noexcept {
        ++(*completions);
        if (destroy != nullptr) {
            destroy->run();
        }
    }
};

template <class Env, class Exception> struct expect_exception_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env;
    int* completions;
    destroy_hook* destroy = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_value(auto&&...) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_error(exception_ptr), got set_value");
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_error(std::exception_ptr error) && noexcept {
        ++(*completions);
        CHECK(error != nullptr);
        if (error != nullptr) {
            try {
                std::rethrow_exception(error);
            } catch (const Exception&) {
                SUCCEED();
            } catch (...) {
                FAIL_CHECK("Received unexpected exception type");
            }
        }
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_error(auto&&) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected std::exception_ptr error, got non-exception error");
        if (destroy != nullptr) {
            destroy->run();
        }
    }

    void set_stopped() && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected set_error(exception_ptr), got set_stopped");
        if (destroy != nullptr) {
            destroy->run();
        }
    }
};

template <class Receiver>
void run_and_destroy_inline(esp::execution::sender auto&& sender, Receiver&& receiver,
                            destroy_hook& hook) {
    using op_type = decltype(esp::execution::connect(std::forward<decltype(sender)>(sender),
                                                     std::forward<Receiver>(receiver)));
    auto* op = new op_type(esp::execution::connect(std::forward<decltype(sender)>(sender),
                                                   std::forward<Receiver>(receiver)));
    hook.operation = op;
    hook.destroy = [](void* erased) noexcept { delete static_cast<op_type*>(erased); };
    esp::execution::start(*op);
    REQUIRE(hook.operation == nullptr);
}

template <class Env> struct deferred_destroying_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env{};
    destroy_hook* hook = nullptr;
    completion_kind* observed = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_value(auto&&...) && noexcept {
        *observed = completion_kind::value;
        hook->run();
    }
    void set_error(auto&&) && noexcept {
        *observed = completion_kind::error;
        hook->run();
    }
    void set_stopped() && noexcept {
        *observed = completion_kind::stopped;
        hook->run();
    }
};

} // namespace detail::expect

template <class Env = esp::execution::empty_env>
auto run_deferred_and_destroy(esp::execution::sender auto&& work, auto&& driver, Env env = {})
    -> completion_kind {
    completion_kind observed{};
    detail::expect::destroy_hook hook{};
    using receiver_t = detail::expect::deferred_destroying_receiver<Env>;
    using op_type = decltype(esp::execution::connect(std::forward<decltype(work)>(work),
                                                     receiver_t{std::move(env), &hook, &observed}));
    auto* op = new op_type(esp::execution::connect(std::forward<decltype(work)>(work),
                                                   receiver_t{std::move(env), &hook, &observed}));
    hook.operation = op;
    hook.destroy = [](void* erased) noexcept { delete static_cast<op_type*>(erased); };
    driver(*op);
    REQUIRE(hook.operation == nullptr);
    return observed;
}

// Declarative synchronous completion assertions (empty_env or explicit Env).

template <class Env = esp::execution::empty_env>
void expect_void(esp::execution::sender auto&& sender, Env env = {}) {
    int completions = 0;
    auto op = esp::execution::connect(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_value_receiver<Env>{std::move(env), {}, &completions});
    esp::execution::start(op);
    REQUIRE(completions == 1);
}

template <class Env, class... Expected>
void expect_value_with_env(esp::execution::sender auto&& sender, Env env, Expected&&... expected) {
    int completions = 0;
    auto op = esp::execution::connect(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_value_receiver<Env, std::decay_t<Expected>...>{
            std::move(env),
            std::tuple<std::decay_t<Expected>...>{std::forward<Expected>(expected)...},
            &completions});
    esp::execution::start(op);
    REQUIRE(completions == 1);
}

template <class... Expected>
void expect_value(esp::execution::sender auto&& sender, Expected&&... expected) {
    expect_value_with_env(std::forward<decltype(sender)>(sender), esp::execution::empty_env{},
                          std::forward<Expected>(expected)...);
}

template <class Env, class ExpectedError>
void expect_error_with_env(esp::execution::sender auto&& sender, Env env, ExpectedError&& error) {
    int completions = 0;
    auto op = esp::execution::connect(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_error_receiver<Env, std::decay_t<ExpectedError>>{
            std::move(env), std::forward<ExpectedError>(error), &completions});
    esp::execution::start(op);
    REQUIRE(completions == 1);
}

template <class ExpectedError>
void expect_error(esp::execution::sender auto&& sender, ExpectedError&& error) {
    expect_error_with_env(std::forward<decltype(sender)>(sender), esp::execution::empty_env{},
                          std::forward<ExpectedError>(error));
}

template <class Env = esp::execution::empty_env>
void expect_stopped(esp::execution::sender auto&& sender, Env env = {}) {
    int completions = 0;
    auto op = esp::execution::connect(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_stopped_receiver<Env>{std::move(env), &completions});
    esp::execution::start(op);
    REQUIRE(completions == 1);
}

template <class Exception, class Env = esp::execution::empty_env>
void expect_exception_with_env(esp::execution::sender auto&& sender, Env env) {
    int completions = 0;
    auto op = esp::execution::connect(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_exception_receiver<Env, Exception>{std::move(env), &completions});
    esp::execution::start(op);
    REQUIRE(completions == 1);
}

template <class Exception> void expect_exception(esp::execution::sender auto&& sender) {
    expect_exception_with_env<Exception>(std::forward<decltype(sender)>(sender),
                                         esp::execution::empty_env{});
}

// Destroy-operation-inside-completion assertions.

template <class Env = esp::execution::empty_env>
void expect_void_and_destroy(esp::execution::sender auto&& sender, Env env = {}) {
    int completions = 0;
    detail::expect::destroy_hook hook{};
    detail::expect::run_and_destroy_inline(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_value_receiver<Env>{std::move(env), {}, &completions, &hook}, hook);
    REQUIRE(completions == 1);
}

template <class Env, class... Expected>
void expect_value_and_destroy_with_env(esp::execution::sender auto&& sender, Env env,
                                       Expected&&... expected) {
    int completions = 0;
    detail::expect::destroy_hook hook{};
    detail::expect::run_and_destroy_inline(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_value_receiver<Env, std::decay_t<Expected>...>{
            std::move(env),
            std::tuple<std::decay_t<Expected>...>{std::forward<Expected>(expected)...},
            &completions, &hook},
        hook);
    REQUIRE(completions == 1);
}

template <class... Expected>
void expect_value_and_destroy(esp::execution::sender auto&& sender, Expected&&... expected) {
    expect_value_and_destroy_with_env(std::forward<decltype(sender)>(sender),
                                      esp::execution::empty_env{},
                                      std::forward<Expected>(expected)...);
}

template <class Env, class ExpectedError>
void expect_error_and_destroy_with_env(esp::execution::sender auto&& sender, Env env,
                                       ExpectedError&& error) {
    int completions = 0;
    detail::expect::destroy_hook hook{};
    detail::expect::run_and_destroy_inline(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_error_receiver<Env, std::decay_t<ExpectedError>>{
            std::move(env), std::forward<ExpectedError>(error), &completions, &hook},
        hook);
    REQUIRE(completions == 1);
}

template <class ExpectedError>
void expect_error_and_destroy(esp::execution::sender auto&& sender, ExpectedError&& error) {
    expect_error_and_destroy_with_env(std::forward<decltype(sender)>(sender),
                                      esp::execution::empty_env{},
                                      std::forward<ExpectedError>(error));
}

template <class Env = esp::execution::empty_env>
void expect_stopped_and_destroy(esp::execution::sender auto&& sender, Env env = {}) {
    int completions = 0;
    detail::expect::destroy_hook hook{};
    detail::expect::run_and_destroy_inline(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_stopped_receiver<Env>{std::move(env), &completions, &hook}, hook);
    REQUIRE(completions == 1);
}

template <class Exception, class Env = esp::execution::empty_env>
void expect_exception_and_destroy_with_env(esp::execution::sender auto&& sender, Env env) {
    int completions = 0;
    detail::expect::destroy_hook hook{};
    detail::expect::run_and_destroy_inline(
        std::forward<decltype(sender)>(sender),
        detail::expect::expect_exception_receiver<Env, Exception>{std::move(env), &completions,
                                                                  &hook},
        hook);
    REQUIRE(completions == 1);
}

template <class Exception> void expect_exception_and_destroy(esp::execution::sender auto&& sender) {
    expect_exception_and_destroy_with_env<Exception>(std::forward<decltype(sender)>(sender),
                                                     esp::execution::empty_env{});
}

// Deferred / async capture handle for caller-driven operations (e.g., test_run_loop::scheduler,
// isr_latch). Non-movable so the internal receiver can hold a stable pointer to state_.

template <class Value, class Error = void> struct capture_state {
    std::optional<Value> value{};
    std::optional<Error> error{};
    bool stopped = false;
    int completions = 0;
    int completion_context = 0;
    int* active_context = nullptr;
};

template <class Error> struct capture_state<void, Error> {
    bool valued = false;
    std::optional<Error> error{};
    bool stopped = false;
    int completions = 0;
    int completion_context = 0;
    int* active_context = nullptr;
};

template <class Value> struct capture_state<Value, void> {
    std::optional<Value> value{};
    bool stopped = false;
    int completions = 0;
    int completion_context = 0;
    int* active_context = nullptr;
};

template <> struct capture_state<void, void> {
    bool valued = false;
    bool stopped = false;
    int completions = 0;
    int completion_context = 0;
    int* active_context = nullptr;
};

template <class Value, class Error, class Env> struct capture_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    capture_state<Value, Error>* state;
    [[no_unique_address]] Env env;

    auto get_env() const noexcept -> Env { return env; }

    void record_context() const noexcept {
        if (state->active_context != nullptr) {
            state->completion_context = *state->active_context;
        }
    }

    void set_value() && noexcept
        requires std::is_void_v<Value>
    {
        record_context();
        state->valued = true;
        ++state->completions;
    }

    void set_value(auto&& incoming) && noexcept
        requires(!std::is_void_v<Value>) && std::constructible_from<Value, decltype(incoming)>
    {
        record_context();
        state->value.emplace(std::forward<decltype(incoming)>(incoming));
        ++state->completions;
    }

    void set_error(auto&& incoming) && noexcept {
        record_context();
        ++state->completions;
        if constexpr (!std::is_void_v<Error> &&
                      std::constructible_from<Error, decltype(incoming)>) {
            state->error.emplace(std::forward<decltype(incoming)>(incoming));
        } else {
            FAIL_CHECK("Unexpected error delivered to capture_receiver");
        }
    }

    void set_stopped() && noexcept {
        record_context();
        state->stopped = true;
        ++state->completions;
    }
};

template <class Value, class Error, class Sender, class Env> class captured_operation {
    using receiver_type = capture_receiver<Value, Error, Env>;
    using operation_type =
        decltype(esp::execution::connect(std::declval<Sender>(), std::declval<receiver_type>()));

    capture_state<Value, Error> state_{};
    operation_type op_;

public:
    captured_operation(Sender&& sender, Env env, int* active_context = nullptr)
        : state_{.active_context = active_context},
          op_(esp::execution::connect(std::forward<Sender>(sender),
                                      receiver_type{&state_, std::move(env)})) {}

    captured_operation(const captured_operation&) = delete;
    captured_operation(captured_operation&&) = delete;
    captured_operation& operator=(const captured_operation&) = delete;
    captured_operation& operator=(captured_operation&&) = delete;

    void start() & noexcept { esp::execution::start(op_); }

    auto done() const noexcept -> bool { return state_.completions > 0; }
    auto completions() const noexcept -> int { return state_.completions; }
    auto completion_context() const noexcept -> int { return state_.completion_context; }
    auto stopped() const noexcept -> bool { return state_.stopped; }

    auto valued() const noexcept -> bool {
        if constexpr (std::is_void_v<Value>) {
            return state_.valued;
        } else {
            return state_.value.has_value();
        }
    }

    const auto& value() const
        requires(!std::is_void_v<Value>)
    {
        REQUIRE(state_.value.has_value());
        return *state_.value;
    }

    auto errored() const noexcept -> bool
        requires(!std::is_void_v<Error>)
    {
        return state_.error.has_value();
    }

    const auto& error() const
        requires(!std::is_void_v<Error>)
    {
        REQUIRE(state_.error.has_value());
        return *state_.error;
    }
};

template <class Value = void, class Error = void, class Env = esp::execution::empty_env>
auto connect_capture(esp::execution::sender auto&& sender, Env env = {},
                     int* active_context = nullptr) {
    return captured_operation<Value, Error, decltype(sender), Env>{
        std::forward<decltype(sender)>(sender), std::move(env), active_context};
}

} // namespace esp_execution_test
