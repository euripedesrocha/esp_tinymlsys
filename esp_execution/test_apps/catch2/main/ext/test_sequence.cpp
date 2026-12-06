// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <expected>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/expected.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/ext/sequence.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

enum class channel_mode { value, error, stopped };

struct padded_op_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t()>;

    template <class Receiver> struct op : ex::support::immovable_operation<op<Receiver>> {
        [[no_unique_address]] Receiver rcvr;
        std::byte payload[64];
        void start() & noexcept { ex::set_value(std::move(rcvr)); }
    };

    auto connect(ex::receiver auto&& rcvr) const noexcept {
        return op<std::decay_t<decltype(rcvr)>>{{}, std::forward<decltype(rcvr)>(rcvr), {}};
    }
};
} // namespace

TEST_CASE("ext::sequence enforces void earlier steps and reports final completion signatures",
          "[ext][sequence][signatures]") {
    STATIC_REQUIRE_FALSE(ex::sender<decltype(ex::ext::sequence(ex::just(7)))>);
    STATIC_REQUIRE(
        ex::sender_in<decltype(ex::ext::sequence(ex::just(), ex::just(42))), ex::empty_env>);
    STATIC_REQUIRE(
        std::same_as<ex::completion_signatures_of_t<
                         decltype(ex::ext::sequence(ex::just(), ex::just(42))), ex::empty_env>,
                     ex::completion_signatures<ex::set_value_t(int)>>);
    STATIC_REQUIRE_FALSE(
        ex::sender_in<decltype(ex::ext::sequence(ex::just(1), ex::just(2))), ex::empty_env>);
    STATIC_REQUIRE_FALSE(
        ex::sender_in<decltype(ex::ext::sequence(ex::just(), ex::just(1), ex::just(2))),
                      ex::empty_env>);
    STATIC_REQUIRE(
        std::same_as<decltype(ex::ext::sequence(ex::just(), ex::just(), ex::just(42))),
                     ex::ext::detail::sequence::sender<decltype(ex::just()), decltype(ex::just()),
                                                       decltype(ex::just(42))>>);
}

TEST_CASE("ext::sequence runs senders in order, supports pipeable move-only values, and repeats",
          "[ext][sequence]") {
    SECTION("multi-step ordering and final value forwarding") {
        std::vector<int> trace;
        auto work = ex::ext::sequence(ex::just() | ex::then([&]() noexcept { trace.push_back(1); }),
                                      ex::just() | ex::then([&]() noexcept { trace.push_back(2); }),
                                      ex::just() | ex::then([&]() noexcept {
                                          trace.push_back(3);
                                          return 42;
                                      }));
        expect_value(std::move(work), 42);
        REQUIRE(trace == std::vector<int>{1, 2, 3});
    }

    SECTION("pipeable form with move-only final value") {
        int first_ran = 0;
        auto work = (ex::just() | ex::then([&]() noexcept { ++first_ran; })) |
                    ex::ext::sequence(ex::just(std::make_unique<int>(99))) |
                    ex::then([](std::unique_ptr<int> value) noexcept { return *value; });
        expect_value(std::move(work), 99);
        REQUIRE(first_ran == 1);
    }

    SECTION("multi-shot repetition") {
        int step_a = 0;
        int step_b = 0;
        auto pair = ex::ext::sequence(ex::just() | ex::then([&]() noexcept { ++step_a; }),
                                      ex::just() | ex::then([&]() noexcept { ++step_b; }));
        expect_void(pair | ex::ext::repeat_n(4));
        REQUIRE(step_a == 4);
        REQUIRE(step_b == 4);
    }
}

