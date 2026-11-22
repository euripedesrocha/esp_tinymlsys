// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <memory>
#include <string_view>
#include <system_error>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_platform_cpp/error.hpp"
#include "esp_platform_cpp/resource.hpp"

namespace {
struct resource_state {
    int creates = 0;
    int destroys = 0;
    int value = 0;
};
using fake_handle = resource_state*;

auto create_returned(resource_state& state, int value) -> fake_handle {
    ++state.creates;
    state.value = value;
    return &state;
}
auto create_empty(resource_state& state) -> fake_handle {
    ++state.creates;
    return nullptr;
}
using cleanup_result = void;
cleanup_result destroy_returned(fake_handle handle) { ++handle->destroys; }
auto destroy_status(fake_handle handle) -> esp_err_t {
    ++handle->destroys;
    return ESP_OK;
}
auto create_output_first(fake_handle* output, resource_state& state, int value) -> esp_err_t {
    *output = create_returned(state, value);
    return ESP_OK;
}
auto create_output_middle(resource_state& state, fake_handle* output, int value) -> esp_err_t {
    *output = create_returned(state, value);
    return ESP_OK;
}
auto create_output_last(resource_state& state, int value, fake_handle* output) -> esp_err_t {
    *output = create_returned(state, value);
    return ESP_OK;
}
auto create_status_error(resource_state& state, fake_handle*, esp_err_t error) -> esp_err_t {
    ++state.creates;
    return error;
}
auto create_move_only(resource_state& state, std::unique_ptr<int> value) -> fake_handle {
    return create_returned(state, *value);
}
auto create_output_move_only(resource_state& state, fake_handle* output, std::unique_ptr<int> value)
    -> esp_err_t {
    *output = create_move_only(state, std::move(value));
    return ESP_OK;
}
struct handle_category_action {
    auto operator()(fake_handle&& handle) const noexcept -> int { return handle->value; }
    auto operator()(const fake_handle&) const -> int { return -1; }
};
using returned_resource = esp::platform::resource<create_returned, destroy_returned>;
struct construction_failure {};
struct failing_derived_resource : returned_resource {
    explicit failing_derived_resource(resource_state& state) : returned_resource(state, 19) {
        throw construction_failure{};
    }
};

} // namespace

TEST_CASE("Resource owns a returned handle and leaves null results empty", "[resource]") {
    resource_state state;
    SECTION("a returned handle is destroyed exactly once") {
        {
            const returned_resource owner{state, 17};
            REQUIRE(static_cast<bool>(owner));
            CHECK(owner.invoke([](fake_handle handle) { return handle->value; }) == 17);
            CHECK(state.destroys == 0);
        }
        CHECK(state.destroys == 1);
    }
    SECTION("a null result is empty and is never destroyed") {
        {
            const esp::platform::resource<create_empty, destroy_returned> owner{state};
            CHECK_FALSE(static_cast<bool>(owner));
        }
        CHECK(state.destroys == 0);
    }
    CHECK(state.creates == 1);
}

TEST_CASE("Resource inserts a status creator's output at its declared position", "[resource]") {
    resource_state state;
    SECTION("output first") {
        const esp::platform::resource<create_output_first, destroy_status> owner{state, 21};
        REQUIRE(static_cast<bool>(owner));
        CHECK(state.value == 21);
    }
    SECTION("output between input arguments") {
        const esp::platform::resource<create_output_middle, destroy_status> owner{state, 22};
        REQUIRE(static_cast<bool>(owner));
        CHECK(state.value == 22);
    }
    SECTION("output last") {
        const esp::platform::resource<create_output_last, destroy_status> owner{state, 23};
        REQUIRE(static_cast<bool>(owner));
        CHECK(state.value == 23);
    }
    SECTION("output insertion preserves move-only input arguments") {
        auto input = std::make_unique<int>(24);
        const esp::platform::resource<create_output_move_only, destroy_status> owner{
            state, std::move(input)};
        REQUIRE(static_cast<bool>(owner));
        CHECK_FALSE(input);
        CHECK(state.value == 24);
    }
    CHECK(state.creates == 1);
    CHECK(state.destroys == 1);
}

