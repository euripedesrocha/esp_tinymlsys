// SPDX-License-Identifier: Apache-2.0
#include "esp_execution/idf/i2c_endpoint.hpp"

#include <atomic>
#include <contracts>
#include <system_error>
#include <utility>
#include <variant>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

#include "esp_platform_cpp/error.hpp"

namespace esp::execution::idf::detail {
namespace {

template <class... Handlers> struct overloaded : Handlers... {
    using Handlers::operator()...;
};

} // namespace

i2c_source::i2c_source(esp::platform::i2c::device&& device) : device_(std::move(device)) {
    if (!device_) {
        throw std::system_error(esp::platform::make_error_code(ESP_ERR_INVALID_ARG),
                                "I2C endpoint requires an owned device");
    }
    const i2c_master_event_callbacks_t callbacks{.on_trans_done = on_done};
    const auto error = device_.invoke(i2c_master_register_event_callbacks, &callbacks, this);
    if (error != ESP_OK) {
        throw std::system_error(esp::platform::make_error_code(error), "register I2C callback");
    }
}

i2c_source::~i2c_source() {
    const i2c_master_event_callbacks_t callbacks{};
    const auto error = device_.invoke(i2c_master_register_event_callbacks, &callbacks, nullptr);
    if (error != ESP_OK) {
        ESP_LOGE("i2c-source", "unregister callback: %s", esp_err_to_name(error));
        std::terminate(); // A remaining callback would borrow freed registration storage.
    }
    // Wait for any in-flight ISR callback on another core to finish unwinding
    // before tearing down device_ and rendezvous_.
    while (active_callbacks_.load(std::memory_order_acquire) != 0) {
    }
}

bool i2c_source::on_done(i2c_master_dev_handle_t, const i2c_master_event_data_t* event,
                         void* context) noexcept {
    auto& self = *static_cast<i2c_source*>(context);
    self.active_callbacks_.fetch_add(1, std::memory_order_acquire);
    switch (event->event) {
    case I2C_EVENT_DONE:
        self.rendezvous_.notify();
        break;
    case I2C_EVENT_NACK:
        self.rendezvous_.notify_error(ESP_ERR_INVALID_RESPONSE);
        break;
    case I2C_EVENT_TIMEOUT:
        self.rendezvous_.notify_error(ESP_ERR_TIMEOUT);
        break;
    default:
        self.rendezvous_.notify_error(ESP_FAIL);
        break;
    }
    self.active_callbacks_.fetch_sub(1, std::memory_order_release);
    return false;
}

auto i2c_source::process_request(i2c_request request) noexcept -> activation_type {
    contract_assert(!xPortInIsrContext());
    const auto dispatch = overloaded{
        [&](i2c_read read) noexcept -> activation_type {
            if (read.response.empty()) {
                return activation_type::completed();
            }
            if (const auto result = device_.read(read.response, request.timeout); !result) {
                return activation_type::failed(result.error());
            }
            return activation_type::pending();
        },
        [&](i2c_write write) noexcept -> activation_type {
            if (write.command.empty()) {
                return activation_type::completed();
            }
            if (const auto result = device_.write(write.command, request.timeout); !result) {
                return activation_type::failed(result.error());
            }
            return activation_type::pending();
        },
        [&](i2c_query query) noexcept -> activation_type {
            if (const auto result =
                    device_.transmit_receive(query.command, query.response, request.timeout);
                !result) {
                return activation_type::failed(result.error());
            }
            return activation_type::pending();
        },
    };
    return std::visit(dispatch, request.operation);
}

} // namespace esp::execution::idf::detail
