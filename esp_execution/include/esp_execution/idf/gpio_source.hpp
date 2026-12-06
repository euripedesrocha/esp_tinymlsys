// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <contracts>
#include <expected>
#include <system_error>
#include <utility>

#include <driver/gpio.h>
#include <esp_log.h>

#include "esp_execution/freertos/isr_latch.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_platform_cpp/error.hpp"

namespace esp::execution::idf {

// Own one pin's ISR handler registration on top of a zero-allocation latch.
// Construction registers the handler with interrupts disabled; call enable()
// once the pin and peripheral are configured. Destruction disables the pin
// interrupt and removes its handler before tearing down the latch.
template <execution::scheduler Destination>
class gpio_interrupt_source : private freertos::isr_latch<void> {
    using base = freertos::isr_latch<void>;

    class registration {
        gpio_num_t pin_;

    public:
        registration(gpio_num_t pin, gpio_isr_t handler, void* context) : pin_(pin) {
            const auto service = gpio_install_isr_service(0);
            if (service != ESP_OK && service != ESP_ERR_INVALID_STATE) {
                throw std::system_error(esp::platform::make_error_code(service),
                                        "install GPIO ISR service");
            }
            auto result = gpio_intr_disable(pin_);
            if (result == ESP_OK) {
                result = gpio_isr_handler_add(pin_, handler, context);
            }
            if (result != ESP_OK) {
                throw std::system_error(esp::platform::make_error_code(result),
                                        "register GPIO ISR handler");
            }
        }
        ~registration() {
            const auto disabled = gpio_intr_disable(pin_);
            if (disabled != ESP_OK) {
                ESP_LOGE("gpio-source", "disable interrupt: %s", esp_err_to_name(disabled));
            }
            const auto removed = gpio_isr_handler_remove(pin_);
            if (removed != ESP_OK) {
                ESP_LOGE("gpio-source", "remove ISR handler: %s", esp_err_to_name(removed));
            }
        }
        registration(const registration&) = delete;
        registration(registration&&) = delete;
        registration& operator=(const registration&) = delete;
        registration& operator=(registration&&) = delete;
    };

    [[no_unique_address]] Destination destination_;
    gpio_num_t pin_;
    gpio_int_type_t type_;
    registration registration_;

    static void on_interrupt(void* context) noexcept {
        static_cast<gpio_interrupt_source*>(context)->notify();
    }

public:
    gpio_interrupt_source(gpio_num_t pin, gpio_int_type_t type, Destination destination)
        pre(GPIO_IS_VALID_GPIO(pin)) pre(type != GPIO_INTR_DISABLE)
        : destination_(std::move(destination)), pin_(pin), type_(type),
          registration_(pin, on_interrupt, this) {}

    gpio_interrupt_source(const gpio_interrupt_source&) =
        delete ("the source uniquely owns its pin ISR registration");
    gpio_interrupt_source(gpio_interrupt_source&&) =
        delete ("the GPIO ISR retains the source's address");
    gpio_interrupt_source& operator=(const gpio_interrupt_source&) =
        delete ("the source uniquely owns its pin ISR registration");
    gpio_interrupt_source&
    operator=(gpio_interrupt_source&&) = delete ("the GPIO ISR retains the source's address");

    [[nodiscard]] auto enable() noexcept -> std::expected<void, esp_err_t> {
        auto result = gpio_set_intr_type(pin_, type_);
        if (result == ESP_OK) {
            result = gpio_intr_enable(pin_);
        }
        if (result != ESP_OK) {
            return std::unexpected(result);
        }
        return {};
    }

    [[nodiscard]] auto disable() noexcept -> std::expected<void, esp_err_t> {
        const auto result = gpio_intr_disable(pin_);
        if (result != ESP_OK) {
            return std::unexpected(result);
        }
        return {};
    }

    auto async_wait() noexcept { return base::async_wait(destination_); }
};

} // namespace esp::execution::idf
