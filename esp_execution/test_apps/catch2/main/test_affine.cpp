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

struct affine_task_env {
    using start_scheduler_type = test_run_loop::scheduler;
    using error_types = ex::completion_signatures<ex::set_error_t(int)>;
};

struct inline_typed_env {
    using error_types = ex::completion_signatures<ex::set_error_t(int)>;
};

enum class hop_target { origin, worker, inline_just };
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

TEST_CASE("execution::task scheduler affinity holds across arbitrary multi-context hop sequences",
          "[affine][task][coro][property]") {
    check_property(
        "opt-in affine task always resumes on origin while default inline task does not",
        [](auto& p) {
            const auto hop_count = p.in_range(std::size_t{0}, std::size_t{12});
            std::vector<hop_target> hops;
            hops.reserve(hop_count);
            for (std::size_t i = 0; i < hop_count; ++i) {
                hops.push_back(
                    p.one_of(hop_target::origin, hop_target::worker, hop_target::inline_just));
            }
            const auto mode =
                p.one_of(terminal_mode::value, terminal_mode::error, terminal_mode::stopped);
            const int payload = p.in_range(-50, 50);

            auto make_hop_task = [&]<class TaskEnv>(auto origin_sched, auto worker_sched,
                                                    auto on_hop) -> ex::task<int, TaskEnv> {
                int acc = 0;
                for (const auto hop : hops) {
                    if (hop == hop_target::origin) {
                        acc += co_await (ex::just(1) | ex::continues_on(origin_sched));
                    } else if (hop == hop_target::worker) {
                        acc += co_await (ex::just(1) | ex::continues_on(worker_sched));
                    } else {
                        acc += co_await ex::just(1);
                    }
                    on_hop(hop);
                }
                if (mode == terminal_mode::error) {
                    co_await (ex::just_error(payload) | ex::continues_on(worker_sched));
                } else if (mode == terminal_mode::stopped) {
                    co_await (ex::just_stopped() | ex::continues_on(worker_sched));
                }
                co_return acc + payload;
            };

            // Opt-in affine task: every co_await resumes and completes on origin.
            {
                int active_context = 0;
                test_run_loop origin{.id = 1};
                test_run_loop worker{.id = 2};
                auto origin_sched = origin.get_scheduler(active_context);
                auto worker_sched = worker.get_scheduler(active_context);
                std::vector<int> observed_contexts;

                auto run = connect_capture<int, int>(
                    ex::starts_on(origin_sched, make_hop_task.template operator()<affine_task_env>(
                                                    origin_sched, worker_sched,
                                                    [&](hop_target) {
                                                        observed_contexts.push_back(active_context);
                                                    })),
                    ex::empty_env{}, &active_context);
                run.start();
                while (origin.pending() > 0 || worker.pending() > 0) {
                    if (origin.pending() > 0 && worker.pending() > 0) {
                        if (p.boolean()) {
                            origin.drain_one(active_context);
                        } else {
                            worker.drain_one(active_context);
                        }
                    } else if (origin.pending() > 0) {
                        origin.drain_one(active_context);
                    } else {
                        worker.drain_one(active_context);
                    }
                }

                p.assert_that(run.completions() == 1);
                p.assert_that(run.completion_context() == origin.id);
                p.assert_that(observed_contexts.size() == hops.size());
                for (const int ctx : observed_contexts) {
                    p.assert_that(ctx == origin.id);
                }
                if (mode == terminal_mode::value) {
                    p.assert_that(run.valued());
                    p.assert_that(run.value() == static_cast<int>(hops.size()) + payload);
                } else if (mode == terminal_mode::error) {
                    p.assert_that(run.errored());
                    p.assert_that(run.error() == payload);
                } else {
                    p.assert_that(run.stopped());
                }
            }

            // Default inline_scheduler task: never adds hidden origin reschedules.
            {
                int active_context = 0;
                test_run_loop origin{.id = 1};
                test_run_loop worker{.id = 2};
                auto origin_sched = origin.get_scheduler(active_context);
                auto worker_sched = worker.get_scheduler(active_context);
                int explicit_origin_hops = 0;

                auto run = connect_capture<int, int>(
                    ex::starts_on(origin_sched, make_hop_task.template operator()<inline_typed_env>(
                                                    origin_sched, worker_sched,
                                                    [&](hop_target hop) {
                                                        if (hop == hop_target::origin) {
                                                            ++explicit_origin_hops;
                                                        }
                                                    })),
                    ex::empty_env{}, &active_context);
                run.start();
                while (origin.pending() > 0 || worker.pending() > 0) {
                    if (origin.pending() > 0) {
                        origin.drain_one(active_context);
                    } else {
                        worker.drain_one(active_context);
                    }
                }

                p.assert_that(run.completions() == 1);
                p.assert_that(origin.schedule_count == 1 + explicit_origin_hops);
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
