// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <contracts>
#include <coroutine>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/affine.hpp"
#include "esp_execution/as_awaitable.hpp"
#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_execution/support/allocator.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/coroutine.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/meta.hpp"

namespace esp::execution {
namespace detail::task {

template <class Env>
concept valid_start_scheduler_env = (!requires { typename Env::start_scheduler_type; }) ||
                                    scheduler<typename Env::start_scheduler_type>;

template <class Target, auto Query, class Env>
concept constructible_from_query =
    std::invocable<decltype(Query), const std::remove_reference_t<Env>&> &&
    std::constructible_from<
        Target, std::invoke_result_t<decltype(Query), const std::remove_reference_t<Env>&>>;

template <class Target, auto Query, class Env>
concept valid_from_query =
    constructible_from_query<Target, Query, Env> || std::default_initializable<Target>;

template <class TaskEnv, class RcvrEnv>
concept valid_environment_for =
    std::constructible_from<TaskEnv, const std::remove_reference_t<RcvrEnv>&> ||
    std::default_initializable<TaskEnv>;

template <class Target, auto Query, class Env>
    requires constructible_from_query<Target, Query, Env>
auto make_from_query(const Env& env) noexcept(noexcept(Target(Query(env)))) -> Target {
    return Target(Query(env));
}

template <class Target, auto Query, class Env>
    requires(!constructible_from_query<Target, Query, Env>) && std::default_initializable<Target>
auto make_from_query(const Env&) noexcept(std::is_nothrow_default_constructible_v<Target>)
    -> Target {
    return Target();
}

template <class TaskEnv, class RcvrEnv>
    requires std::constructible_from<TaskEnv, const RcvrEnv&>
auto make_environment(const RcvrEnv& env) noexcept(
    std::is_nothrow_constructible_v<TaskEnv, const RcvrEnv&>) -> TaskEnv {
    return TaskEnv(env);
}

template <class TaskEnv, class RcvrEnv>
    requires(!std::constructible_from<TaskEnv, const RcvrEnv&>) &&
            std::default_initializable<TaskEnv>
auto make_environment(const RcvrEnv&) noexcept(std::is_nothrow_default_constructible_v<TaskEnv>)
    -> TaskEnv {
    return TaskEnv();
}

template <class Allocator, class StartScheduler, class Environment> struct task_context {
    [[no_unique_address]] Allocator allocator;
    [[no_unique_address]] StartScheduler start_scheduler;
    [[no_unique_address]] Environment environment;
};

struct value_void_tag {};

template <class Derived, class Value, class Outcome, class ErrorSignatures, class Context,
          class Allocator>
class promise_base
    : public support::sender_promise_base<Derived, Outcome, ErrorSignatures, Context, Allocator> {
public:
    template <class Incoming = Value>
        requires std::constructible_from<Value, Incoming>
    void return_value(Incoming&& value) noexcept(std::is_nothrow_constructible_v<Value, Incoming>) {
        this->outcome_.template emplace<Value>(std::forward<Incoming>(value));
    }
};

template <class Derived, class Outcome, class ErrorSignatures, class Context, class Allocator>
class promise_base<Derived, void, Outcome, ErrorSignatures, Context, Allocator>
    : public support::sender_promise_base<Derived, Outcome, ErrorSignatures, Context, Allocator> {
public:
    void return_void() noexcept { this->outcome_.template emplace<value_void_tag>(); }
};

} // namespace detail::task

// Lazy single-shot C++26 coroutine sender (P3552R3 + P3941R4 + P3980R1 + P4151R1).
// Allocates one coroutine frame on creation; co_awaiting plain senders embeds
// their operation states inside that frame with zero per-await allocations.
// Defaults start_scheduler_type to inline_scheduler (zero hidden heap allocation).
template <class Value = void, class Environment = empty_env>
    requires(std::is_void_v<Value> || (std::same_as<Value, std::remove_cvref_t<Value>> &&
                                       std::is_nothrow_move_constructible_v<Value> &&
                                       std::is_nothrow_destructible_v<Value>)) &&
            std::is_class_v<Environment> && support::valid_allocator_env<Environment> &&
            detail::task::valid_start_scheduler_env<Environment> &&
            support::valid_error_types_env<Environment>
class task {
    // Embedded-first default: inline_scheduler (zero heap allocation, zero type erasure).
    // Users opt into scheduler affinity via Environment::start_scheduler_type.
    static consteval auto start_scheduler_type_for() {
        if constexpr (requires { typename Environment::start_scheduler_type; }) {
            return std::type_identity<typename Environment::start_scheduler_type>{};
        } else {
            return std::type_identity<inline_scheduler>{};
        }
    }

public:
    using sender_concept = sender_tag;
    using allocator_type = support::allocator_type_t<Environment>;
    using start_scheduler_type = decltype(start_scheduler_type_for())::type;
    using error_types = support::error_signatures_t<Environment>;

private:
    using value_entry =
        std::conditional_t<std::is_void_v<Value>, detail::task::value_void_tag, Value>;
    using outcome_type = support::coroutine_outcome_t<error_types, value_entry>;
    using context_type =
        detail::task::task_context<allocator_type, start_scheduler_type, Environment>;

