// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <utility>

#include "esp_execution/concepts.hpp"

namespace esp::execution {

namespace detail {

template <class Sender, class Receiver>
concept member_connectable =
    sender<Sender> && receiver<Receiver> && requires(Sender&& sender, Receiver&& receiver) {
        {
            std::forward<Sender>(sender).connect(std::forward<Receiver>(receiver))
        } -> operation_state;
    };

template <class Sender, class Receiver>
inline constexpr bool is_nothrow_member_connect_v =
    member_connectable<Sender, Receiver> && requires(Sender&& sender, Receiver&& receiver) {
        { std::forward<Sender>(sender).connect(std::forward<Receiver>(receiver)) } noexcept;
    };

} // namespace detail

struct connect_t {
    constexpr auto operator()(sender auto&& sender, receiver auto&& receiver) const
        noexcept(detail::is_nothrow_member_connect_v<decltype(sender), decltype(receiver)>)
        requires detail::member_connectable<decltype(sender), decltype(receiver)>
    {
        return std::forward<decltype(sender)>(sender).connect(
            std::forward<decltype(receiver)>(receiver));
    }
};

inline constexpr connect_t connect{};

// P2300R10 [exec.snd.concepts]: Sender can be connected to Receiver.
template <class Sender, class Receiver>
concept sender_to =
    sender_in<Sender, env_of_t<Receiver>> &&
    receiver_of<Receiver, completion_signatures_of_t<Sender, env_of_t<Receiver>>> &&
    requires(Sender&& sender, Receiver&& receiver) {
        execution::connect(std::forward<Sender>(sender), std::forward<Receiver>(receiver));
    };

} // namespace esp::execution
