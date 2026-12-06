// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

// Custom sender providing .affine() member customization (P3941R4 + P4151R1).
struct custom_affine_sender {
    using sender_concept = ex::sender_tag;
    int* affine_calls = nullptr;
    int value = 0;

    using completion_signatures = ex::completion_signatures<ex::set_value_t(int)>;

    auto affine() const noexcept -> value_sender<int> {
        ++(*affine_calls);
        return value_sender<int>{value};
    }

    auto connect(ex::receiver auto&& receiver) const noexcept {
        return ex::connect(ex::just(value), std::forward<decltype(receiver)>(receiver));
    }
};

enum class terminal_mode { value, error, stopped };

constexpr auto env_with_start_scheduler(ex::scheduler auto sched) noexcept {
    return ex::prop{ex::get_start_scheduler, sched};
}

} // namespace

TEST_CASE("execution::affine enforces infallible start_scheduler and customization hooks",
          "[affine]") {
    using affine_plain = decltype(ex::affine(value_sender<int>{0}));
    using fallible_env = decltype(env_with_start_scheduler(fallible_scheduler{}));
    using inline_env = decltype(env_with_start_scheduler(ex::inline_scheduler{}));
    using run_loop_env = decltype(env_with_start_scheduler(test_run_loop::scheduler{}));

    STATIC_REQUIRE(ex::sender<affine_plain>);
    STATIC_REQUIRE_FALSE(ex::sender_in<affine_plain, ex::empty_env>);
    STATIC_REQUIRE_FALSE(ex::sender_in<affine_plain, fallible_env>);
    STATIC_REQUIRE(ex::sender_in<affine_plain, inline_env>);
    STATIC_REQUIRE(ex::sender_in<affine_plain, run_loop_env>);

    SECTION("just member .affine() returns just's operation directly without rescheduling") {
        check_property("just | affine completes synchronously on a queued scheduler", [](auto& p) {
            const int value = p.in_range(-1000, 1000);
            int active_context = 0;
            test_run_loop origin{.id = 1};
            const auto origin_sched = origin.get_scheduler(active_context, dispatch_mode::queued);
            const auto env = env_with_start_scheduler(origin_sched);

            using rcvr_t = strict_value_receiver<std::remove_cvref_t<decltype(env)>, int>;
            STATIC_REQUIRE(
                std::same_as<decltype(ex::connect(ex::just(value) | ex::affine, rcvr_t{env})),
                             decltype(ex::connect(ex::just(value), rcvr_t{env}))>);

            auto run =
                connect_capture<int, int>(ex::just(value) | ex::affine, env, &active_context);
            run.start(); // No origin.drain() — must complete synchronously.
            p.assert_that(origin.schedule_count == 0);
            p.assert_that(origin.pending() == 0);
            p.assert_that(run.valued());
            p.assert_that(run.value() == value);
        });
    }

    SECTION("custom member .affine() is invoked and returns its adapted operation directly") {
        check_property("custom .affine() bypasses rescheduling on a queued scheduler", [](auto& p) {
            const int value = p.in_range(-1000, 1000);
            int active_context = 0;
            test_run_loop origin{.id = 1};
            const auto origin_sched = origin.get_scheduler(active_context, dispatch_mode::queued);
            const auto env = env_with_start_scheduler(origin_sched);
            int affine_calls = 0;

            using rcvr_t = strict_value_receiver<std::remove_cvref_t<decltype(env)>, int>;
            STATIC_REQUIRE(
                std::same_as<decltype(ex::connect(custom_affine_sender{&affine_calls, value} |
                                                      ex::affine(),
                                                  rcvr_t{env})),
                             decltype(ex::connect(value_sender<int>{value}, rcvr_t{env}))>);

            auto run = connect_capture<int, int>(
                custom_affine_sender{&affine_calls, value} | ex::affine(), env, &active_context);
            run.start(); // No origin.drain() — must complete synchronously.
            p.assert_that(affine_calls == 1);
            p.assert_that(origin.schedule_count == 0);
            p.assert_that(origin.pending() == 0);
            p.assert_that(run.valued());
            p.assert_that(run.value() == value);
        });
    }

    SECTION("inline_scheduler start scheduler passes plain senders through without wrapping") {
        check_property(
            "plain sender | affine with inline_scheduler connects directly", [](auto& p) {
                const int value = p.in_range(-1000, 1000);
                const auto env = env_with_start_scheduler(ex::inline_scheduler{});

                using rcvr_t = strict_value_receiver<std::remove_cvref_t<decltype(env)>, int>;
                STATIC_REQUIRE(
                    std::same_as<decltype(ex::connect(value_sender<int>{value} | ex::affine(),
                                                      rcvr_t{env})),
                                 decltype(ex::connect(value_sender<int>{value}, rcvr_t{env}))>);

                auto run = connect_capture<int, int>(value_sender<int>{value} | ex::affine(), env);
                run.start();
                p.assert_that(run.valued());
                p.assert_that(run.value() == value);
            });
    }

    SECTION("same-scheduler elision avoids a second hop for schedule(start_sched)") {
        int active_context = 0;
        test_run_loop origin{.id = 1};
        const auto origin_sched = origin.get_scheduler(active_context, dispatch_mode::queued);
        const auto env = env_with_start_scheduler(origin_sched);

        auto run = connect_capture<void, int>(ex::affine(ex::schedule(origin_sched)), env,
                                              &active_context);
        run.start();
        REQUIRE(origin.schedule_count == 1);
        REQUIRE(origin.pending() == 1);

        origin.drain_one(active_context); // One hop completes directly; no second hop queued.
        REQUIRE(origin.schedule_count == 1);
        REQUIRE(origin.pending() == 0);
        REQUIRE(run.valued());
    }
}