    static consteval auto value_signatures_for() {
        if constexpr (std::is_void_v<Value>) {
            return std::type_identity<execution::completion_signatures<set_value_t()>>{};
        } else {
            return std::type_identity<execution::completion_signatures<set_value_t(Value)>>{};
        }
    }
    using value_signatures = decltype(value_signatures_for())::type;

public:
    using completion_signatures =
        support::completion_signatures_cat_t<value_signatures, error_types,
                                             execution::completion_signatures<set_stopped_t()>>;

    class promise_type
        : public detail::task::promise_base<promise_type, Value, outcome_type, error_types,
                                            context_type, allocator_type> {
        using base = detail::task::promise_base<promise_type, Value, outcome_type, error_types,
                                                context_type, allocator_type>;

    public:
        struct promise_env {
            const context_type* context;

            auto query(get_start_scheduler_t) const noexcept -> start_scheduler_type
                pre(context != nullptr) {
                return context->start_scheduler;
            }

            auto query(get_allocator_t) const noexcept -> allocator_type pre(context != nullptr) {
                return context->allocator;
            }

            template <class Query, class... Args>
                requires(!std::same_as<std::remove_cvref_t<Query>, get_start_scheduler_t>) &&
                        (!std::same_as<std::remove_cvref_t<Query>, get_allocator_t>) &&
                        support::forwarding_queryable_with<Environment, Query, Args...>
            decltype(auto) query(Query&& tag, Args&&... args) const
                noexcept(noexcept(std::as_const(context->environment)
                                      .query(std::forward<Query>(tag),
                                             std::forward<Args>(args)...))) {
                // GCC 16.2 ICEs on pre(...) on variadic member templates of nested classes.
                contract_assert(context != nullptr);
                return std::as_const(context->environment)
                    .query(std::forward<Query>(tag), std::forward<Args>(args)...);
            }
        };

        auto get_return_object() noexcept -> task {
            return task{std::coroutine_handle<promise_type>::from_promise(*this)};
        }

        auto get_env() const noexcept -> promise_env pre(this->context() != nullptr) {
            return {this->context()};
        }

        // C++26 [task.promise] p6: zero-cost pass-through for inline_scheduler (via
        // with_awaitable_senders); otherwise enforces scheduler affinity via execution::affine.
        using base::await_transform;

        template <sender Sender>
            requires(!std::same_as<start_scheduler_type, inline_scheduler>)
        decltype(auto) await_transform(Sender&& source) noexcept(noexcept(
            execution::as_awaitable(execution::affine(std::forward<Sender>(source)), *this))) {
            return execution::as_awaitable(execution::affine(std::forward<Sender>(source)), *this);
        }
    };

private:
    template <receiver Receiver>
    class operation : public support::immovable_operation<operation<Receiver>>,
                      private context_type {
        support::coroutine_handle_owner<promise_type> handle_;
        [[no_unique_address]] Receiver receiver_;

        static void deliver_outcome(context_type* context, outcome_type&& outcome) noexcept {
            auto* self = static_cast<operation*>(context);
            std::visit(
                [self](auto&& active) noexcept {
                    using active_type = std::decay_t<decltype(active)>;
                    if constexpr (std::same_as<active_type, std::monostate> ||
                                  std::same_as<active_type, support::stopped_tag>) {
                        execution::set_stopped(std::move(self->receiver_));
                    } else if constexpr (std::same_as<active_type, detail::task::value_void_tag>) {
                        execution::set_value(std::move(self->receiver_));
                    } else if constexpr (std::same_as<active_type, Value>) {
                        execution::set_value(std::move(self->receiver_),
                                             std::forward<decltype(active)>(active));
                    } else {
                        execution::set_error(std::move(self->receiver_),
                                             std::forward<decltype(active)>(active).error);
                    }
                },
                std::move(outcome));
        }

    public:
        template <class IncomingReceiver>
            requires std::constructible_from<Receiver, IncomingReceiver>
        operation(std::coroutine_handle<promise_type> handle, IncomingReceiver&& receiver) noexcept(
            noexcept(detail::task::make_from_query<allocator_type, execution::get_allocator>(
                execution::get_env(receiver))) &&
            noexcept(
                detail::task::make_from_query<start_scheduler_type, execution::get_start_scheduler>(
                    execution::get_env(receiver))) &&
            noexcept(detail::task::make_environment<Environment>(execution::get_env(receiver))) &&
            std::is_nothrow_constructible_v<Receiver, IncomingReceiver>)
            : context_type{
                  detail::task::make_from_query<allocator_type, execution::get_allocator>(
                      execution::get_env(receiver)),
                  detail::task::make_from_query<start_scheduler_type,
                                                execution::get_start_scheduler>(
                      execution::get_env(receiver)),
                  detail::task::make_environment<Environment>(execution::get_env(receiver)),
              },
              handle_(handle), receiver_(std::forward<IncomingReceiver>(receiver)) {}

        void start() & noexcept { handle_.resume_with(this, &deliver_outcome); }
    };

