// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <tuple>
#include <type_traits>
#include <variant>

#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/meta.hpp"

namespace esp::execution::support {

template <class... Arguments>
concept storable_completion_arguments =
    ((std::is_nothrow_constructible_v<std::decay_t<Arguments>, Arguments> &&
      std::is_nothrow_move_constructible_v<std::decay_t<Arguments>>) &&
     ...);

inline constexpr auto store_completion = []<class Tag, class... Arguments>
    requires storable_completion_arguments<Arguments...>
{ return std::type_identity<std::tuple<Tag, std::decay_t<Arguments>...>>{}; };

template <class Signatures>
concept storable_completions =
    is_completion_signatures<Signatures> &&
    all_completion_signatures_satisfy_v<Signatures, []<class Signature> {
        return completion_signature_transformable<Signature, store_completion>;
    }>;

template <class Signatures>
using decayed_completion_signatures_t =
    map_completion_signatures_t<Signatures, []<class Tag, class... Arguments> {
        return std::type_identity<
            execution::completion_signatures<Tag(std::decay_t<Arguments>...)>>{};
    }>;

template <class Signatures, auto Transform> struct completion_storage;

template <class... Signatures, auto Transform>
    requires(completion_signature_transformable<Signatures, Transform> && ...)
struct completion_storage<completion_signatures<Signatures...>, Transform> {
    using type = concat_unique_into_t<
        std::variant,
        type_list<std::monostate, apply_completion_signature_t<Signatures, Transform>...>>;
};

template <class Signatures, auto Transform>
using completion_storage_t = typename completion_storage<Signatures, Transform>::type;

} // namespace esp::execution::support
