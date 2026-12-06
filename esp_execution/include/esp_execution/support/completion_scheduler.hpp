// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <type_traits>
#include <utility>

#include "esp_execution/scheduler.hpp"
#include "esp_execution/support/environment.hpp"

namespace esp::execution::support {

template <class Source, class CompletionTag>
concept has_completion_scheduler = requires(const std::remove_reference_t<Source>& source) {
    execution::get_completion_scheduler<CompletionTag>(execution::get_env(source));
};

template <class Source, class CompletionTag>
    requires has_completion_scheduler<Source, CompletionTag>
using completion_scheduler_of_t =
    std::remove_cvref_t<decltype(execution::get_completion_scheduler<CompletionTag>(
        execution::get_env(std::declval<const std::remove_reference_t<Source>&>())))>;

template <class Query, class... HiddenTags>
concept hidden_completion_scheduler_query =
    (std::same_as<std::remove_cvref_t<Query>, get_completion_scheduler_t<HiddenTags>> || ...);

// Forward all forwarding queries from upstream while suppressing the listed
// completion-scheduler queries, preserving reference-valued environments.
template <class Env, class... HiddenTags> struct completion_scheduler_attributes {
    Env upstream;

    template <class Query, class... Args>
        requires(!hidden_completion_scheduler_query<Query, HiddenTags...>) &&
                forwarding_queryable_with<Env, Query, Args...>
    constexpr decltype(auto) query(Query&& q, Args&&... args) const
        noexcept(noexcept(std::as_const(upstream).query(std::forward<Query>(q),
                                                        std::forward<Args>(args)...))) {
        return std::as_const(upstream).query(std::forward<Query>(q), std::forward<Args>(args)...);
    }
};

template <class... HiddenTags>
constexpr auto hide_completion_scheduler_attributes(const auto& source) noexcept
    requires std::invocable<get_env_t, decltype(source)>
{
    return completion_scheduler_attributes<env_of_t<decltype(source)>, HiddenTags...>{
        execution::get_env(source)};
}

} // namespace esp::execution::support
