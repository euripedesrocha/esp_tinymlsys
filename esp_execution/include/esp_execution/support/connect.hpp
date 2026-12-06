// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <utility>

#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"

namespace esp::execution::support {

template <class Env> struct connect_probe_receiver {
    using receiver_concept = receiver_tag;

    Env get_env() const noexcept { std::unreachable(); }
    void set_value(auto&&...) && noexcept;
    void set_error(auto&&) && noexcept;
    void set_stopped() && noexcept;
};

template <class Sender, class Env = empty_env>
concept connectable_in = requires(Sender&& sender) {
    execution::connect(std::forward<Sender>(sender), connect_probe_receiver<Env>{});
};

template <class Sender, class Env = empty_env>
concept nothrow_connectable_in = requires(Sender&& sender) {
    { execution::connect(std::forward<Sender>(sender), connect_probe_receiver<Env>{}) } noexcept;
};

} // namespace esp::execution::support
