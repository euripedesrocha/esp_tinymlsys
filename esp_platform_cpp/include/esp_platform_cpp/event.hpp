// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <contracts>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <esp_event.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace esp::platform {
// Owns a custom native loop, including its queue and optional dedicated task.
// Registrations and other users must finish before the loop is destroyed.
class event_loop {
public:
    explicit event_loop(const esp_event_loop_args_t& configuration) pre(!xPortInIsrContext())
        pre(configuration.queue_size > 0);
    ~event_loop() noexcept = default;

    event_loop(const event_loop&) = delete;
    event_loop& operator=(const event_loop&) = delete;
    event_loop(event_loop&&) = delete;
    event_loop& operator=(event_loop&&) = delete;

    // Immediately calls action(handle, args...). The action borrows the handle
    // and must preserve ownership. Execution-context requirements belong to it.
    decltype(auto) invoke(auto&& action, auto&&... args) const noexcept(
        std::is_nothrow_invocable_v<decltype(action), esp_event_loop_handle_t, decltype(args)...>)
        requires std::invocable<decltype(action), esp_event_loop_handle_t, decltype(args)...>
    {
        return std::invoke(std::forward<decltype(action)>(action), handle_.get(),
                           std::forward<decltype(args)>(args)...);
    }

private:
    struct deleter {
        void operator()(esp_event_loop_handle_t handle) const noexcept;
    };
    std::unique_ptr<void, deleter> handle_;
};

// Owns one native registration and borrows the loop, base, and callback state.
// Destroy outside the handler before releasing its borrowed state: native
// unregistration then joins callbacks. Self-unregistration follows IDF
// deferred cleanup and does not join the currently executing handler.
class event_registration {
public:
    event_registration(esp_event_base_t base, std::int32_t id, esp_event_handler_t handler,
                       void* argument) pre(!xPortInIsrContext()) pre(base != ESP_EVENT_ANY_BASE)
        pre(id != ESP_EVENT_ANY_ID) pre(handler != nullptr);
    event_registration(esp_event_loop_handle_t loop, esp_event_base_t base, std::int32_t id,
                       esp_event_handler_t handler, void* argument) pre(!xPortInIsrContext())
        pre(loop != nullptr) pre(base != ESP_EVENT_ANY_BASE) pre(id != ESP_EVENT_ANY_ID)
            pre(handler != nullptr);
    ~event_registration() noexcept;

    event_registration(const event_registration&) = delete;
    event_registration& operator=(const event_registration&) = delete;
    event_registration(event_registration&&) = delete;
    event_registration& operator=(event_registration&&) = delete;

private:
    esp_event_loop_handle_t loop_ = nullptr;
    esp_event_base_t base_;
    std::int32_t id_;
    esp_event_handler_instance_t instance_ = nullptr;
};
} // namespace esp::platform
