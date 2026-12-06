// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <platform_test/mock_i2c.hpp>
namespace platform_test::mock {
i2c_api i2c;
}
extern "C" esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t* bus_config,
                                        i2c_master_bus_handle_t* ret_bus_handle) {
    return platform_test::mock::i2c.new_bus(bus_config, ret_bus_handle);
}
extern "C" esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus_handle,
                                               const i2c_device_config_t* dev_config,
                                               i2c_master_dev_handle_t* ret_handle) {
    return platform_test::mock::i2c.add_device(bus_handle, dev_config, ret_handle);
}
extern "C" esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t handle) {
    return platform_test::mock::i2c.remove_device(handle);
}
extern "C" esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus_handle) {
    return platform_test::mock::i2c.delete_bus(bus_handle);
}
extern "C" esp_err_t i2c_master_transmit(i2c_master_dev_handle_t i2c_dev,
                                         const uint8_t* write_buffer, size_t write_size,
                                         int xfer_timeout_ms) {
    return platform_test::mock::i2c.transmit(i2c_dev, write_buffer, write_size, xfer_timeout_ms);
}
extern "C" esp_err_t i2c_master_receive(i2c_master_dev_handle_t i2c_dev, uint8_t* read_buffer,
                                        size_t read_size, int xfer_timeout_ms) {
    return platform_test::mock::i2c.receive(i2c_dev, read_buffer, read_size, xfer_timeout_ms);
}
extern "C" esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t i2c_dev,
                                                 const uint8_t* write_buffer, size_t write_size,
                                                 uint8_t* read_buffer, size_t read_size,
                                                 int xfer_timeout_ms) {
    return platform_test::mock::i2c.transmit_receive(i2c_dev, write_buffer, write_size, read_buffer,
                                                     read_size, xfer_timeout_ms);
}

extern "C" esp_err_t
i2c_master_register_event_callbacks(i2c_master_dev_handle_t device,
                                    const i2c_master_event_callbacks_t* callbacks, void* context) {
    return platform_test::mock::i2c.register_callbacks(device, callbacks, context);
}