TEST_CASE("execution::affine reschedules all completion channels back to origin and is idempotent",
          "[affine][property]") {
    check_property(
        "affine reschedules arbitrary value/error/stopped completions back to origin", [](auto& p) {
            const auto mode =
                p.one_of(terminal_mode::value, terminal_mode::error, terminal_mode::stopped);
            const int payload = p.in_range(-1000, 1000);
            const bool double_wrap = p.boolean();

            int active_context = 0;
            test_run_loop origin{.id = 1};
            test_run_loop worker{.id = 2};
            auto origin_sched = origin.get_scheduler(active_context);
            auto worker_sched = worker.get_scheduler(active_context);
            auto start_env = env_with_start_scheduler(origin_sched);

            auto run_and_verify = [&](auto&& sender) {
                auto run = connect_capture<int, int>(std::forward<decltype(sender)>(sender),
                                                     start_env, &active_context);
                run.start();
                p.assert_that(worker.schedule_count == 1);
                p.assert_that(origin.schedule_count == 0);
                p.assert_that(!run.done());

                worker.drain(active_context);
                p.assert_that(origin.schedule_count == 1);
                p.assert_that(!run.done());

                origin.drain(active_context);
                p.assert_that(run.completions() == 1);
                p.assert_that(run.completion_context() == origin.id);
                p.assert_that(origin.schedule_count == 1);

                if (mode == terminal_mode::value) {
                    p.assert_that(run.valued());
                    p.assert_that(run.value() == payload);
                } else if (mode == terminal_mode::error) {
                    p.assert_that(run.errored());
                    p.assert_that(run.error() == payload);
                } else {
                    p.assert_that(run.stopped());
                }
            };

            auto wrap = [&](auto&& s) {
                if (double_wrap) {
                    run_and_verify(ex::affine(ex::affine(std::forward<decltype(s)>(s))));
                } else {
                    run_and_verify(ex::affine(std::forward<decltype(s)>(s)));
                }
            };

            if (mode == terminal_mode::value) {
                wrap(ex::just(payload) | ex::continues_on(worker_sched));
            } else if (mode == terminal_mode::error) {
                wrap(ex::just_error(payload) | ex::continues_on(worker_sched));
            } else {
                wrap(ex::just_stopped() | ex::continues_on(worker_sched));
            }
        });
}

TEST_CASE("execution::affine and inline_scheduler omit std::exception_ptr on nonthrowing paths",
          "[affine][nonthrowing]") {
    const auto env = env_with_start_scheduler(ex::inline_scheduler{});
    using start_env = std::remove_cvref_t<decltype(env)>;
    using value_only_receiver = strict_value_receiver<start_env, int>;

    auto work = ex::just(42) | ex::affine();
    STATIC_REQUIRE_FALSE(ex::sender_in<decltype(work)>);
    STATIC_REQUIRE(ex::dependent_sender<decltype(work)>);
    STATIC_REQUIRE(ex::sender_in<decltype(work), start_env>);
    STATIC_REQUIRE(
        std::same_as<decltype(ex::get_completion_signatures<decltype(work), start_env>()),
                     ex::completion_signatures<ex::set_value_t(int)>>);
    STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<decltype(work), start_env>,
                                ex::completion_signatures<ex::set_value_t(int)>>);
    STATIC_REQUIRE(noexcept(ex::connect(std::move(work), value_only_receiver{env})));

    std::tuple<int> out{0};
    int completions = 0;
    auto op = ex::connect(std::move(work), value_only_receiver{env, &out, &completions});
    ex::start(op);
    CHECK(completions == 1);
    CHECK(std::get<0>(out) == 42);
}
