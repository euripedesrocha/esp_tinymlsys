// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <concepts>
#include <contracts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <meta>
#include <string>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>

#include <esp_log.h>

#include "esp_platform_cpp/error.hpp"

namespace esp::platform {

namespace detail {
template <class Function>
using function_result_t = [:std::meta::return_type_of(
                                ^^std::remove_pointer_t<std::remove_cvref_t<Function>>):];

template <class Function>
concept single_handle_parameter =
    std::is_function_v<std::remove_pointer_t<std::remove_cvref_t<Function>>> && [] consteval {
        constexpr auto function = ^^std::remove_pointer_t<std::remove_cvref_t<Function>>;
        if constexpr (std::meta::parameters_of(function).size() != 1) {
            return false;
        } else {
            using parameter_type = [:std::meta::parameters_of(function).front():];
            return std::is_pointer_v<parameter_type>;
        }
    }();

template <class Destroy>
    requires single_handle_parameter<Destroy>
using resource_handle_t = [:std::meta::dealias(
                                std::meta::parameters_of(
                                    ^^std::remove_pointer_t<std::remove_cvref_t<Destroy>>)
                                    .front()):];

template <class Destroy>
concept resource_deleter =
    single_handle_parameter<Destroy> && std::invocable<Destroy, resource_handle_t<Destroy>> &&
    (std::same_as<std::invoke_result_t<Destroy, resource_handle_t<Destroy>>, void> ||
     std::same_as<std::invoke_result_t<Destroy, resource_handle_t<Destroy>>, esp_err_t>);

template <class Create, class Handle>
concept returns_handle = std::is_function_v<std::remove_pointer_t<std::remove_cvref_t<Create>>> &&
                         std::same_as<function_result_t<Create>, Handle>;

template <class Create, class Handle>
concept outputs_handle =
    std::is_function_v<std::remove_pointer_t<std::remove_cvref_t<Create>>> &&
    std::same_as<function_result_t<Create>, esp_err_t> && [] consteval {
        constexpr auto create = ^^std::remove_pointer_t<std::remove_cvref_t<Create>>;
        return std::ranges::count_if(std::meta::parameters_of(create),
                                     [](std::meta::info parameter) {
                                         return std::meta::dealias(parameter) == (^^Handle*);
                                     }) == 1;
    }();

template <class Create, class Destroy>
concept resource_function_pair =
    resource_deleter<Destroy> && (returns_handle<Create, resource_handle_t<Destroy>> ||
                                  outputs_handle<Create, resource_handle_t<Destroy>>);

struct resource_creation_info {
    std::meta::info handle_type;
    std::size_t output_parameter_index;
};

// Automation is deliberately structural: one pointer handle in Destroy, then
// either a returned handle or one matching output parameter in Create.
template <auto Create, auto Destroy>
    requires resource_function_pair<decltype(Create), decltype(Destroy)>
consteval auto describe_resource_creation() -> resource_creation_info {
    constexpr auto create = std::meta::reflect_function(*Create);
    constexpr auto destroy = std::meta::reflect_function(*Destroy);
    constexpr auto handle =
        std::meta::dealias(std::meta::type_of(std::meta::parameters_of(destroy).front()));
    constexpr auto returned = std::meta::dealias(std::meta::return_type_of(create));
    constexpr bool direct = returned == handle;
    constexpr auto output = [=] consteval -> std::size_t {
        if constexpr (direct) {
            return static_cast<std::size_t>(-1);
        } else {
            const auto parameters = std::meta::parameters_of(create);
            const auto parameter_type = [](std::meta::info parameter) {
                return std::meta::dealias(std::meta::type_of(parameter));
            };
            const auto position =
                std::ranges::find(parameters, std::meta::add_pointer(handle), parameter_type);
            return position == parameters.end() ? static_cast<std::size_t>(-1)
                                                : static_cast<std::size_t>(std::ranges::distance(
                                                      parameters.begin(), position));
        }
    }();
    static_assert(direct || returned == std::meta::dealias(^^esp_err_t),
                  "Create writes the handle through an output parameter and must return "
                  "esp_err_t so resource can check creation errors. For another error convention, "
                  "write a custom RAII wrapper.");

    return {.handle_type = handle, .output_parameter_index = output};
}

template <auto Function> void check_resource_result(esp_err_t result) {
    if (result != ESP_OK) {
        throw std::system_error(
            make_error_code(result),
            std::string{std::meta::identifier_of(std::meta::reflect_function(*Function))});
    }
}

template <auto Function> void log_resource_result(esp_err_t result) noexcept {
    if (result != ESP_OK) {
        constexpr auto name = std::meta::identifier_of(std::meta::reflect_function(*Function));
        ESP_LOGE("platform.resource", "%.*s failed: %s", static_cast<int>(name.size()), name.data(),
                 esp_err_to_name(result));
    }
}

} // namespace detail

template <auto Create, auto Destroy>
    requires detail::resource_function_pair<decltype(Create), decltype(Destroy)>
class resource {
    static constexpr auto creation = detail::describe_resource_creation<Create, Destroy>();

public:
    using handle_type = [:creation.handle_type:];

private:
    template <std::size_t Index> decltype(auto) creation_argument(auto&& inputs) {
        if constexpr (Index == creation.output_parameter_index) {
            return &handle_;
        } else {
            return std::get<(Index < creation.output_parameter_index ? Index : Index - 1)>(
                std::forward<decltype(inputs)>(inputs));
        }
    }

