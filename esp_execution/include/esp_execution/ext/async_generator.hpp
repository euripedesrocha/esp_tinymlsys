// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <contracts>
#include <coroutine>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/as_awaitable.hpp"
#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/support/basic_sender.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/coroutine.hpp"
#include "esp_execution/support/meta.hpp"

namespace esp::execution::ext {
namespace detail::async_generator {

template <class Type> inline constexpr bool is_with_error_v = false;
template <class Error> inline constexpr bool is_with_error_v<execution::with_error<Error>> = true;

struct end_of_stream_tag {};
struct next_tag {};

template <class Promise> struct next_handle {
    using value_type = typename Promise::stream_value_type;
    using error_types = typename Promise::stream_error_types;
    using outcome_type = typename Promise::stream_outcome_type;

    execution::support::coroutine_handle_owner<Promise>* handle;
};

template <class Value, class Outcome, class Receiver>
void deliver_outcome(void* context, Outcome&& outcome) noexcept {
    auto& receiver = *static_cast<Receiver*>(context);
    std::visit(
        [&receiver](auto&& active) noexcept {
            using active_type = std::decay_t<decltype(active)>;
            if constexpr (std::same_as<active_type, std::monostate> ||
                          std::same_as<active_type, execution::support::stopped_tag>) {
                execution::set_stopped(std::move(receiver));
            } else if constexpr (std::same_as<active_type, end_of_stream_tag>) {
                execution::set_value(std::move(receiver), std::optional<Value>{std::nullopt});
            } else if constexpr (std::same_as<active_type, Value>) {
                execution::set_value(
                    std::move(receiver),
                    std::optional<Value>{std::in_place, std::forward<decltype(active)>(active)});
            } else {
                execution::set_error(std::move(receiver),
                                     std::forward<decltype(active)>(active).error);
            }
        },
        std::move(outcome));
}

} // namespace detail::async_generator
} // namespace esp::execution::ext

namespace esp::execution {

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<ext::detail::async_generator::next_tag, Sndr,
                                               Env...> {
    static consteval auto get() {
        return support::completion_signatures_cat_t<
            completion_signatures<set_value_t(
                std::optional<typename std::remove_cvref_t<support::data_of_t<Sndr>>::value_type>)>,
            typename std::remove_cvref_t<support::data_of_t<Sndr>>::error_types,
            completion_signatures<set_stopped_t()>>{};
    }
};

template <>
struct support::impls_for<ext::detail::async_generator::next_tag> : support::default_impls {
    struct start_fn {
        template <class Handle, class Rcvr>
        void operator()(Handle& state, Rcvr& rcvr) const noexcept pre(state.handle != nullptr) {
            state.handle->resume_with(
                std::addressof(rcvr),
                &ext::detail::async_generator::deliver_outcome<
                    typename Handle::value_type, typename Handle::outcome_type, Rcvr>);
        }
    };

    static constexpr start_fn start{};
};

} // namespace esp::execution

namespace esp::execution::ext {

// Pull-based single-frame async stream coroutine.
// Allocates one coroutine frame for the lifetime of the stream; each next() call
// returns a zero-allocation sender producing std::optional<Value> (std::nullopt on co_return).
template <class Value, class Environment = empty_env>
    requires std::same_as<Value, std::remove_cvref_t<Value>> &&
             std::is_nothrow_move_constructible_v<Value> && std::is_nothrow_destructible_v<Value> &&
             std::is_class_v<Environment> && execution::support::valid_allocator_env<Environment> &&
             execution::support::valid_error_types_env<Environment>
class async_generator {
public:
    using allocator_type = execution::support::allocator_type_t<Environment>;
    using error_types = execution::support::error_signatures_t<Environment>;

private:
    using outcome_type =
        execution::support::coroutine_outcome_t<error_types,
                                                detail::async_generator::end_of_stream_tag, Value>;

public:
    class promise_type
        : public execution::support::sender_promise_base<promise_type, outcome_type, error_types,
                                                         void, allocator_type> {
        using base = execution::support::sender_promise_base<promise_type, outcome_type,
                                                             error_types, void, allocator_type>;

        struct yield_awaiter {
            promise_type* promise;

            bool await_ready() const noexcept { return false; }

            void await_suspend(std::coroutine_handle<promise_type>) const noexcept {
                promise->deliver_suspended();
            }

            void await_resume() const noexcept {}
        };

    public:
        using stream_value_type = Value;
        using stream_error_types = async_generator::error_types;
        using stream_outcome_type = async_generator::outcome_type;

        using base::yield_value;

        auto get_return_object() noexcept -> async_generator {
            return async_generator{std::coroutine_handle<promise_type>::from_promise(*this)};
        }

        void return_void() noexcept {
            this->outcome_.template emplace<detail::async_generator::end_of_stream_tag>();
        }

        template <class Incoming = Value>
            requires(!detail::async_generator::is_with_error_v<std::remove_cvref_t<Incoming>>) &&
                    std::constructible_from<Value, Incoming>
        auto
        yield_value(Incoming&& value) noexcept(std::is_nothrow_constructible_v<Value, Incoming>)
            -> yield_awaiter {
            this->outcome_.template emplace<Value>(std::forward<Incoming>(value));
            return {this};
        }
    };

private:
    using next_handle_type = detail::async_generator::next_handle<promise_type>;
    using next_sender_type =
        execution::support::basic_sender<detail::async_generator::next_tag, next_handle_type>;

    execution::support::coroutine_handle_owner<promise_type> handle_{};

    explicit async_generator(std::coroutine_handle<promise_type> handle) noexcept
        : handle_(handle) {}

public:
    async_generator(async_generator&&) noexcept = default;
    async_generator& operator=(async_generator&&) noexcept = default;
    ~async_generator() = default;

    async_generator(const async_generator&) =
        delete ("an async_generator uniquely owns its coroutine frame");
    async_generator& operator=(const async_generator&) =
        delete ("an async_generator uniquely owns its coroutine frame");

    explicit operator bool() const noexcept { return static_cast<bool>(handle_); }

    auto next() noexcept -> next_sender_type pre(static_cast<bool>(handle_)) {
        return execution::support::make_sender(detail::async_generator::next_tag{},
                                               next_handle_type{std::addressof(handle_)});
    }
};

} // namespace esp::execution::ext
