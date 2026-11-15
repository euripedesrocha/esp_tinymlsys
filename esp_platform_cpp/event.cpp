// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include "esp_platform_cpp/event.hpp"
#include "esp_platform_cpp/error.hpp"

#include <esp_log.h>

namespace esp::platform {
namespace {
constexpr auto tag = "platform.event";
} // namespace

event_loop::event_loop(const esp_event_loop_args_t& configuration) {
    esp_event_loop_handle_t handle = nullptr;
    const auto result = esp_event_loop_create(&configuration, &handle);
    if (result != ESP_OK) {
        throw std::system_error(make_error_code(result), "esp_event_loop_create");
    }
    handle_.reset(handle);
}

void event_loop::deleter::operator()(esp_event_loop_handle_t handle) const noexcept {
    const auto result = esp_event_loop_delete(handle);
    if (result != ESP_OK) {
        ESP_LOGE(tag, "Event loop delete failed: %s", esp_err_to_name(result));
    }
}

event_registration::event_registration(esp_event_base_t base, std::int32_t id,
                                       esp_event_handler_t handler, void* argument)
    : base_(base), id_(id) {
    const auto result =
        esp_event_handler_instance_register(base_, id_, handler, argument, &instance_);
    if (result != ESP_OK) {
        throw std::system_error(make_error_code(result), "esp_event_handler_instance_register");
    }
}

event_registration::event_registration(esp_event_loop_handle_t loop, esp_event_base_t base,
                                       std::int32_t id, esp_event_handler_t handler, void* argument)
    : loop_(loop), base_(base), id_(id) {
    const auto result =
        esp_event_handler_instance_register_with(loop_, base_, id_, handler, argument, &instance_);
    if (result != ESP_OK) {
        throw std::system_error(make_error_code(result),
                                "esp_event_handler_instance_register_with");
    }
}

event_registration::~event_registration() noexcept {
    const auto result =
        loop_ == nullptr ? esp_event_handler_instance_unregister(base_, id_, instance_)
                         : esp_event_handler_instance_unregister_with(loop_, base_, id_, instance_);
    if (result != ESP_OK) {
        ESP_LOGE(tag, "Event handler instance unregister failed: %s", esp_err_to_name(result));
    }
}
} // namespace esp::platform
