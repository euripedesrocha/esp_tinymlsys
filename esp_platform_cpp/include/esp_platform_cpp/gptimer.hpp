// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <sdkconfig.h>

#if CONFIG_GPTIMER_ISR_CACHE_SAFE
#error                                                                                             \
    "platform::gptimer does not yet support CONFIG_GPTIMER_ISR_CACHE_SAFE; disable it to use this adapter"
#endif

#include <chrono>
#include <cstdint>
#include <expected>

#include <driver/gptimer.h>

#include "esp_platform_cpp/resource.hpp"

namespace esp::platform {

class gptimer : private resource<gptimer_new_timer, gptimer_del_timer> {
    using base = resource<gptimer_new_timer, gptimer_del_timer>;
    using base::invoke;

public:
    explicit gptimer(const gptimer_config_t& configuration = {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                                              .direction = GPTIMER_COUNT_UP,
                                                              .resolution_hz = 1'000'000,
                                                              .intr_priority = 0,
                                                              .flags = {}},
                     gptimer_alarm_cb_t handler = nullptr, void* user_context = nullptr)
        pre(configuration.resolution_hz > 0);
    ~gptimer();

    gptimer(const gptimer&) = delete ("the timer uniquely owns its peripheral");
    gptimer(gptimer&&) = delete;
    gptimer& operator=(const gptimer&) = delete ("the timer uniquely owns its peripheral");
    gptimer& operator=(gptimer&&) = delete;

    // As in IDF, stop only stops counting; a callback may still be executing when it returns.
    [[nodiscard]] auto start() noexcept -> std::expected<void, esp_err_t>;
    [[nodiscard]] auto stop() noexcept -> std::expected<void, esp_err_t>;
    [[nodiscard]] auto count() const noexcept -> std::expected<std::uint64_t, esp_err_t>;
    [[nodiscard]] auto set_count(std::uint64_t value) noexcept
        -> std::expected<void, esp_err_t> pre(value <= max_count());
    [[nodiscard]] auto set_alarm(const gptimer_alarm_config_t& alarm) noexcept
        -> std::expected<void, esp_err_t> pre(alarm.alarm_count <= max_count())
            pre(alarm.reload_count <= max_count());
    [[nodiscard]] auto clear_alarm() noexcept -> std::expected<void, esp_err_t>;

    [[nodiscard]] auto resolution_hz() const noexcept -> std::uint32_t { return resolution_hz_; }
    [[nodiscard]] static auto max_count() noexcept -> std::uint64_t;
    [[nodiscard]] auto ticks_for(std::chrono::nanoseconds duration) const noexcept -> std::uint64_t
        pre(duration >= std::chrono::nanoseconds::zero()) pre(ticks_representable(duration));

private:
    [[nodiscard]] auto ticks_representable(std::chrono::nanoseconds duration) const noexcept
        -> bool;
    std::uint32_t resolution_hz_ = 0;
};

} // namespace esp::platform
