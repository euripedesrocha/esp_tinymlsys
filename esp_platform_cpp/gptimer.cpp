// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include "esp_platform_cpp/gptimer.hpp"

#include <limits>

#include <hal/timer_ll.h>

namespace esp::platform {
namespace {

auto driver_result(esp_err_t result) noexcept -> std::expected<void, esp_err_t> {
    if (result != ESP_OK) {
        return std::unexpected(result);
    }
    return {};
}

} // namespace

gptimer::gptimer(const gptimer_config_t& configuration, gptimer_alarm_cb_t handler,
                 void* user_context)
    : base(&configuration) {
    if (handler != nullptr) {
        const gptimer_event_callbacks_t callbacks{.on_alarm = handler};
        detail::check_resource_result<gptimer_register_event_callbacks>(
            invoke(gptimer_register_event_callbacks, &callbacks, user_context));
    }
    detail::check_resource_result<gptimer_get_resolution>(
        invoke(gptimer_get_resolution, &resolution_hz_));
    contract_assert(resolution_hz_ > 0);
    detail::check_resource_result<gptimer_enable>(invoke(gptimer_enable));
}

gptimer::~gptimer() {
    detail::log_resource_result<gptimer_stop>(invoke(gptimer_stop));
    detail::log_resource_result<gptimer_disable>(invoke(gptimer_disable));
    // The base deletes the native timer and its interrupt resources.
}

auto gptimer::max_count() noexcept -> std::uint64_t {
    return std::numeric_limits<std::uint64_t>::max() >> (64 - TIMER_LL_COUNTER_BIT_WIDTH);
}

auto gptimer::ticks_representable(std::chrono::nanoseconds duration) const noexcept -> bool {
    constexpr std::uint64_t nanoseconds_per_second = 1'000'000'000;
    const auto ns = static_cast<std::uint64_t>(duration.count());
    const auto seconds = ns / nanoseconds_per_second;
    const auto maximum = max_count();
    if (seconds > maximum / resolution_hz_) {
        return false;
    }
    const auto fraction = ns % nanoseconds_per_second;
    const auto fractional_ticks =
        (fraction * resolution_hz_ + nanoseconds_per_second - 1) / nanoseconds_per_second;
    return fractional_ticks <= maximum - seconds * resolution_hz_;
}

auto gptimer::ticks_for(std::chrono::nanoseconds duration) const noexcept -> std::uint64_t {
    constexpr std::uint64_t nanoseconds_per_second = 1'000'000'000;
    const auto ns = static_cast<std::uint64_t>(duration.count());
    const auto seconds = ns / nanoseconds_per_second;
    const auto fraction = ns % nanoseconds_per_second;
    // The remainder product fits uint64_t even at the maximum uint32_t rate.
    const auto fractional_ticks =
        ((fraction * resolution_hz_) + nanoseconds_per_second - 1) / nanoseconds_per_second;
    const auto whole_ticks = seconds * resolution_hz_;
    return whole_ticks + fractional_ticks;
}

auto gptimer::start() noexcept -> std::expected<void, esp_err_t> {
    return driver_result(invoke(gptimer_start));
}

auto gptimer::stop() noexcept -> std::expected<void, esp_err_t> {
    return driver_result(invoke(gptimer_stop));
}

auto gptimer::count() const noexcept -> std::expected<std::uint64_t, esp_err_t> {
    std::uint64_t value = 0;
    const auto result = invoke(gptimer_get_raw_count, &value);
    if (result != ESP_OK) {
        return std::unexpected(result);
    }
    return value;
}

auto gptimer::set_count(std::uint64_t value) noexcept -> std::expected<void, esp_err_t> {
    return driver_result(invoke(gptimer_set_raw_count, value));
}

auto gptimer::set_alarm(const gptimer_alarm_config_t& alarm) noexcept
    -> std::expected<void, esp_err_t> {
    return driver_result(invoke(gptimer_set_alarm_action, &alarm));
}

auto gptimer::clear_alarm() noexcept -> std::expected<void, esp_err_t> {
    return driver_result(invoke(gptimer_set_alarm_action, nullptr));
}

} // namespace esp::platform
