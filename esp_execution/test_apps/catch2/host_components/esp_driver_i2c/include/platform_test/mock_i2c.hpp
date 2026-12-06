// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <driver/i2c_master.h>
#include <mimic++/mimic++.hpp>
namespace platform_test::mock {
struct i2c_api {
    mimicpp::Mock<decltype(::i2c_new_master_bus)> new_bus;
    mimicpp::Mock<decltype(::i2c_master_bus_add_device)> add_device;
    mimicpp::Mock<decltype(::i2c_master_bus_rm_device)> remove_device;
    mimicpp::Mock<decltype(::i2c_del_master_bus)> delete_bus;
    mimicpp::Mock<decltype(::i2c_master_register_event_callbacks)> register_callbacks;
    mimicpp::Mock<decltype(::i2c_master_transmit)> transmit;
    mimicpp::Mock<decltype(::i2c_master_receive)> receive;
    mimicpp::Mock<decltype(::i2c_master_transmit_receive)> transmit_receive;
};
extern i2c_api i2c;
} // namespace platform_test::mock
