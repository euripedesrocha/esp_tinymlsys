// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <mimic++/mimic++.hpp>
#include <platform_test/mock_event.hpp>

#include "esp_platform_cpp/event.hpp"

namespace {
namespace finally = mimicpp::finally;
namespace then = mimicpp::then;
using esp::platform::event_loop;
using esp::platform::event_registration;
using mimicpp::matches::_;
using platform_test::mock::event;

ESP_EVENT_DEFINE_BASE(first_events);
ESP_EVENT_DEFINE_BASE(second_events);

void handle_event(void*, esp_event_base_t, std::int32_t, void*) {}

auto loop_configuration() -> esp_event_loop_args_t {
    return {.queue_size = 8,
            .task_name = nullptr,
            .task_priority = 0,
            .task_stack_size = 0,
            .task_core_id = tskNO_AFFINITY};
}

auto output_instance(esp_event_handler_instance_t instance) {
    return [instance](auto* output) {
        REQUIRE(output != nullptr);
        CHECK(*output == nullptr);
        *output = instance;
    };
}
} // namespace

TEST_CASE("Event loops own their native handle and preserve acquisition errors",
          "[host][event_loop][resource]") {
    const auto configuration = loop_configuration();
    SECTION("scope exit deletes the acquired loop") {
        int storage{};
        const auto handle = reinterpret_cast<esp_event_loop_handle_t>(&storage);
        mimicpp::ScopedSequence calls;
        calls += event.loop_create.expect_call(&configuration, _) and
                 then::apply_arg<1>([handle](auto* output) {
                     REQUIRE(output != nullptr);
                     CHECK(*output == nullptr);
                     *output = handle;
                 }) and
                 finally::returns(ESP_OK);
        calls += event.loop_delete.expect_call(handle) and finally::returns(ESP_OK);
        {
            event_loop loop{configuration};
            CHECK(static_cast<bool>(loop));
            CHECK(loop.invoke([](auto native) { return native; }) == handle);
        }
    }
    SECTION("creation failure has no loop to delete") {
        SCOPED_EXP event.loop_create.expect_call(&configuration, _) and
            finally::returns(ESP_ERR_NO_MEM);
        bool caught = false;
        try {
            event_loop loop{configuration};
        } catch (const std::system_error& exception) {
            caught = true;
            CHECK(exception.code().value() == ESP_ERR_NO_MEM);
            CHECK(&exception.code().category() == &esp::platform::idf_category());
            CHECK(exception.code().message() == esp_err_to_name(ESP_ERR_NO_MEM));
            CHECK(std::string_view{exception.what()}.find("esp_event_loop_create") !=
                  std::string_view::npos);
        }
        REQUIRE(caught);
    }
}

TEST_CASE("Event registrations unregister their own instance using the borrowed route",
          "[host][event_registration][resource]") {
    int instance_storage{}, argument{};
    const auto instance = static_cast<esp_event_handler_instance_t>(&instance_storage);
    constexpr std::int32_t id = 17;
    mimicpp::ScopedSequence calls;
    SECTION("default loop registration") {
        calls +=
            event.register_handler.expect_call(first_events, id, handle_event, &argument, _) and
            then::apply_arg<4>(output_instance(instance)) and finally::returns(ESP_OK);
        calls += event.unregister_handler.expect_call(first_events, id, instance) and
                 finally::returns(ESP_OK);
        event_registration registration{first_events, id, handle_event, &argument};
    }
    SECTION("custom loop registration") {
        int loop_storage{};
        const auto loop = reinterpret_cast<esp_event_loop_handle_t>(&loop_storage);
        calls += event.register_handler_with.expect_call(loop, first_events, id, handle_event,
                                                         &argument, _) and
                 then::apply_arg<5>(output_instance(instance)) and finally::returns(ESP_OK);
        calls += event.unregister_handler_with.expect_call(loop, first_events, id, instance) and
                 finally::returns(ESP_OK);
        event_registration registration{loop, first_events, id, handle_event, &argument};
    }
    SECTION("wildcard registration forwards native filters on register and unregister") {
        int loop_storage{};
        const auto loop = reinterpret_cast<esp_event_loop_handle_t>(&loop_storage);
        constexpr esp_event_base_t any_base = ESP_EVENT_ANY_BASE;
        calls += event.register_handler_with.expect_call(loop, any_base, ESP_EVENT_ANY_ID,
                                                         handle_event, &argument, _) and
                 then::apply_arg<5>(output_instance(instance)) and finally::returns(ESP_OK);
        calls += event.unregister_handler_with.expect_call(loop, any_base, ESP_EVENT_ANY_ID,
                                                           instance) and
                 finally::returns(ESP_OK);
        event_registration registration{loop, ESP_EVENT_ANY_BASE, ESP_EVENT_ANY_ID, handle_event,
                                        &argument};
    }
}

