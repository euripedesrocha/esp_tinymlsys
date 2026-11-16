// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include "esp_platform_cpp/event.hpp"

namespace esp::platform {
event_loop::event_loop(const esp_event_loop_args_t& configuration) : base(&configuration) {}

event_registration::event_registration(esp_event_base_t event_base, std::int32_t id,
                                       esp_event_handler_t handler, void* argument)
    : instance_(nullptr, deleter{nullptr, event_base, id}) {
    esp_event_handler_instance_t instance = nullptr;
    detail::check_resource_result<esp_event_handler_instance_register>(
        esp_event_handler_instance_register(event_base, id, handler, argument, &instance));
    instance_.reset(instance);
}

event_registration::event_registration(esp_event_loop_handle_t loop, esp_event_base_t event_base,
                                       std::int32_t id, esp_event_handler_t handler, void* argument)
    : instance_(nullptr, deleter{loop, event_base, id}) {
    esp_event_handler_instance_t instance = nullptr;
    detail::check_resource_result<esp_event_handler_instance_register_with>(
        esp_event_handler_instance_register_with(loop, event_base, id, handler, argument,
                                                 &instance));
    instance_.reset(instance);
}

void event_registration::deleter::operator()(esp_event_handler_instance_t instance) const noexcept {
    if (loop == nullptr) {
        detail::log_resource_result<esp_event_handler_instance_unregister>(
            esp_event_handler_instance_unregister(base, id, instance));
    } else {
        detail::log_resource_result<esp_event_handler_instance_unregister_with>(
            esp_event_handler_instance_unregister_with(loop, base, id, instance));
    }
}
} // namespace esp::platform