TEST_CASE("Resource status errors retain their creator name and IDF category", "[resource]") {
    resource_state state;
    bool caught = false;
    try {
        const esp::platform::resource<create_status_error, destroy_status> owner{state,
                                                                                 ESP_ERR_NO_MEM};
    } catch (const std::system_error& exception) {
        caught = true;
        CHECK(exception.code().value() == ESP_ERR_NO_MEM);
        CHECK(&exception.code().category() == &esp::platform::idf_category());
        CHECK(std::string_view{exception.what()}.find("create_status_error") !=
              std::string_view::npos);
    }
    CHECK(caught);
    CHECK(state.creates == 1);
    CHECK(state.destroys == 0);
}

TEST_CASE("Resource forwards move-only creation and captured invocations", "[resource]") {
    resource_state state;
    {
        auto input = std::make_unique<int>(31);
        const esp::platform::resource<create_move_only, destroy_returned> owner{state,
                                                                                std::move(input)};
        REQUIRE_FALSE(input);
        auto offset = std::make_unique<int>(11);
        auto action = [offset = std::move(offset)](
                          fake_handle handle, std::unique_ptr<int> increment) noexcept -> int& {
            handle->value += *offset + *increment;
            return handle->value;
        };
        auto increment = std::make_unique<int>(7);
        CHECK(noexcept(owner.invoke(action, std::move(increment))));
        int& result = owner.invoke(action, std::move(increment));
        CHECK_FALSE(increment);
        CHECK(&result == &state.value);
        CHECK(result == 49);
        CHECK(noexcept(owner.invoke(handle_category_action{})));
        CHECK(owner.invoke(handle_category_action{}) == 49);
        CHECK(owner.invoke([](fake_handle&& handle) noexcept { return handle->value; }) == 49);
        result = 53;
        CHECK(state.value == 53);
        CHECK_FALSE(noexcept(owner.invoke([](fake_handle) { return 0; })));
    }
    CHECK(state.creates == 1);
    CHECK(state.destroys == 1);
}

TEST_CASE("Resource releases its handle when derived construction fails", "[resource]") {
    resource_state state;
    bool caught = false;
    try {
        failing_derived_resource owner{state};
    } catch (const construction_failure&) {
        caught = true;
    }
    CHECK(caught);
    CHECK(state.creates == 1);
    CHECK(state.destroys == 1);
}

TEST_CASE("Moving a resource transfers its handle without recreating it", "[resource]") {
    resource_state state;
    {
        returned_resource source{state, 17};
        {
            returned_resource destination{std::move(source)};
            CHECK_FALSE(static_cast<bool>(source));
            REQUIRE(static_cast<bool>(destination));
            CHECK(destination.invoke([](fake_handle handle) { return handle->value; }) == 17);
            CHECK(state.creates == 1);
            CHECK(state.destroys == 0);
        }
        CHECK(state.destroys == 1);
    }
    CHECK(state.destroys == 1);
}

TEST_CASE("Move assignment releases the previous handle and empties the source", "[resource]") {
    resource_state previous;
    resource_state incoming;
    {
        returned_resource destination{previous, 3};
        returned_resource source{incoming, 7};
        destination = std::move(source);
        CHECK_FALSE(static_cast<bool>(source));
        REQUIRE(static_cast<bool>(destination));
        CHECK(previous.destroys == 1);
        CHECK(incoming.destroys == 0);
        CHECK(destination.invoke([](fake_handle handle) { return handle->value; }) == 7);

        // Self-move must not destroy the handle or leave duplicate ownership.
        auto& same = destination;
        destination = std::move(same);
        REQUIRE(static_cast<bool>(destination));
        CHECK(incoming.destroys == 0);

        returned_resource empty{std::move(source)};
        CHECK_FALSE(static_cast<bool>(empty));
        destination = std::move(empty);
        CHECK_FALSE(static_cast<bool>(destination));
        CHECK(incoming.destroys == 1);
    }
    CHECK(previous.destroys == 1);
    CHECK(incoming.destroys == 1);
}

TEST_CASE("Resource rejects ambiguous or non-status output creators", "[resource]") {
    constexpr auto accepts = []<auto Create>() {
        return requires { typename esp::platform::resource<Create, destroy_status>; };
    };
    constexpr auto ambiguous = +[](fake_handle*, fake_handle*) -> esp_err_t { return ESP_OK; };
    constexpr auto non_status = +[](fake_handle*) -> bool { return true; };

    STATIC_REQUIRE(accepts.template operator()<create_output_last>());
    STATIC_REQUIRE_FALSE(accepts.template operator()<ambiguous>());
    STATIC_REQUIRE_FALSE(accepts.template operator()<non_status>());
}
