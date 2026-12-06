// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <contracts>
#include <cstdint>
#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_system.h>
#include "esp_execution.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"
#include "esp_execution/idf/periodic_timer_source.hpp"

void handle_contract_violation(const std::contracts::contract_violation&) noexcept {
    esp_system_abort("Contract violation");
}

namespace {
constexpr auto led_gpio = GPIO_NUM_21;
constexpr auto blink_interval = std::chrono::milliseconds{100};
constexpr std::size_t toggle_limit = 0; // Zero runs continuously.
} // namespace

extern "C" void app_main() {
    namespace ex = esp::execution;
    ESP_LOGI("periodic-blink", "Blink limit: %u toggles (0 = continuous)",
             static_cast<unsigned>(toggle_limit));
    const gptimer_config_t timer_configuration{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                               .direction = GPTIMER_COUNT_UP,
                                               .resolution_hz = 1'000'000,
                                               .intr_priority = 0,
                                               .flags = {}};
    ex::freertos::task_context worker{{.name = "periodic-blink", .queue_capacity = 4}};
    ESP_ERROR_CHECK(gpio_reset_pin(led_gpio));
    ESP_ERROR_CHECK(gpio_set_direction(led_gpio, GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_level(led_gpio, 1)); // Start with the active-low LED off.
    ex::idf::periodic_timer_source timer{timer_configuration, blink_interval,
                                         worker.get_scheduler()};
    bool on = false;
    std::size_t ticks = 0;
    auto work = timer.async_wait() | ex::then([&](std::uint64_t) noexcept {
                    on = !on;
                    ESP_ERROR_CHECK(gpio_set_level(led_gpio, on ? 0 : 1));
                    ++ticks;
                    ESP_LOGI("periodic-blink", "LED %s on %s, tick %u", on ? "on" : "off",
                             pcTaskGetName(nullptr), static_cast<unsigned>(ticks));
                }) |
                ex::ext::repeat_until(
                    [&]() noexcept { return toggle_limit != 0 && ticks >= toggle_limit; });
    bool failed = false;
    const auto result =
        ex::freertos::wait(std::move(work) | ex::upon_error([&](auto) noexcept { failed = true; }));
    ESP_ERROR_CHECK((result.has_value() && !failed) ? ESP_OK : ESP_FAIL);
    ESP_LOGI("periodic-blink", "Periodic pipeline completed");
}
