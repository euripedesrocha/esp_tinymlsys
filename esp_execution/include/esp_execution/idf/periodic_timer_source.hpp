// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <chrono>
#include <contracts>
#include <cstdint>
#include <system_error>
#include <utility>

#include "esp_execution/freertos/isr_latch.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_platform_cpp/error.hpp"
#include "esp_platform_cpp/gptimer.hpp"

namespace esp::execution::idf {

// Own a count-up timer configured explicitly by the caller and deliver ticks
// onto destination via a zero-allocation latch. Construction starts the timer
// once; native timer teardown precedes destruction of the latch.
template <execution::scheduler Destination>
class periodic_timer_source : private freertos::isr_latch<std::uint64_t> {
    using base = freertos::isr_latch<std::uint64_t>;

    [[no_unique_address]] Destination destination_;
    esp::platform::gptimer timer_;

    static bool on_alarm(gptimer_handle_t, const gptimer_alarm_event_data_t* event,
                         void* context) noexcept {
        static_cast<periodic_timer_source*>(context)->notify(event->count_value);
        return false;
    }

public:
    periodic_timer_source(const gptimer_config_t& configuration, std::chrono::nanoseconds interval,
                          Destination destination) pre(interval > std::chrono::nanoseconds::zero())
        pre(configuration.direction == GPTIMER_COUNT_UP)
        : destination_(std::move(destination)), timer_(configuration, on_alarm, this) {
        const auto ticks = timer_.ticks_for(interval);
        const gptimer_alarm_config_t alarm{
            .alarm_count = ticks, .reload_count = 0, .flags = {.auto_reload_on_alarm = true}};
        auto result = timer_.set_count(0);
        if (result) {
            result = timer_.set_alarm(alarm);
        }
        if (result) {
            result = timer_.start();
        }
        if (!result) {
            throw std::system_error(esp::platform::make_error_code(result.error()),
                                    "configure periodic timer");
        }
    }

    periodic_timer_source(const periodic_timer_source&) =
        delete ("the source uniquely owns its timer");
    periodic_timer_source(periodic_timer_source&&) =
        delete ("the timer ISR retains the source's address");
    periodic_timer_source&
    operator=(const periodic_timer_source&) = delete ("the source uniquely owns its timer");
    periodic_timer_source&
    operator=(periodic_timer_source&&) = delete ("the timer ISR retains the source's address");

    auto async_wait() noexcept { return base::async_wait(destination_); }
};

} // namespace esp::execution::idf