TEST_CASE("ext::sequence executes in order and short-circuits on error or stopped",
          "[ext][sequence][property]") {
    check_property(
        "sequence channel matrix short-circuits on earlier error or stopped", [](auto& p) {
            const auto mode_a =
                p.one_of(channel_mode::value, channel_mode::error, channel_mode::stopped);
            const auto mode_b =
                p.one_of(channel_mode::value, channel_mode::error, channel_mode::stopped);
            const int err_a = p.in_range(-50, 50);
            const int val_b = p.in_range(-50, 50);
            const int err_b = p.in_range(-50, 50);

            bool ran_b = false;
            auto first = ex::just() | ex::let_value([&]() noexcept {
                             return ex::ext::from_expected(
                                 mode_a == channel_mode::error
                                     ? std::expected<void, int>{std::unexpected(err_a)}
                                     : std::expected<void, int>{});
                         });

            if (mode_a == channel_mode::stopped) {
                auto run = connect_capture<int, int>(
                    ex::ext::sequence(ex::just_stopped(), ex::just() | ex::then([&]() noexcept {
                                                              ran_b = true;
                                                              return val_b;
                                                          })));
                run.start();
                p.assert_that(run.stopped());
                p.assert_that(!ran_b);
                return;
            }

            if (mode_b == channel_mode::stopped) {
                auto run = connect_capture<int, int>(
                    ex::ext::sequence(std::move(first), ex::just() | ex::let_value([&]() noexcept {
                                                            ran_b = true;
                                                            return ex::just_stopped();
                                                        })));
                run.start();
                if (mode_a == channel_mode::error) {
                    p.assert_that(run.errored());
                    p.assert_that(run.error() == err_a);
                    p.assert_that(!ran_b);
                } else {
                    p.assert_that(run.stopped());
                    p.assert_that(ran_b);
                }
                return;
            }

            auto second = ex::just() | ex::let_value([&]() noexcept {
                              ran_b = true;
                              return ex::ext::from_expected(
                                  mode_b == channel_mode::error
                                      ? std::expected<int, int>{std::unexpected(err_b)}
                                      : std::expected<int, int>{val_b});
                          });
            auto run =
                connect_capture<int, int>(ex::ext::sequence(std::move(first), std::move(second)));
            run.start();
            p.assert_that(run.completions() == 1);
            if (mode_a == channel_mode::error) {
                p.assert_that(run.errored());
                p.assert_that(run.error() == err_a);
                p.assert_that(!ran_b);
            } else if (mode_b == channel_mode::error) {
                p.assert_that(run.errored());
                p.assert_that(run.error() == err_b);
                p.assert_that(ran_b);
            } else {
                p.assert_that(run.valued());
                p.assert_that(run.value() == val_b);
                p.assert_that(ran_b);
            }
        });
}

TEST_CASE("ext::sequence omits std::exception_ptr and stays noexcept on nonthrowing stages",
          "[ext][sequence][nonthrowing]") {
    struct receiver {
        using receiver_concept = ex::receiver_tag;
        int* result;
        void set_value(int value) && noexcept { *result = value; }
    };
    int steps = 0;
    int result = 0;
    auto work = ex::ext::sequence(ex::just() | ex::then([&]() noexcept { ++steps; }),
                                  ex::just() | ex::then([&]() noexcept { return steps + 41; }));
    STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<decltype(work)>,
                                ex::completion_signatures<ex::set_value_t(int)>>);
    STATIC_REQUIRE(noexcept(ex::connect(std::move(work), receiver{})));
    auto operation = ex::connect(std::move(work), receiver{&result});
    ex::start(operation);
    CHECK(steps == 1);
    CHECK(result == 42);
    STATIC_REQUIRE(noexcept(ex::ext::sequence(ex::just(1))));
}

TEST_CASE("ext::sequence uses flat union storage and propagates dependent_sender",
          "[ext][sequence][signatures]") {
    SECTION("operation uses flat union storage (max stage, not sum)") {
        struct empty_void_receiver {
            using receiver_concept = ex::receiver_tag;
            void set_value() && noexcept {}
        };
        auto seq = ex::ext::sequence(padded_op_sender{}, padded_op_sender{}, padded_op_sender{});
        using op_t = decltype(ex::connect(std::move(seq), empty_void_receiver{}));
        STATIC_REQUIRE(sizeof(op_t) >= 64U);
        STATIC_REQUIRE(sizeof(op_t) < 128U);
    }

    SECTION("propagates dependent_sender from affine final stage") {
        using inline_env = ex::prop<ex::get_start_scheduler_t, ex::inline_scheduler>;
        using dep_seq = decltype(ex::ext::sequence(ex::just(), ex::affine(value_sender<int>{1})));
        STATIC_REQUIRE_FALSE(ex::sender_in<dep_seq>);
        STATIC_REQUIRE(ex::dependent_sender<dep_seq>);
        STATIC_REQUIRE(ex::sender_in<dep_seq, inline_env>);
    }
}
