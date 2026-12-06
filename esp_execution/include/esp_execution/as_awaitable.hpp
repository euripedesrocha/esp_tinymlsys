// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <atomic>
#include <concepts>
#include <coroutine>
#include <cstdint>
#include <exception>
#include <optional>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/value_types.hpp"

namespace esp::execution {

template <class Error> struct with_error {
    using type = std::remove_cvref_t<Error>;
    type error;
};

template <class Error> with_error(Error) -> with_error<Error>;

namespace detail::awaitable {

template <class Type>
concept direct_awaiter = requires(Type& awaiter, std::coroutine_handle<> handle) {
    { awaiter.await_ready() } -> std::convertible_to<bool>;
    awaiter.await_suspend(handle);
    awaiter.await_resume();
};

template <class Type>
concept has_member_co_await = requires(Type&& object) {
    { std::forward<Type>(object).operator co_await() } -> direct_awaiter;
};

template <class Type>
concept has_free_co_await = requires(Type&& object) {
    { operator co_await(std::forward<Type>(object)) } -> direct_awaiter;
};

template <class Type>
concept is_awaitable = direct_awaiter<std::remove_cvref_t<Type>> || has_member_co_await<Type> ||
                       has_free_co_await<Type>;

template <class Promise, class Error>
concept direct_error_handler = (!std::same_as<std::decay_t<Error>, std::exception_ptr>) &&
                               requires(Promise& promise, Error&& error) {
                                   { promise.unhandled_error(std::forward<Error>(error)) } noexcept;
                               };

template <class Promise>
concept stopped_handler = requires(Promise& promise) {
    { promise.unhandled_stopped() } noexcept;
};

template <class Promise>
concept finish_handler = requires(Promise& promise) {
    { promise.complete_and_destroy() } noexcept;
};

template <class Tuples> struct single_value;

template <> struct single_value<support::type_list<>> {
    using type = void;
};

template <> struct single_value<support::type_list<std::tuple<>>> {
    using type = void;
};

template <class Value> struct single_value<support::type_list<std::tuple<Value>>> {
    using type = Value;
};

template <class First, class Second, class... Rest>
struct single_value<support::type_list<std::tuple<First, Second, Rest...>>> {
    using type = std::tuple<First, Second, Rest...>;
};

template <class... Tuples>
using single_value_t = single_value<support::unique_types_t<Tuples...>>::type;

template <class Sender, class Env>
using await_result_t = value_types_of_t<Sender, Env, support::decayed_tuple, single_value_t>;

template <class Value> struct value_storage {
    std::optional<Value> value;

    template <class... Args>
    void emplace(Args&&... args) noexcept(std::is_nothrow_constructible_v<Value, Args...>) {
        value.emplace(std::forward<Args>(args)...);
    }

    auto extract() noexcept(std::is_nothrow_move_constructible_v<Value>) -> Value {
        return std::move(*value);
    }
};

template <> struct value_storage<void> {
    void extract() noexcept {}
};

template <class Sender, class Promise>
concept awaitable_sender_for =
    sender_in<Sender, env_of_t<Promise>> && stopped_handler<Promise> && finish_handler<Promise> &&
    requires { typename await_result_t<Sender, env_of_t<Promise>>; } &&
    support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Sender, env_of_t<Promise>>, set_error_t, []<class Error> {
            return direct_error_handler<Promise, Error> ||
                   std::constructible_from<std::decay_t<Error>, Error>;
        }>;

template <class Sender, class Promise> class sender_awaitable {
    using env_type = env_of_t<Promise>;
    using result_type = await_result_t<Sender, env_type>;

    enum class state : std::uint8_t {
        in_start,
        suspended,
        value_ready,
        exception_ready,
        terminated,
    };

    Promise* promise_;
    std::coroutine_handle<Promise> caller_{};
    std::atomic<state> state_{state::in_start};
    [[no_unique_address]] value_storage<result_type> value_{};
    std::exception_ptr exception_{};

    void finish_resume(state completed) noexcept {
        const auto previous = state_.exchange(completed, std::memory_order_acq_rel);
        if (previous == state::suspended) {
            caller_.resume();
        }
    }

    void finish_terminate() noexcept {
        const auto previous = state_.exchange(state::terminated, std::memory_order_acq_rel);
        if (previous == state::suspended) {
            promise_->complete_and_destroy();
        }
    }

    struct receiver {
        using receiver_concept = receiver_tag;
        sender_awaitable* parent;

        auto get_env() const noexcept -> env_type { return execution::get_env(*parent->promise_); }

        void set_value() && noexcept
            requires std::is_void_v<result_type>
        {
            parent->finish_resume(state::value_ready);
        }

        void set_value(auto&&... values) && noexcept
            requires(!std::is_void_v<result_type>) && (sizeof...(values) > 0U) &&
                    std::constructible_from<result_type, decltype(values)...>
        {
            parent->value_.emplace(std::forward<decltype(values)>(values)...);
            parent->finish_resume(state::value_ready);
        }

        void set_error(auto&& error) && noexcept
            requires direct_error_handler<Promise, decltype(error)>
        {
            parent->promise_->unhandled_error(std::forward<decltype(error)>(error));
            parent->finish_terminate();
        }

        void set_error(auto&& error) && noexcept
            requires(!direct_error_handler<Promise, decltype(error)>) &&
                    std::constructible_from<std::decay_t<decltype(error)>, decltype(error)>
        {
            using error_type = std::decay_t<decltype(error)>;
            if constexpr (std::same_as<error_type, std::exception_ptr>) {
                parent->exception_ = std::forward<decltype(error)>(error);
            } else if constexpr (std::same_as<error_type, std::error_code>) {
                parent->exception_ = std::make_exception_ptr(std::system_error(error));
            } else {
                parent->exception_ = std::make_exception_ptr(std::forward<decltype(error)>(error));
            }
            parent->finish_resume(state::exception_ready);
        }

        void set_stopped() && noexcept {
            parent->promise_->unhandled_stopped();
            parent->finish_terminate();
        }
    };

    using operation_type = decltype(execution::connect(std::declval<Sender>(), receiver{}));
    operation_type operation_;

public:
    sender_awaitable(Sender&& sender, Promise& promise) noexcept(
        noexcept(execution::connect(std::forward<Sender>(sender), receiver{})))
        : promise_(&promise),
          operation_(execution::connect(std::forward<Sender>(sender), receiver{this})) {}

    sender_awaitable(const sender_awaitable&) =
        delete ("the awaitable owns its connected operation state");
    sender_awaitable(sender_awaitable&&) =
        delete ("the awaitable receiver retains this awaitable's address");

    bool await_ready() const noexcept { return false; }

    bool await_suspend(std::coroutine_handle<Promise> caller) noexcept {
        caller_ = caller;
        state_.store(state::in_start, std::memory_order_relaxed);
        execution::start(operation_);

        auto expected = state::in_start;
        const bool suspended =
            state_.compare_exchange_strong(expected, state::suspended, std::memory_order_acq_rel);
        if (suspended) {
            return true;
        }
        if (expected == state::terminated) {
            // Copy promise pointer before destroying the coroutine frame (which owns *this).
            auto* promise = promise_;
            promise->complete_and_destroy();
            return true;
        }
        // Synchronous inline completion: return false so the caller resumes without stack growth.
        return false;
    }

    auto await_resume() -> result_type {
        if (exception_) {
            std::rethrow_exception(std::move(exception_));
        }
        return value_.extract();
    }
};

} // namespace detail::awaitable

struct as_awaitable_t {
    constexpr decltype(auto) operator()(detail::awaitable::is_awaitable auto&& awaitable,
                                        auto&) const noexcept {
        return std::forward<decltype(awaitable)>(awaitable);
    }

    template <sender Sender, class Promise>
        requires(!detail::awaitable::is_awaitable<Sender>) &&
                detail::awaitable::awaitable_sender_for<Sender, Promise>
    auto operator()(Sender&& source, Promise& promise) const
        noexcept(noexcept(detail::awaitable::sender_awaitable<Sender, Promise>{
            std::forward<Sender>(source), promise})) {
        return detail::awaitable::sender_awaitable<Sender, Promise>{std::forward<Sender>(source),
                                                                    promise};
    }
};

inline constexpr as_awaitable_t as_awaitable{};

template <class Promise> class with_awaitable_senders {
public:
    template <class Value>
    decltype(auto) await_transform(Value&& value) noexcept(noexcept(
        execution::as_awaitable(std::forward<Value>(value), static_cast<Promise&>(*this)))) {
        return execution::as_awaitable(std::forward<Value>(value), static_cast<Promise&>(*this));
    }
};

} // namespace esp::execution
