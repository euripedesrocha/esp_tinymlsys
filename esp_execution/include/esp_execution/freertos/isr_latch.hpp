// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <utility>

#include "esp_execution/continues_on.hpp"
#include "esp_execution/ext/callback_sender.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_freertos_cpp/critical_section.hpp"

namespace esp::execution::freertos {

using isr_latch_error = ext::callback_error;

template <class Event>
concept isr_latch_event = ext::callback_event<Event>;

template <isr_latch_event Event = void>
class isr_latch : private ext::callback_rendezvous<esp::freertos::spinlock, Event,
                                                   ext::callback_idle_policy::latch> {
    using base =
        ext::callback_rendezvous<esp::freertos::spinlock, Event, ext::callback_idle_policy::latch>;

public:
    using completion_signatures = typename base::wait_signatures;

    isr_latch() noexcept = default;
    isr_latch(const isr_latch&) = delete ("an ISR latch uniquely owns its pending state");
    isr_latch(isr_latch&&) =
        delete ("native ISRs retain the latch's address; move its unique owner");
    isr_latch&
    operator=(const isr_latch&) = delete ("an ISR latch uniquely owns its pending state");
    isr_latch& operator=(isr_latch&&) =
        delete ("native ISRs retain the latch's address; move its unique owner");

    using base::notify;

    // Borrow this latch for one asynchronous wait and transition completion onto destination.
    auto async_wait(execution::scheduler auto destination) noexcept {
        return base::async_wait() | execution::continues_on(std::move(destination));
    }

    // Lazily run activate() on execution::start(op), then deliver completion onto destination.
    auto async_wait(execution::scheduler auto destination, auto activate) noexcept
        requires requires(base& rendezvous) { rendezvous.async_wait(std::move(activate)); }
    {
        return base::async_wait(std::move(activate)) |
               execution::continues_on(std::move(destination));
    }
};

} // namespace esp::execution::freertos
