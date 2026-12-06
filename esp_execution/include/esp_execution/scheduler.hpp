// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/support/operation_state.hpp"

namespace esp::execution {

namespace detail {

template <class Env, class Tag>
concept scheduler_provider = requires(const std::remove_reference_t<Env>& env, const Tag& tag) {
    { auto(env.query(tag)) } noexcept -> scheduler;
};

} // namespace detail

struct get_scheduler_t {
    constexpr auto query(forwarding_query_t) const noexcept -> bool { return true; }

    constexpr auto
    operator()(const detail::scheduler_provider<get_scheduler_t> auto& env) const noexcept {
        return auto(env.query(*this));
    }
};

inline constexpr get_scheduler_t get_scheduler{};

// C++26 [exec.get.start.scheduler] (P3941R4): asks for the scheduler an operation
// will be or was started on. Intentionally has no fallback to get_scheduler.
struct get_start_scheduler_t {
    constexpr auto query(forwarding_query_t) const noexcept -> bool { return true; }

    constexpr auto
    operator()(const detail::scheduler_provider<get_start_scheduler_t> auto& env) const noexcept {
        return auto(env.query(*this));
    }
};

inline constexpr get_start_scheduler_t get_start_scheduler{};

template <class CompletionTag> struct get_completion_scheduler_t {
    constexpr auto query(forwarding_query_t) const noexcept -> bool { return true; }

    constexpr auto operator()(
        const detail::completion_scheduler_provider<CompletionTag> auto& env) const noexcept {
        return auto(env.query(*this));
    }
};

template <class CompletionTag>
inline constexpr get_completion_scheduler_t<CompletionTag> get_completion_scheduler{};

struct schedule_t {
    constexpr decltype(auto) operator()(scheduler auto&& scheduler) const
        noexcept(noexcept(std::forward<decltype(scheduler)>(scheduler).schedule())) {
        return std::forward<decltype(scheduler)>(scheduler).schedule();
    }
};

inline constexpr schedule_t schedule{};

template <scheduler Scheduler>
using schedule_result_t = decltype(schedule(std::declval<Scheduler>()));

// C++26 [exec.sched] (P3941R4) infallible-scheduler: schedule(sch) completes
// exclusively with set_value_t() in Env.
template <class Scheduler, class Env = empty_env>
concept infallible_scheduler =
    scheduler<Scheduler> && sender_in<schedule_result_t<Scheduler>, Env> &&
    std::same_as<completion_signatures<set_value_t()>,
                 completion_signatures_of_t<schedule_result_t<Scheduler>, Env>>;

// C++26 [exec.inline.scheduler]: infallible zero-overhead inline scheduler.
class inline_scheduler {
    template <class Receiver>
    class inline_state : public support::immovable_operation<inline_state<Receiver>> {
        [[no_unique_address]] Receiver receiver_;

    public:
        constexpr explicit inline_state(auto&& receiver) noexcept(
            std::is_nothrow_constructible_v<Receiver, decltype(receiver)>)
            : receiver_(std::forward<decltype(receiver)>(receiver)) {}

        constexpr void start() & noexcept { execution::set_value(std::move(receiver_)); }
    };

    class inline_sender {
    public:
        using sender_concept = sender_tag;

        using completion_signatures = execution::completion_signatures<set_value_t()>;

        constexpr auto get_env() const noexcept {
            return prop{get_completion_scheduler<set_value_t>, inline_scheduler{}};
        }

        constexpr auto affine() const noexcept -> inline_sender { return {}; }

        constexpr auto
        connect(detail::receiver_for_sender<inline_sender> auto&& receiver) const noexcept(
            std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)>)
            -> inline_state<std::decay_t<decltype(receiver)>> {
            return inline_state<std::decay_t<decltype(receiver)>>{
                std::forward<decltype(receiver)>(receiver)};
        }
    };

public:
    using scheduler_concept = scheduler_tag;

    constexpr auto schedule() const noexcept -> inline_sender { return {}; }

    constexpr auto operator==(const inline_scheduler&) const noexcept -> bool = default;
};

} // namespace esp::execution
