// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <cstdint>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"
#include "esp_execution/idf/gpio_source.hpp"
#include "esp_execution/idf/periodic_timer_source.hpp"

namespace {
namespace ex = esp::execution;
}

TEST_CASE("Periodic GPTimer latches alarms while busy and delivers ticks on the worker task",
          "[idf][gptimer][latch]") {
    const gptimer_config_t timer_configuration{.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                               .direction = GPTIMER_COUNT_UP,
                                               .resolution_hz = 1'000'000,
                                               .intr_priority = 0,
                                               .flags = {}};
    ex::freertos::task_context worker{{.name = "periodic-test", .queue_capacity = 4}};
    ex::idf::periodic_timer_source timer{timer_configuration, std::chrono::milliseconds{5},
                                         worker.get_scheduler()};
    // Alarms arriving before the first wait coalesce in the latch.
    vTaskDelay(pdMS_TO_TICKS(25));
    bool failed = false;
    bool from_isr = false;
    unsigned received = 0;
    auto work = timer.async_wait() | ex::then([&](std::uint64_t) noexcept {
                    from_isr |= xPortInIsrContext();
                    ++received;
                }) |
                ex::ext::repeat_n(5) | ex::upon_error([&](auto) noexcept { failed = true; });
    REQUIRE(ex::freertos::wait(std::move(work)));
    REQUIRE_FALSE(failed);
    REQUIRE_FALSE(from_isr);
    REQUIRE(received == 5);
}

TEST_CASE("GPIO activation is explicit and coalesced interrupts complete on the worker task",
          "[idf][gpio][latch]") {
    constexpr auto pin = GPIO_NUM_1;
    ESP_ERROR_CHECK(gpio_reset_pin(pin));
    ESP_ERROR_CHECK(gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_level(pin, 0));
    ESP_ERROR_CHECK(gpio_set_intr_type(pin, GPIO_INTR_DISABLE));
    ex::freertos::task_context worker{{.name = "gpio-test", .queue_capacity = 4}};
    bool failed = false;
    bool from_isr = false;
    unsigned received = 0;
    {
        ex::idf::gpio_interrupt_source notifications{pin, GPIO_INTR_POSEDGE,
                                                     worker.get_scheduler()};

        // An edge before enable() must not latch a notification.
        ESP_ERROR_CHECK(gpio_set_level(pin, 1));
        vTaskDelay(TickType_t{1});
        ESP_ERROR_CHECK(gpio_set_level(pin, 0));

        REQUIRE(notifications.enable().has_value());

        // Multiple rising edges before async_wait() coalesce into a single latched wake-up.
        ESP_ERROR_CHECK(gpio_set_level(pin, 1));
        vTaskDelay(TickType_t{1});
        ESP_ERROR_CHECK(gpio_set_level(pin, 0));
        ESP_ERROR_CHECK(gpio_set_level(pin, 1));
        vTaskDelay(TickType_t{1});
        ESP_ERROR_CHECK(gpio_set_level(pin, 0));

        auto first_wait = notifications.async_wait() | ex::then([&]() noexcept {
                              from_isr |= xPortInIsrContext();
                              ++received;
                          }) |
                          ex::upon_error([&](auto) noexcept { failed = true; });
        REQUIRE(ex::freertos::wait(std::move(first_wait)));
        REQUIRE_FALSE(failed);
        REQUIRE_FALSE(from_isr);
        REQUIRE(received == 1);

        // A live edge arriving after async_wait() starts wakes the worker directly.
        auto second_wait = notifications.async_wait() | ex::then([&]() noexcept {
                               from_isr |= xPortInIsrContext();
                               ++received;
                           }) |
                           ex::upon_error([&](auto) noexcept { failed = true; });
        ex::freertos::task_context trigger{{.name = "gpio-trigger", .queue_capacity = 2}};
        auto pulse = ex::schedule(trigger.get_scheduler()) | ex::then([&]() noexcept {
                         vTaskDelay(TickType_t{1});
                         ESP_ERROR_CHECK(gpio_set_level(pin, 1));
                     }) |
                     ex::upon_error([](auto) noexcept { std::abort(); }) |
                     ex::upon_stopped([]() noexcept { std::abort(); });
        struct noop_receiver {
            using receiver_concept = ex::receiver_tag;
            void set_value() && noexcept {}
        };
        auto trigger_op = ex::connect(std::move(pulse), noop_receiver{});
        ex::start(trigger_op);

        REQUIRE(ex::freertos::wait(std::move(second_wait)));
        trigger.finish();
    }
    ESP_ERROR_CHECK(gpio_reset_pin(pin));
    REQUIRE_FALSE(failed);
    REQUIRE_FALSE(from_isr);
    REQUIRE(received == 2);
}
