// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <type_traits>

#include "esp_execution/concepts.hpp"

namespace esp::execution::ext {
namespace detail::next {

template <class Stream>
concept member_next = (!std::is_const_v<Stream>) && requires(Stream& stream) {
    { stream.next() } -> execution::sender;
};

} // namespace detail::next

template <class Stream>
concept async_stream = detail::next::member_next<std::remove_reference_t<Stream>>;

struct next_t {
    constexpr decltype(auto) operator()(detail::next::member_next auto& stream) const
        noexcept(noexcept(stream.next())) {
        return stream.next();
    }
};

inline constexpr next_t next{};

} // namespace esp::execution::ext
