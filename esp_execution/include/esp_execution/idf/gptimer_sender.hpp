// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <chrono>
#include <concepts>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/continues_on.hpp"
#include "esp_execution/ext/callback_sender.hpp"
#include "esp_platform_cpp/gptimer.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/starts_on.hpp"

namespace esp::execution::idf {

enum class gptimer_alarm_error : std::uint8_t { busy, deadline_out_of_range };

class gptimer_source {
public:
    using completion_signatures =
        execution::completion_signatures<set_value_t(), set_error_t(esp_err_t),
                                         set_error_t(gptimer_alarm_error),
                                         set_error_t(freertos::schedule_error), set_stopped_t()>;
    using alarm_outcome = std::variant<std::monostate, esp_err_t, gptimer_alarm_error,
                                       freertos::schedule_error, set_stopped_t>;
    using completion = ext::callback_node<alarm_outcome>;

    explicit gptimer_source(freertos::task_context& worker,
                            const gptimer_config_t& configuration = {
                                .clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                .direction = GPTIMER_COUNT_UP,
                                .resolution_hz = 1'000'000,
                                .intr_priority = 0,
                                .flags = {}}) pre(configuration.direction == GPTIMER_COUNT_UP);
    ~gptimer_source() = default;

    gptimer_source(const gptimer_source&) = delete ("the source uniquely owns its timer");
    gptimer_source(gptimer_source&&) = delete ("the timer ISR retains the source's address");
    gptimer_source&
    operator=(const gptimer_source&) = delete ("the source uniquely owns its timer");
    gptimer_source&
    operator=(gptimer_source&&) = delete ("the timer ISR retains the source's address");

    auto after(std::chrono::nanoseconds delay) noexcept {
        return execution::starts_on(worker_.get_scheduler(),
                                    ext::from_callback(alarm_request{this, delay}));
    }

private:
    struct alarm_request {
        using state_type = alarm_request;
        using completion_signatures = gptimer_source::completion_signatures;
        using outcome_type = alarm_outcome;
        gptimer_source* source;
        std::chrono::nanoseconds delay;

        void start(completion& endpoint) noexcept { source->arm(endpoint, delay); }

        static void deliver(auto&& receiver, alarm_outcome&& outcome) noexcept {
            std::visit(
                [&]<class Value>(Value&& value) noexcept {
                    if constexpr (std::same_as<std::remove_cvref_t<Value>, std::monostate>) {
                        execution::set_value(std::move(receiver));
                    } else if constexpr (std::same_as<std::remove_cvref_t<Value>, set_stopped_t>) {
                        execution::set_stopped(std::move(receiver));
                    } else {
                        execution::set_error(std::move(receiver), std::forward<Value>(value));
                    }
                },
                std::move(outcome));
        }
    };

    static bool on_alarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t* event,
                         void* context) noexcept;
    static void deliver_alarm(void* context, freertos::detail::submission_result outcome) noexcept;
    void arm(completion& endpoint, std::chrono::nanoseconds delay) noexcept;
    auto alarm_ticks(std::chrono::nanoseconds delay) const noexcept -> std::uint64_t;

    freertos::task_context& worker_;
    completion* pending_ = nullptr;
    esp_err_t stop_error_ = ESP_OK;
    esp::platform::gptimer timer_;
};

/** Wait for a one-shot alarm on the source worker, then continue on destination. */
auto schedule_after(gptimer_source& source, std::chrono::nanoseconds delay,
                    execution::scheduler auto destination) {
    return source.after(delay) | execution::continues_on(std::move(destination));
}

} // namespace esp::execution::idf
