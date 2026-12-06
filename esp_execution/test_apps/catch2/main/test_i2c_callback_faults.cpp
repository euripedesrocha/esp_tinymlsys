// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <variant>

#include <catch2/catch_test_macros.hpp>
#include <mimic++/mimic++.hpp>
#include <platform_test/mock_i2c.hpp>

#include "esp_execution/ext/io/operations.hpp"
#include "esp_execution/idf/i2c_endpoint.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_execution_test/expect.hpp"

namespace {
namespace ex = esp::execution;
namespace finally = mimicpp::finally;
namespace then = mimicpp::then;
using mimicpp::matches::_;
using platform_test::mock::i2c;
using namespace esp_execution_test;
using i2c_error = std::variant<esp_err_t, ex::ext::callback_error>;

template <class Dest>
concept valid_i2c_endpoint = requires { typename ex::idf::i2c_endpoint<Dest>; };
} // namespace

TEST_CASE("I2C callback admission and native failure complete exactly once",
          "[host][i2c][faults]") {
    int bus_storage = 0;
    int device_storage = 0;
    const auto bus_handle = reinterpret_cast<i2c_master_bus_handle_t>(&bus_storage);
    const auto device_handle = reinterpret_cast<i2c_master_dev_handle_t>(&device_storage);
    const i2c_master_bus_config_t bus_configuration{};
    i2c_device_config_t device_configuration{};
    device_configuration.scl_speed_hz = 100'000;
    SCOPED_EXP i2c.new_bus.expect_call(&bus_configuration, _) and
        then::apply_arg<1>([&](auto* output) { *output = bus_handle; }) and
        finally::returns(ESP_OK);
    SCOPED_EXP i2c.add_device.expect_call(bus_handle, &device_configuration, _) and
        then::apply_arg<2>([&](auto* output) { *output = device_handle; }) and
        finally::returns(ESP_OK);
    SCOPED_EXP i2c.delete_bus.expect_call(bus_handle) and finally::returns(ESP_OK);
    esp::platform::i2c::master_bus bus{bus_configuration};
    esp::platform::i2c::device device{bus, device_configuration};
    SECTION("registration failure preserves the native error") {
        SCOPED_EXP i2c.register_callbacks.expect_call(device_handle, _, _) and
            finally::returns(ESP_ERR_NO_MEM);
        SCOPED_EXP i2c.remove_device.expect_call(device_handle) and finally::returns(ESP_OK);
        REQUIRE_THROWS_AS(ex::idf::detail::i2c_source{std::move(device)}, std::system_error);
        CHECK_FALSE(static_cast<bool>(device));
    }
    SECTION("registered source") {
        i2c_master_event_callbacks_t callbacks{};
        void* context = nullptr;
        mimicpp::ScopedSequence registrations;
        registrations += i2c.register_callbacks.expect_call(device_handle, _, _) and
                         then::apply_arg<1>([&](const auto* value) { callbacks = *value; }) and
                         then::apply_arg<2>([&](void* value) { context = value; }) and
                         finally::returns(ESP_OK);
        registrations += i2c.register_callbacks.expect_call(device_handle, _, nullptr) and
                         then::apply_arg<1>(
                             [](const auto* value) { CHECK(value->on_trans_done == nullptr); }) and
                         finally::returns(ESP_OK);
        registrations += i2c.remove_device.expect_call(device_handle) and finally::returns(ESP_OK);
        ex::idf::detail::i2c_source source{std::move(device)};
        CHECK_FALSE(static_cast<bool>(device));
        REQUIRE_THROWS_AS(ex::idf::detail::i2c_source{std::move(device)}, std::system_error);
        constexpr std::array command{std::byte{0x0f}};
        std::array<std::byte, 1> response{};
        ex::idf::detail::i2c_request request{ex::idf::detail::i2c_query{command, response},
                                             std::chrono::milliseconds{100}};
        auto description = source.submit(request);
        auto accepted = connect_capture<void, i2c_error>(description);
        SECTION("a native submission error leaves the endpoint reusable") {
            SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, _, 1, _, 1, 100) and
                finally::returns(ESP_ERR_NO_MEM);
            accepted.start();
            REQUIRE(accepted.completions() == 1);
            REQUIRE(accepted.error() == i2c_error{ESP_ERR_NO_MEM});
            REQUIRE_FALSE(accepted.valued());

            auto following = connect_capture<void, i2c_error>(description);
            SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, _, 1, _, 1, 100) and
                finally::returns(ESP_OK);
            following.start();
            const i2c_master_event_data_t done{.event = I2C_EVENT_DONE};
            callbacks.on_trans_done(device_handle, &done, context);
            REQUIRE(following.valued());
            REQUIRE(following.completions() == 1);
        }
        SECTION("completion arriving before submit returns is detached safely") {
            SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, _, 1, _, 1, 100) and
                then::apply_arg<0>([&](auto) {
                    const i2c_master_event_data_t done{.event = I2C_EVENT_DONE};
                    callbacks.on_trans_done(device_handle, &done, context);
                    CHECK_FALSE(accepted.done());
                }) and
                finally::returns(ESP_OK);
            accepted.start();
            REQUIRE(accepted.valued());
            REQUIRE(accepted.completions() == 1);
        }
        SECTION("NACK arriving before submit returns is detached safely") {
            SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, _, 1, _, 1, 100) and
                then::apply_arg<0>([&](auto) {
                    const i2c_master_event_data_t nack{.event = I2C_EVENT_NACK};
                    callbacks.on_trans_done(device_handle, &nack, context);
                    CHECK_FALSE(accepted.done());
                }) and
                finally::returns(ESP_OK);
            accepted.start();
            REQUIRE_FALSE(accepted.valued());
            REQUIRE(accepted.completions() == 1);
            REQUIRE(accepted.error() == i2c_error{ESP_ERR_INVALID_RESPONSE});
        }
        SECTION("busy rejection preserves the outstanding transfer") {
            SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, _, 1, _, 1, 100) and
                finally::returns(ESP_OK);
            accepted.start();
            auto rejected = connect_capture<void, i2c_error>(description);
            rejected.start();
            REQUIRE(rejected.error() == i2c_error{ex::ext::callback_error::busy});
            REQUIRE(rejected.completions() == 1);
            REQUIRE_FALSE(accepted.done());
            const i2c_master_event_data_t nack{.event = I2C_EVENT_NACK};
            callbacks.on_trans_done(device_handle, &nack, context);
            REQUIRE(accepted.completions() == 1);
            REQUIRE(accepted.error() == i2c_error{ESP_ERR_INVALID_RESPONSE});
        }
        SECTION("timeout and unexpected driver events map to distinct error codes") {
            SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, _, 1, _, 1, 100) and
                finally::returns(ESP_OK);
            accepted.start();
            const i2c_master_event_data_t timeout{.event = I2C_EVENT_TIMEOUT};
            callbacks.on_trans_done(device_handle, &timeout, context);
            REQUIRE(accepted.completions() == 1);
            REQUIRE(accepted.error() == i2c_error{ESP_ERR_TIMEOUT});

            auto unknown = connect_capture<void, i2c_error>(description);
            SCOPED_EXP i2c.transmit_receive.expect_call(device_handle, _, 1, _, 1, 100) and
                finally::returns(ESP_OK);
            unknown.start();
            const i2c_master_event_data_t alive{.event = I2C_EVENT_ALIVE};
            callbacks.on_trans_done(device_handle, &alive, context);
            REQUIRE(unknown.completions() == 1);
            REQUIRE(unknown.error() == i2c_error{ESP_FAIL});
        }
    }
}

