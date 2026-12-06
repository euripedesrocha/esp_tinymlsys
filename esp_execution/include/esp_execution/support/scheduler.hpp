// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <type_traits>

#include "esp_execution/scheduler.hpp"

namespace esp::execution::support {

template <class Env>
concept has_start_scheduler =
    std::invocable<get_start_scheduler_t, const std::remove_reference_t<Env>&>;

template <class Env>
    requires has_start_scheduler<Env>
using start_scheduler_of_t = std::remove_cvref_t<
    std::invoke_result_t<get_start_scheduler_t, const std::remove_reference_t<Env>&>>;

template <class Env>
concept has_infallible_start_scheduler =
    has_start_scheduler<Env> && execution::infallible_scheduler<start_scheduler_of_t<Env>, Env>;

} // namespace esp::execution::support
