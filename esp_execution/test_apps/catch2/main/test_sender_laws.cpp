// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <expected>
#include <tuple>
#include <utility>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/expected.hpp"
#include "esp_execution/ext/sequence.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/laws.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

struct identity_then_adaptor {
    static auto env() noexcept -> ex::empty_env { return {}; }
    static auto adapt(ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) |
               ex::then([](auto&& v) noexcept { return std::forward<decltype(v)>(v); });
    }
};

struct identity_let_value_adaptor {
    static auto env() noexcept -> ex::empty_env { return {}; }
    static auto adapt(ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) |
               ex::let_value([](auto& v) noexcept { return ex::just(std::move(v)); });
    }
};

struct inline_continues_on_adaptor {
    static auto env() noexcept -> ex::empty_env { return {}; }
    static auto adapt(ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) | ex::continues_on(ex::inline_scheduler{});
    }
};

struct inline_starts_on_adaptor {
    static auto env() noexcept -> ex::empty_env { return {}; }
    static auto adapt(ex::sender auto&& s) {
        return ex::starts_on(ex::inline_scheduler{}, std::forward<decltype(s)>(s));
    }
};

struct inline_affine_adaptor {
    static auto env() noexcept { return ex::prop{ex::get_start_scheduler, ex::inline_scheduler{}}; }
    static auto adapt(ex::sender auto&& s) { return std::forward<decltype(s)>(s) | ex::affine(); }
};

struct sequence_second_adaptor {
    static auto env() noexcept -> ex::empty_env { return {}; }
    static auto adapt(ex::sender auto&& s) {
        return ex::ext::sequence(ex::just(), std::forward<decltype(s)>(s));
    }
};

struct write_env_adaptor {
    static auto env() noexcept -> ex::empty_env { return {}; }
    static auto adapt(ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) | ex::write_env(ex::empty_env{});
    }
};

} // namespace

TEMPLATE_TEST_CASE("sender adaptors satisfy shared P2300 pass-through and lifetime laws", "[laws]",
                   identity_then_adaptor, identity_let_value_adaptor, inline_continues_on_adaptor,
                   inline_starts_on_adaptor, inline_affine_adaptor, sequence_second_adaptor,
                   write_env_adaptor) {
    auto adapt = [](ex::sender auto&& s) { return TestType::adapt(std::forward<decltype(s)>(s)); };
    const auto env = TestType::env();

    check_error_passthrough(adapt, env);
    check_stopped_passthrough(adapt, env);
    check_move_only_value(adapt, env);
    check_rvalue_only_sender(adapt, env);
    check_self_destruction(adapt, env);
}

TEST_CASE("sender adaptors preserve forwarding queries and hide non-forwarding queries", "[laws]") {
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) | ex::then([](int v) noexcept { return v; });
    });
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) | ex::upon_error([](int e) noexcept { return e; });
    });
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) | ex::upon_stopped([]() noexcept { return 0; });
    });
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) |
               ex::let_value([](int& v) noexcept { return ex::just(v); });
    });
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) |
               ex::let_error([](int& e) noexcept { return ex::just(e); });
    });
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) |
               ex::let_stopped([]() noexcept { return ex::just(0); });
    });
    check_forwarding_env(
        [](ex::sender auto&& s) { return std::forward<decltype(s)>(s) | ex::affine(); });
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) | ex::continues_on(ex::inline_scheduler{});
    });
    check_forwarding_env([](ex::sender auto&& s) {
        return std::forward<decltype(s)>(s) | ex::write_env(ex::empty_env{});
    });
}

TEST_CASE("strict single-channel receivers verify adaptors do not require unadvertised channels",
          "[laws][archetypes]") {
    int completions = 0;
    std::tuple<int> out{0};

    auto value_op = ex::connect(ex::just(21) | ex::then([](int v) noexcept { return v * 2; }),
                                strict_value_receiver<ex::empty_env, int>{{}, &out, &completions});
    ex::start(value_op);
    REQUIRE(completions == 1);
    REQUIRE(std::get<0>(out) == 42);

    int err = 0;
    completions = 0;
    auto err_op = ex::connect(error_sender<int>{9} | ex::then([](auto&&) noexcept {}),
                              strict_error_receiver<ex::empty_env, int>{{}, &err, &completions});
    ex::start(err_op);
    REQUIRE(completions == 1);
    REQUIRE(err == 9);

    completions = 0;
    auto stop_op = ex::connect(stopped_sender{} | ex::then([](auto&&) noexcept {}),
                               strict_stopped_receiver<ex::empty_env>{{}, &completions});
    ex::start(stop_op);
    REQUIRE(completions == 1);
}

TEST_CASE("ext::from_expected satisfies lifetime and pass-through laws", "[laws][expected]") {
    object_counts counts{};
    {
        auto ok =
            ex::ext::from_expected(std::expected<counted_object, int>{std::in_place, &counts, 42});
        expect_value(std::move(ok), 42);
    }
    REQUIRE(counts.balanced());

    expect_error(ex::ext::from_expected(std::expected<int, int>{std::unexpected(7)}), 7);
    expect_stopped(stopped_sender{} | ex::ext::from_expected());
    expect_error(error_sender<int>{11} | ex::ext::from_expected(), 11);
}

TEST_CASE("simple_allocator archetype boundary rejects non-equality allocators",
          "[laws][archetypes]") {
    STATIC_REQUIRE(ex::support::simple_allocator<counting_allocator<std::byte>>);
    STATIC_REQUIRE_FALSE(ex::support::simple_allocator<non_equality_allocator<std::byte>>);
}
