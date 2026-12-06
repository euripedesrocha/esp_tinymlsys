// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <cstddef>
#include <type_traits>

namespace esp::execution::support {

// C++26 [allocator.requirements.general] simple-allocator exposition-only concept.
template <class Alloc>
concept simple_allocator = std::copy_constructible<std::remove_cvref_t<Alloc>> &&
                           std::equality_comparable<std::remove_cvref_t<Alloc>> &&
                           requires(std::remove_cvref_t<Alloc>& alloc, std::size_t count) {
                               typename std::remove_cvref_t<Alloc>::value_type;
                               {
                                   *alloc.allocate(count)
                               } -> std::same_as<typename std::remove_cvref_t<Alloc>::value_type&>;
                               alloc.deallocate(alloc.allocate(count), count);
                           };

} // namespace esp::execution::support