TEST_CASE("idf::i2c_endpoint integrates with ext::io without phantom exception_ptr signatures",
          "[host][i2c][io]") {
    using endpoint_t = ex::idf::i2c_endpoint<ex::inline_scheduler>;
    STATIC_REQUIRE(ex::ext::io::read_write<endpoint_t>);
    STATIC_REQUIRE(valid_i2c_endpoint<ex::inline_scheduler>);
    STATIC_REQUIRE_FALSE(valid_i2c_endpoint<ex::inline_scheduler&>);
    STATIC_REQUIRE_FALSE(valid_i2c_endpoint<const ex::inline_scheduler>);

    int bus_storage = 0;
    int device_storage = 0;
    const auto bus_handle = reinterpret_cast<i2c_master_bus_handle_t>(&bus_storage);
    const auto device_handle = reinterpret_cast<i2c_master_dev_handle_t>(&device_storage);
    const i2c_master_bus_config_t bus_configuration{};
    i2c_device_config_t device_configuration{};
    device_configuration.scl_speed_hz = 100'000;

    i2c_master_event_callbacks_t callbacks{};
    void* context = nullptr;

    SCOPED_EXP i2c.new_bus.expect_call(&bus_configuration, _) and
        then::apply_arg<1>([&](auto* output) { *output = bus_handle; }) and
        finally::returns(ESP_OK);
    SCOPED_EXP i2c.add_device.expect_call(bus_handle, &device_configuration, _) and
        then::apply_arg<2>([&](auto* output) { *output = device_handle; }) and
        finally::returns(ESP_OK);
    SCOPED_EXP i2c.delete_bus.expect_call(bus_handle) and finally::returns(ESP_OK);

    mimicpp::ScopedSequence registrations;
    registrations += i2c.register_callbacks.expect_call(device_handle, _, _) and
                     then::apply_arg<1>([&](const auto* value) { callbacks = *value; }) and
                     then::apply_arg<2>([&](void* value) { context = value; }) and
                     finally::returns(ESP_OK);
    registrations +=
        i2c.register_callbacks.expect_call(device_handle, _, nullptr) and finally::returns(ESP_OK);
    registrations += i2c.remove_device.expect_call(device_handle) and finally::returns(ESP_OK);

    esp::platform::i2c::master_bus bus{bus_configuration};
    esp::platform::i2c::device device{bus, device_configuration};
    endpoint_t original{std::move(device), ex::inline_scheduler{}};
    REQUIRE(static_cast<bool>(original));

    endpoint_t endpoint{std::move(original)};
    REQUIRE_FALSE(static_cast<bool>(original));
    REQUIRE(static_cast<bool>(endpoint));

    std::array<std::byte, 2> rx{};
    constexpr std::array tx{std::byte{0x10}, std::byte{0x20}};

    // Direct endpoint senders preserve get_completion_scheduler<set_value_t>() and omit
    // exception_ptr.
    auto raw_read = endpoint.async_read_some(rx);
    auto raw_write = endpoint.async_write_some(tx);
    auto raw_query = endpoint.async_query(tx, rx);
    STATIC_REQUIRE(noexcept(endpoint.async_read_some(rx)));
    STATIC_REQUIRE(noexcept(endpoint.async_write_some(tx)));
    STATIC_REQUIRE(noexcept(endpoint.async_query(tx, rx)));
    REQUIRE(ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(raw_read)) ==
            ex::inline_scheduler{});
    REQUIRE(ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(raw_write)) ==
            ex::inline_scheduler{});
    REQUIRE(ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(raw_query)) ==
            ex::inline_scheduler{});
    STATIC_REQUIRE_FALSE(ex::sender_in<decltype(raw_read), void>);
    STATIC_REQUIRE_FALSE(ex::sender_in<decltype(raw_write), void>);

    using exact_read_t = decltype(ex::ext::io::async_read(endpoint, rx));
    using exact_write_t = decltype(ex::ext::io::async_write(endpoint, tx));
    using exact_query_t = decltype(ex::ext::io::async_query(endpoint, tx, rx));
    STATIC_REQUIRE(
        std::same_as<ex::completion_signatures_of_t<exact_read_t>,
                     ex::completion_signatures<
                         ex::set_error_t(esp_err_t), ex::set_error_t(ex::ext::callback_error),
                         ex::set_value_t(), ex::set_error_t(std::error_code)>>);
    STATIC_REQUIRE(
        std::same_as<ex::completion_signatures_of_t<exact_write_t>,
                     ex::completion_signatures<
                         ex::set_error_t(esp_err_t), ex::set_error_t(ex::ext::callback_error),
                         ex::set_value_t(), ex::set_error_t(std::error_code)>>);
    STATIC_REQUIRE(
        std::same_as<ex::completion_signatures_of_t<exact_query_t>,
                     ex::completion_signatures<ex::set_error_t(esp_err_t), ex::set_value_t(),
                                               ex::set_error_t(ex::ext::callback_error)>>);

    SECTION("empty read and write complete synchronously without touching the driver") {
        std::span<std::byte> empty_rx{};
        std::span<const std::byte> empty_tx{};
        using exact_error = std::variant<esp_err_t, ex::ext::callback_error, std::error_code>;
        auto rd = connect_capture<void, exact_error>(ex::ext::io::async_read(endpoint, empty_rx));
        rd.start();
        REQUIRE(rd.valued());
        auto wr = connect_capture<void, exact_error>(ex::ext::io::async_write(endpoint, empty_tx));
        wr.start();
        REQUIRE(wr.valued());
    }

    SECTION("non-empty exact read and write drive the I2C device and complete on ISR done") {
        using exact_error = std::variant<esp_err_t, ex::ext::callback_error, std::error_code>;
        auto rd = connect_capture<void, exact_error>(ex::ext::io::async_read(endpoint, rx));
        SCOPED_EXP i2c.receive.expect_call(device_handle, _, 2, 100) and finally::returns(ESP_OK);
        rd.start();
        REQUIRE_FALSE(rd.done());
        const i2c_master_event_data_t done{.event = I2C_EVENT_DONE};
        callbacks.on_trans_done(device_handle, &done, context);
        REQUIRE(rd.valued());

        auto wr = connect_capture<void, exact_error>(ex::ext::io::async_write(endpoint, tx));
        SCOPED_EXP i2c.transmit.expect_call(device_handle, _, 2, 100) and finally::returns(ESP_OK);
        wr.start();
        REQUIRE_FALSE(wr.done());
        callbacks.on_trans_done(device_handle, &done, context);
        REQUIRE(wr.valued());
    }
}
