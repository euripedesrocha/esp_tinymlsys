// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <type_traits>
#include <utility>

#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"

namespace esp::execution::support {

template <class Env> struct connect_probe_receiver {
    using receiver_concept = receiver_tag;
    // Non-empty like real adaptor internal receivers (which hold an operation*).
    void* probe_state = nullptr;

    Env get_env() const noexcept { std::unreachable(); }
    void set_value(auto&&...) && noexcept;
    void set_error(auto&&) && noexcept;
    void set_stopped() && noexcept;
};

template <class Sender, class Env = empty_env>
concept connectable_in = std::invocable<connect_t, Sender, connect_probe_receiver<Env>>;

template <class Sender, class Env = empty_env>
concept nothrow_connectable_in =
    std::is_nothrow_invocable_v<connect_t, Sender, connect_probe_receiver<Env>>;

} // namespace esp::execution::support
