// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esp_execution/concepts.hpp"

namespace esp::execution::support {
template <class Derived> struct immovable_operation {
    using operation_state_concept = operation_state_tag;

    constexpr immovable_operation() = default;
    constexpr ~immovable_operation() = default;
    immovable_operation(const immovable_operation&) = delete ("operation states cannot be copied");
    immovable_operation(immovable_operation&&) =
        delete ("operation states cannot be moved after connection");
    immovable_operation&
    operator=(const immovable_operation&) = delete ("operation states cannot be copied");
    immovable_operation&
    operator=(immovable_operation&&) = delete ("operation states cannot be moved after connection");
};

} // namespace esp::execution::support
