// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <expected>
#include <memory>
#include <type_traits>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/expected.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

enum class parse_error { empty, overflow };

struct non_expected_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t(int)>;
};

} // namespace

TEST_CASE("from_expected completion signatures and constraints match expected channels",
          "[ext][expected][signatures]") {
    STATIC_REQUIRE(
        ex::sender<decltype(ex::ext::from_expected(std::expected<int, parse_error>{1}))>);
    STATIC_REQUIRE(
        ex::sender<decltype(ex::ext::from_expected(std::expected<void, parse_error>{}))>);
    STATIC_REQUIRE(std::same_as<
                   ex::completion_signatures_of_t<decltype(ex::ext::from_expected(
                                                      std::expected<int, parse_error>{1})),
                                                  ex::empty_env>,
                   ex::completion_signatures<ex::set_value_t(int), ex::set_error_t(parse_error)>>);
    STATIC_REQUIRE(
        std::same_as<ex::completion_signatures_of_t<decltype(ex::ext::from_expected(
                                                        std::expected<void, parse_error>{})),
                                                    ex::empty_env>,
                     ex::completion_signatures<ex::set_value_t(), ex::set_error_t(parse_error)>>);
    STATIC_REQUIRE(
        std::same_as<
            ex::completion_signatures_of_t<decltype(ex::just(std::expected<int, parse_error>{1}) |
                                                    ex::ext::from_expected()),
                                           ex::empty_env>,
            ex::completion_signatures<ex::set_value_t(int), ex::set_error_t(parse_error)>>);
    STATIC_REQUIRE_FALSE(
        ex::sender_in<decltype(ex::ext::from_expected(non_expected_sender{})), ex::empty_env>);
}

TEST_CASE("from_expected factory and adaptor round-trip value and error channels",
          "[ext][expected][property]") {
    check_property("from_expected factory and pipeable adaptor preserve value/error payloads",
                   [](auto& p) {
                       const bool ok = p.boolean();
                       const int val = p.template arbitrary<int>();
                       const int err = p.template arbitrary<int>();
                       const std::expected<int, int> input =
                           ok ? std::expected<int, int>{val} : std::unexpected(err);

                       auto factory_run = connect_capture<int, int>(ex::ext::from_expected(input));
                       factory_run.start();
                       p.assert_that(factory_run.completions() == 1);

                       auto adaptor_run =
                           connect_capture<int, int>(ex::just(input) | ex::ext::from_expected());
                       adaptor_run.start();
                       p.assert_that(adaptor_run.completions() == 1);

                       if (ok) {
                           p.assert_that(factory_run.valued() && factory_run.value() == val);
                           p.assert_that(adaptor_run.valued() && adaptor_run.value() == val);
                       } else {
                           p.assert_that(factory_run.errored() && factory_run.error() == err);
                           p.assert_that(adaptor_run.errored() && adaptor_run.error() == err);
                       }
                   });
}

TEST_CASE("from_expected handles void, move-only values, pass-through channels, and repetition",
          "[ext][expected]") {
    SECTION("void expected value and error") {
        expect_void(ex::ext::from_expected(std::expected<void, parse_error>{}));
        expect_error(ex::ext::from_expected(
                         std::expected<void, parse_error>{std::unexpected(parse_error::empty)}),
                     parse_error::empty);
    }

    SECTION("move-only value") {
        object_counts counts{};
        {
            auto work = ex::ext::from_expected(
                std::expected<counted_object, parse_error>{std::in_place, &counts, 7});
            expect_value(std::move(work), 7);
        }
        REQUIRE(counts.balanced());
    }

    SECTION("upstream error and stopped pass through untouched") {
        expect_error(
            ex::just_error(99) | ex::then([]() noexcept -> std::expected<void, parse_error> {
                return {};
            }) | ex::ext::from_expected(),
            99);
        expect_stopped(ex::just_stopped() |
                       ex::then([]() noexcept -> std::expected<void, parse_error> { return {}; }) |
                       ex::ext::from_expected());
    }

    SECTION("multi-shot compatibility inside repeat_until") {
        int attempts = 0;
        auto step = ex::just() | ex::then([&]() noexcept -> std::expected<void, parse_error> {
                        ++attempts;
                        if (attempts == 3) {
                            return std::unexpected(parse_error::overflow);
                        }
                        return {};
                    }) |
                    ex::ext::from_expected();
        expect_error(step | ex::ext::repeat_until([&]() noexcept { return attempts >= 5; }),
                     parse_error::overflow);
        REQUIRE(attempts == 3);
    }
}

TEST_CASE("from_expected enforces const payloads, SFINAE receiver_of, and noexcept",
          "[ext][expected][nonthrowing]") {
    SECTION("rejects const std::expected<move_only<int>, int>&& upstream") {
        struct const_expected_sender {
            using sender_concept = ex::sender_tag;
            using completion_signatures = ex::completion_signatures<ex::set_value_t(
                const std::expected<move_only<int>, int>&&)>;
        };
        using bad_const_exp = decltype(ex::ext::from_expected(const_expected_sender{}));
        STATIC_REQUIRE_FALSE(ex::sender_in<bad_const_exp>);
    }

    SECTION("preserves const value_type qualification in std::expected<const int, int>") {
        struct rvalue_int_receiver {
            using receiver_concept = ex::receiver_tag;
            void set_value(int&&) && noexcept {}
            void set_error(int&&) && noexcept {}
        };
        struct const_int_receiver {
            using receiver_concept = ex::receiver_tag;
            int* out;
            void set_value(const int& v) && noexcept { *out = v; }
            void set_error(int) && noexcept {}
        };
        auto work = ex::ext::from_expected(std::expected<const int, int>{42});
        STATIC_REQUIRE(noexcept(ex::ext::from_expected(std::expected<int, int>{1})));
        STATIC_REQUIRE(
            std::same_as<
                ex::completion_signatures_of_t<decltype(work)>,
                ex::completion_signatures<ex::set_value_t(const int&&), ex::set_error_t(int)>>);
        STATIC_REQUIRE_FALSE(ex::sender_to<decltype(work), rvalue_int_receiver>);
        STATIC_REQUIRE(ex::sender_to<decltype(work), const_int_receiver>);
        int out = 0;
        auto op = ex::connect(std::move(work), const_int_receiver{&out});
        ex::start(op);
        REQUIRE(out == 42);
    }

    SECTION("basic_receiver rejects incompatible std::expected payload without hard error") {
        struct int_only_receiver {
            using receiver_concept = ex::receiver_tag;
            void set_value(int) && noexcept {}
            void set_error(int) && noexcept {}
        };
        auto work = ex::ext::from_expected(std::expected<int, int>{1});
        using rcvr_t = ex::support::basic_receiver<decltype(work), int_only_receiver,
                                                   std::integral_constant<std::size_t, 0>>;
        STATIC_REQUIRE(
            ex::receiver_of<rcvr_t,
                            ex::completion_signatures<ex::set_value_t(std::expected<int, int>)>>);
        STATIC_REQUIRE_FALSE(
            ex::receiver_of<rcvr_t,
                            ex::completion_signatures<ex::set_value_t(std::expected<void*, int>)>>);
    }
}
