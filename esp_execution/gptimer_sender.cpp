// SPDX-License-Identifier: Apache-2.0
#include "esp_execution/idf/gptimer_sender.hpp"

#include <memory>
#include <utility>

namespace esp::execution::idf {

gptimer_source::gptimer_source(freertos::task_context& worker,
                               const gptimer_config_t& configuration)
    : worker_(worker), timer_(configuration, on_alarm, this) {}

auto gptimer_source::alarm_ticks(std::chrono::nanoseconds delay) const noexcept -> std::uint64_t {
    constexpr std::uint64_t ns_per_second = 1'000'000'000;
    const auto nanoseconds = delay.count() > 0 ? static_cast<std::uint64_t>(delay.count()) : 0;
    const auto seconds = nanoseconds / ns_per_second;
    const auto resolution = timer_.resolution_hz();
    const auto maximum = esp::platform::gptimer::max_count();
    if (seconds > maximum / resolution) {
        return 0;
    }
    const auto whole_ticks = seconds * resolution;
    const auto remainder = nanoseconds % ns_per_second;
    const auto fraction = ((remainder * resolution) + ns_per_second - 1) / ns_per_second;
    if (fraction >= maximum - whole_ticks) {
        return 0;
    }
    // Account for the unknown fractional phase of the current counter tick.
    return whole_ticks + fraction + 1;
}

void gptimer_source::arm(const completion& endpoint, std::chrono::nanoseconds delay) noexcept {
    if (pending_ != nullptr) {
        endpoint.set_error(gptimer_alarm_error::busy);
        return;
    }
    if (stop_error_ != ESP_OK) {
        endpoint.set_error(stop_error_);
        return;
    }
    const auto ticks = alarm_ticks(delay);
    if (ticks == 0) {
        endpoint.set_error(gptimer_alarm_error::deadline_out_of_range);
        return;
    }
    if (const auto reset = timer_.set_count(0); !reset) {
        endpoint.set_error(reset.error());
        return;
    }
    const gptimer_alarm_config_t alarm{.alarm_count = ticks, .reload_count = 0, .flags = {}};
    if (const auto configured = timer_.set_alarm(alarm); !configured) {
        endpoint.set_error(configured.error());
        return;
    }

    pending_ = std::addressof(endpoint);
    if (const auto started = timer_.start(); !started) {
        pending_ = nullptr;
        endpoint.set_error(started.error());
    }
}

bool gptimer_source::on_alarm(gptimer_handle_t /*timer*/,
                              const gptimer_alarm_event_data_t* /*event*/, void* context) noexcept {
    auto& self = *static_cast<gptimer_source*>(context);
    freertos::detail::post_to_task_context(self.worker_, context, deliver_alarm);
    return false; // The worker queue requests any required ISR yield.
}

void gptimer_source::deliver_alarm(void* context,
                                   freertos::detail::submission_result outcome) noexcept {
    auto& self = *static_cast<gptimer_source*>(context);
    const auto* endpoint = std::exchange(self.pending_, nullptr);
    if (endpoint == nullptr) {
        return;
    }
    self.stop_error_ = self.timer_.stop().error_or(ESP_OK);
    if (outcome == freertos::detail::submission_result::stopped) {
        endpoint->set_stopped();
    } else if (self.stop_error_ != ESP_OK) {
        endpoint->set_error(self.stop_error_);
    } else if (outcome == freertos::detail::submission_result::queue_full) {
        endpoint->set_error(freertos::schedule_error::queue_full);
    } else {
        endpoint->set_value();
    }
}

} // namespace esp::execution::idf