    support::coroutine_handle_owner<promise_type> handle_{};

    explicit task(std::coroutine_handle<promise_type> handle) noexcept : handle_(handle) {}

public:
    task(task&&) noexcept = default;
    task& operator=(task&&) noexcept = default;
    ~task() = default;

    task(const task&) = delete ("a coroutine task uniquely owns its frame");
    task& operator=(const task&) = delete ("a coroutine task uniquely owns its frame");

    auto get_env() const noexcept -> empty_env { return {}; }

    auto connect(detail::receiver_for_sender<task> auto&& receiver) && noexcept(
        std::is_nothrow_constructible_v<operation<std::decay_t<decltype(receiver)>>,
                                        std::coroutine_handle<promise_type>, decltype(receiver)>)
        -> operation<std::decay_t<decltype(receiver)>>
        requires detail::task::valid_from_query<allocator_type, execution::get_allocator,
                                                env_of_t<decltype(receiver)>> &&
                 detail::task::valid_from_query<start_scheduler_type,
                                                execution::get_start_scheduler,
                                                env_of_t<decltype(receiver)>> &&
                 detail::task::valid_environment_for<Environment, env_of_t<decltype(receiver)>>
    pre(static_cast<bool>(handle_)) {
        return operation<std::decay_t<decltype(receiver)>>{
            handle_.release(), std::forward<decltype(receiver)>(receiver)};
    }
};

} // namespace esp::execution
