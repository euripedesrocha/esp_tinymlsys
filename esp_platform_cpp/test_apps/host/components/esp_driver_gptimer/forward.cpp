// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <platform_test/mock_gptimer.hpp>
namespace platform_test::mock {
timer_api timer;
}
extern "C" esp_err_t gptimer_new_timer(const gptimer_config_t* config,
                                       gptimer_handle_t* ret_timer) {
    return platform_test::mock::timer.new_timer(config, ret_timer);
}
extern "C" esp_err_t gptimer_register_event_callbacks(gptimer_handle_t timer,
                                                      const gptimer_event_callbacks_t* cbs,
                                                      void* user_data) {
    return platform_test::mock::timer.register_callbacks(timer, cbs, user_data);
}
extern "C" esp_err_t gptimer_get_resolution(gptimer_handle_t timer, uint32_t* out_resolution) {
    return platform_test::mock::timer.get_resolution(timer, out_resolution);
}
extern "C" esp_err_t gptimer_enable(gptimer_handle_t timer) {
    return platform_test::mock::timer.enable(timer);
}
extern "C" esp_err_t gptimer_start(gptimer_handle_t timer) {
    return platform_test::mock::timer.start(timer);
}
extern "C" esp_err_t gptimer_stop(gptimer_handle_t timer) {
    return platform_test::mock::timer.stop(timer);
}
extern "C" esp_err_t gptimer_disable(gptimer_handle_t timer) {
    return platform_test::mock::timer.disable(timer);
}
extern "C" esp_err_t gptimer_del_timer(gptimer_handle_t timer) {
    return platform_test::mock::timer.delete_timer(timer);
}
extern "C" esp_err_t gptimer_get_raw_count(gptimer_handle_t timer, uint64_t* value) {
    return platform_test::mock::timer.get_count(timer, value);
}
extern "C" esp_err_t gptimer_set_raw_count(gptimer_handle_t timer, uint64_t value) {
    return platform_test::mock::timer.set_count(timer, value);
}
extern "C" esp_err_t gptimer_set_alarm_action(gptimer_handle_t timer,
                                              const gptimer_alarm_config_t* config) {
    return platform_test::mock::timer.set_alarm(timer, config);
}