TEST_CASE("Event registration failures preserve the native error without unregistering",
          "[host][event_registration][error]") {
    int loop_storage{}, argument{};
    const auto loop = reinterpret_cast<esp_event_loop_handle_t>(&loop_storage);
    constexpr esp_event_base_t any_base = ESP_EVENT_ANY_BASE;
    constexpr std::int32_t id = 17;
    SCOPED_EXP event.register_handler_with.expect_call(loop, any_base, id, handle_event, &argument,
                                                       _) and
        finally::returns(ESP_ERR_INVALID_ARG);
    bool caught = false;
    try {
        event_registration registration{loop, ESP_EVENT_ANY_BASE, id, handle_event, &argument};
    } catch (const std::system_error& exception) {
        caught = true;
        CHECK(exception.code().value() == ESP_ERR_INVALID_ARG);
        CHECK(&exception.code().category() == &esp::platform::idf_category());
        CHECK(exception.code().message() == esp_err_to_name(ESP_ERR_INVALID_ARG));
        CHECK(std::string_view{exception.what()}.find("esp_event_handler_instance_register_with") !=
              std::string_view::npos);
    }
    REQUIRE(caught);
}

TEST_CASE(
    "Event registration move assignment releases the old route and transfers the incoming route",
    "[host][event_registration][move]") {
    int old_loop_storage{}, new_loop_storage{}, old_instance_storage{}, new_instance_storage{};
    int old_argument{}, new_argument{};
    const auto old_loop = reinterpret_cast<esp_event_loop_handle_t>(&old_loop_storage);
    const auto new_loop = reinterpret_cast<esp_event_loop_handle_t>(&new_loop_storage);
    const auto old_instance = static_cast<esp_event_handler_instance_t>(&old_instance_storage);
    const auto new_instance = static_cast<esp_event_handler_instance_t>(&new_instance_storage);
    constexpr std::int32_t old_id = 3;
    constexpr std::int32_t new_id = 29;
    mimicpp::ScopedSequence calls;
    calls += event.register_handler_with.expect_call(old_loop, first_events, old_id, handle_event,
                                                     &old_argument, _) and
             then::apply_arg<5>(output_instance(old_instance)) and finally::returns(ESP_OK);
    calls += event.register_handler_with.expect_call(new_loop, second_events, new_id, handle_event,
                                                     &new_argument, _) and
             then::apply_arg<5>(output_instance(new_instance)) and finally::returns(ESP_OK);
    calls +=
        event.unregister_handler_with.expect_call(old_loop, first_events, old_id, old_instance) and
        finally::returns(ESP_OK);
    {
        event_registration destination{old_loop, first_events, old_id, handle_event, &old_argument};
        CHECK(static_cast<bool>(destination));
        {
            event_registration source{new_loop, second_events, new_id, handle_event, &new_argument};
            CHECK(static_cast<bool>(source));
            destination = std::move(source);
            CHECK_FALSE(static_cast<bool>(source));
            CHECK(static_cast<bool>(destination));
        }
        // No incoming-unregister expectation exists while the moved-from source is destroyed.
        calls += event.unregister_handler_with.expect_call(new_loop, second_events, new_id,
                                                           new_instance) and
                 finally::returns(ESP_OK);
    }
}
