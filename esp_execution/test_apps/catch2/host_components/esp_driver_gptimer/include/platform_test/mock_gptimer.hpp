// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <driver/gptimer.h>
#include <mimic++/mimic++.hpp>
namespace platform_test::mock {
struct timer_api {
    mimicpp::Mock<decltype(::gptimer_new_timer)> new_timer;
    mimicpp::Mock<decltype(::gptimer_register_event_callbacks)> register_callbacks;
    mimicpp::Mock<decltype(::gptimer_get_resolution)> get_resolution;
    mimicpp::Mock<decltype(::gptimer_enable)> enable;
    mimicpp::Mock<decltype(::gptimer_start)> start;
    mimicpp::Mock<decltype(::gptimer_stop)> stop;
    mimicpp::Mock<decltype(::gptimer_disable)> disable;
    mimicpp::Mock<decltype(::gptimer_del_timer)> delete_timer;
    mimicpp::Mock<decltype(::gptimer_get_raw_count)> get_count;
    mimicpp::Mock<decltype(::gptimer_set_raw_count)> set_count;
    mimicpp::Mock<decltype(::gptimer_set_alarm_action)> set_alarm;
};
extern timer_api timer;
} // namespace platform_test::mock
