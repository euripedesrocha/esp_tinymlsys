// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/environment.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"

namespace esp_execution_test {

namespace detail::laws {

struct plain_test_query {};
struct forwarding_test_query : esp::execution::forwarding_query_t {};

struct probe_attrs {
    int forwarded_id = 0;

    constexpr auto query(plain_test_query) const noexcept -> int { return 1; }
    constexpr auto query(forwarding_test_query) const noexcept -> int { return forwarded_id; }
};

template <class Inner> struct attributed_sender {
    using sender_concept = esp::execution::sender_tag;
    Inner inner;
    int forwarded_id = 77;

    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        return esp::execution::get_completion_signatures<Inner, Env...>();
    }

    auto get_env() const noexcept -> probe_attrs { return {forwarded_id}; }

    auto connect(esp::execution::receiver auto&& receiver) && noexcept(noexcept(
        esp::execution::connect(std::move(inner), std::forward<decltype(receiver)>(receiver)))) {
        return esp::execution::connect(std::move(inner),
                                       std::forward<decltype(receiver)>(receiver));
    }
};

template <class Env, class Query>
concept has_env_query = requires(const Env& env, Query q) { env.query(q); };

} // namespace detail::laws

// Shared P2300 sender-adaptor contract checks. Each adaptor wrapper takes a sender and
// returns an adapted sender preserving the value/error/stopped channels as specified.

template <class Env = esp::execution::empty_env>
void check_error_passthrough(auto&& adapt, Env env = {}) {
    expect_error_with_env(adapt(error_sender<int>{7}), std::move(env), 7);
}

template <class Env = esp::execution::empty_env>
void check_stopped_passthrough(auto&& adapt, Env env = {}) {
    expect_stopped(adapt(stopped_sender{}), std::move(env));
}

template <class Env = esp::execution::empty_env>
void check_move_only_value(auto&& adapt, Env env = {}) {
    object_counts counts{};
    {
        auto adapted = adapt(esp::execution::just(counted_object{&counts, 42}));
        expect_value_with_env(std::move(adapted), std::move(env), 42);
    }
    REQUIRE(counts.balanced());
    REQUIRE(counts.constructed > 0);
}

template <class Env = esp::execution::empty_env>
void check_rvalue_only_sender(auto&& adapt, Env env = {}) {
    auto adapted = adapt(rvalue_only_value_sender<int>{42});
    expect_value_with_env(std::move(adapted), std::move(env), 42);
}

template <class Env = esp::execution::empty_env>
void check_self_destruction(auto&& adapt, Env env = {}) {
    expect_value_and_destroy_with_env(adapt(value_sender<int>{42}), env, 42);
    expect_error_and_destroy_with_env(adapt(error_sender<int>{9}), env, 9);
    expect_stopped_and_destroy(adapt(stopped_sender{}), env);
}

inline void check_forwarding_env(auto&& adapt) {
    auto adapted = adapt(detail::laws::attributed_sender{esp::execution::just(1), 77});
    const auto env = esp::execution::get_env(adapted);
    STATIC_REQUIRE_FALSE(
        detail::laws::has_env_query<decltype(env), detail::laws::plain_test_query>);
    STATIC_REQUIRE(detail::laws::has_env_query<decltype(env), detail::laws::forwarding_test_query>);
    REQUIRE(env.query(detail::laws::forwarding_test_query{}) == 77);
}

} // namespace esp_execution_test
