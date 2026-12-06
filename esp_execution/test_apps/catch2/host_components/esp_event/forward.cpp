// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <execution_test/mock_event.hpp>

namespace execution_test::mock {
event_api event;
}

extern "C" esp_err_t esp_event_loop_create(const esp_event_loop_args_t* event_loop_args,
                                           esp_event_loop_handle_t* event_loop) {
    return execution_test::mock::event.loop_create(event_loop_args, event_loop);
}

extern "C" esp_err_t esp_event_loop_delete(esp_event_loop_handle_t event_loop) {
    return execution_test::mock::event.loop_delete(event_loop);
}

extern "C" esp_err_t esp_event_handler_instance_register(esp_event_base_t event_base,
                                                         int32_t event_id,
                                                         esp_event_handler_t event_handler,
                                                         void* event_handler_arg,
                                                         esp_event_handler_instance_t* instance) {
    return execution_test::mock::event.register_handler(event_base, event_id, event_handler,
                                                        event_handler_arg, instance);
}

extern "C" esp_err_t
esp_event_handler_instance_register_with(esp_event_loop_handle_t event_loop,
                                         esp_event_base_t event_base, int32_t event_id,
                                         esp_event_handler_t event_handler, void* event_handler_arg,
                                         esp_event_handler_instance_t* instance) {
    return execution_test::mock::event.register_handler_with(
        event_loop, event_base, event_id, event_handler, event_handler_arg, instance);
}

extern "C" esp_err_t esp_event_handler_instance_unregister(esp_event_base_t event_base,
                                                           int32_t event_id,
                                                           esp_event_handler_instance_t instance) {
    return execution_test::mock::event.unregister_handler(event_base, event_id, instance);
}

extern "C" esp_err_t
esp_event_handler_instance_unregister_with(esp_event_loop_handle_t event_loop,
                                           esp_event_base_t event_base, int32_t event_id,
                                           esp_event_handler_instance_t instance) {
    return execution_test::mock::event.unregister_handler_with(event_loop, event_base, event_id,
                                                               instance);
}
