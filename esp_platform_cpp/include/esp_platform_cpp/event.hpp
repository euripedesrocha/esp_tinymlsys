// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <contracts>
#include <cstdint>
#include <memory>
#include <esp_event.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esp_platform_cpp/resource.hpp"

namespace esp::platform {
// Owns a custom native loop, including its queue and optional dedicated task.
// Registrations and other users must finish before the loop is destroyed.
class event_loop : private resource<esp_event_loop_create, esp_event_loop_delete> {
    using base = resource<esp_event_loop_create, esp_event_loop_delete>;

public:
    explicit event_loop(const esp_event_loop_args_t& configuration)
        pre(configuration.queue_size > 0);

    using base::invoke;
    using base::operator bool;
};

// Owns one registration; the loop, base, and callback state remain borrowed.
// Destroy outside its handler to join callbacks before releasing their state.
// Native self-unregistration defers cleanup and does not join that handler.
class event_registration {

public:
    event_registration(esp_event_base_t base, std::int32_t id, esp_event_handler_t handler,
                       void* argument) pre(!xPortInIsrContext()) pre(base != ESP_EVENT_ANY_BASE)
        pre(id != ESP_EVENT_ANY_ID) pre(handler != nullptr);
    event_registration(esp_event_loop_handle_t loop, esp_event_base_t base, std::int32_t id,
                       esp_event_handler_t handler, void* argument) pre(!xPortInIsrContext())
        pre(loop != nullptr) pre(base != ESP_EVENT_ANY_BASE) pre(id != ESP_EVENT_ANY_ID)
            pre(handler != nullptr);
    ~event_registration() noexcept = default;

    event_registration(const event_registration&) = delete (
        "the registration uniquely owns its handler instance; use std::move to transfer ownership");
    event_registration& operator=(const event_registration&) = delete (
        "the registration uniquely owns its handler instance; use std::move to transfer ownership");
    event_registration(event_registration&&) noexcept = default;
    event_registration& operator=(event_registration&&) noexcept = default;

private:
    struct deleter {
        esp_event_loop_handle_t loop;
        esp_event_base_t base;
        std::int32_t id;
        void operator()(esp_event_handler_instance_t instance) const noexcept;
    };
    std::unique_ptr<void, deleter> instance_;
};
} // namespace esp::platform