    template <std::size_t... Indices>
    void create_output(auto&& inputs, std::index_sequence<Indices...>)
        requires(creation.output_parameter_index <=
                 std::tuple_size_v<std::remove_cvref_t<decltype(inputs)>>) &&
                requires(resource& self) {
                    Create(self.template creation_argument<Indices>(
                        std::forward<decltype(inputs)>(inputs))...);
                }
    {
        detail::check_resource_result<Create>(
            Create(creation_argument<Indices>(std::forward<decltype(inputs)>(inputs))...));
    }

    template <class... Inputs>
    static constexpr bool output_creatable_from = requires(resource& self, Inputs&&... inputs) {
        self.create_output(std::forward_as_tuple(std::forward<Inputs>(inputs)...),
                           std::make_index_sequence<sizeof...(Inputs) + 1>{});
    };

    template <class... Inputs>
    static constexpr bool creatable_from =
        (creation.output_parameter_index == static_cast<std::size_t>(-1) &&
         std::invocable<decltype(Create), Inputs...>) ||
        (creation.output_parameter_index != static_cast<std::size_t>(-1) &&
         output_creatable_from<Inputs...>);

public:
    explicit resource(auto&&... inputs)
        requires creatable_from<decltype(inputs)...>
    {
        if constexpr (creation.output_parameter_index == static_cast<std::size_t>(-1)) {
            handle_ = Create(std::forward<decltype(inputs)>(inputs)...);
        } else {
            create_output(std::forward_as_tuple(std::forward<decltype(inputs)>(inputs)...),
                          std::make_index_sequence<sizeof...(inputs) + 1>{});
        }
    }

    resource(const resource&) =
        delete ("the resource uniquely owns its handle; use std::move to transfer ownership");
    resource& operator=(const resource&) =
        delete ("the resource uniquely owns its handle; use std::move to transfer ownership");

    resource(resource&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

    resource& operator=(resource&& other) noexcept {
        resource replacement{std::move(other)};
        std::swap(handle_, replacement.handle_);
        return *this;
    }

    ~resource() noexcept {
        if (handle_ != nullptr) {
            if constexpr (std::is_void_v<std::invoke_result_t<decltype(Destroy), handle_type>>) {
                Destroy(handle_);
            } else {
                detail::log_resource_result<Destroy>(Destroy(handle_));
            }
        }
    }

    [[nodiscard]] explicit operator bool() const noexcept { return handle_ != nullptr; }

    // The action borrows the handle and must preserve ownership and the native
    // API's execution-context and argument-lifetime requirements.
    decltype(auto) invoke(auto&& action, auto&&... inputs) const
        noexcept(std::is_nothrow_invocable_v<decltype(action), handle_type, decltype(inputs)...>)
        requires std::invocable<decltype(action), handle_type, decltype(inputs)...>
    {
        contract_assert(handle_ != nullptr);
        return std::invoke(std::forward<decltype(action)>(action), handle_type(handle_),
                           std::forward<decltype(inputs)>(inputs)...);
    }

private:
    handle_type handle_ = nullptr;
};

} // namespace esp::platform
