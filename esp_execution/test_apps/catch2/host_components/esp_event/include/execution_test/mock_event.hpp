// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <esp_event.h>
#include <mimic++/mimic++.hpp>

// mimic++ 10.0.1 cannot print function pointers with GCC; supply its public printer customization.
template <> class mimicpp::custom::Printer<esp_event_handler_t> {
public:
    static auto print(auto out, esp_event_handler_t handler) {
        return mimicpp::format::format_to(out, "{}", handler ? "<handler>" : "nullptr");
    }
};

namespace execution_test::mock {
struct event_api {
    mimicpp::Mock<decltype(::esp_event_loop_create)> loop_create;
    mimicpp::Mock<decltype(::esp_event_loop_delete)> loop_delete;
    mimicpp::Mock<decltype(::esp_event_handler_instance_register)> register_handler;
    mimicpp::Mock<decltype(::esp_event_handler_instance_register_with)> register_handler_with;
    mimicpp::Mock<decltype(::esp_event_handler_instance_unregister)> unregister_handler;
    mimicpp::Mock<decltype(::esp_event_handler_instance_unregister_with)> unregister_handler_with;
};
extern event_api event;
} // namespace execution_test::mock
