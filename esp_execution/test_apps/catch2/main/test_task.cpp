// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <stdexcept>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

enum class task_error { invalid, busy };
enum class exit_mode { normal, yield_error, sender_error, stopped };

struct typed_error_env {
    using error_types =
        ex::completion_signatures<ex::set_error_t(task_error), ex::set_error_t(int)>;
};

template <class T = void> using typed_task = ex::task<T, typed_error_env>;

struct scope_flag {
    bool* destroyed;
    ~scope_flag() {
        if (destroyed != nullptr) {
            *destroyed = true;
        }
    }
};

struct point2d {
    int x;
    int y;
};

struct pmr_member_factory {
    int bias = 0;

    auto run(std::allocator_arg_t, std::pmr::polymorphic_allocator<std::byte>, int input) const
        -> typed_task<int> {
        const int v = co_await ex::just(input);
        co_return v + bias;
    }
};

struct pmr_child_env {
    using allocator_type = std::pmr::polymorphic_allocator<std::byte>;
    using error_types = ex::completion_signatures<>;
};

struct tag_query_t {
    constexpr auto query(ex::forwarding_query_t) const noexcept -> bool { return true; }
    constexpr auto operator()(const auto& env) const noexcept -> decltype(env.query(*this)) {
        return env.query(*this);
    }
};
inline constexpr tag_query_t tag_query{};

struct tagged_task_env {
    using error_types = ex::completion_signatures<>;
    int tag = 0;

    tagged_task_env() = default;
    explicit tagged_task_env(const auto& env) noexcept
        requires requires { env.query(tag_query); }
        : tag(env.query(tag_query)) {}

    auto query(tag_query_t) const noexcept -> int { return tag; }
};

} // namespace

TEST_CASE(
    "execution::task preserves values, single frame allocation, and RAII cleanup across paths",
    "[task][coro][property]") {
    check_property(
        "task lifecycle across arbitrary loops, move-only payloads, errors, and stopped",
        [](auto& p) {
            const auto values = p.vector_in_range(0, 20, -100, 100);
            const auto mode = p.one_of(exit_mode::normal, exit_mode::yield_error,
                                       exit_mode::sender_error, exit_mode::stopped);
            const auto cut =
                values.empty() ? std::size_t{0} : p.in_range(std::size_t{0}, values.size());

            allocation_counts allocs{};
            object_counts objs{};
            bool destroyed = false;
            bool destroyed_at_completion = false;

            auto coro = [&](std::allocator_arg_t,
                            counting_allocator<std::byte>) -> typed_task<counted_object> {
                scope_flag guard{&destroyed};
                int acc = 0;
                for (std::size_t i = 0; i < values.size(); ++i) {
                    if (mode == exit_mode::yield_error && i == cut) {
                        co_yield ex::with_error(task_error::invalid);
                    }
                    if (mode == exit_mode::sender_error && i == cut) {
                        co_await ex::just_error(task_error::busy);
                    }
                    if (mode == exit_mode::stopped && i == cut) {
                        co_await ex::just_stopped();
                    }
                    const auto [a, b] = co_await ex::just(values[i], 1);
                    acc += a + b;
                }
                if (mode == exit_mode::yield_error && values.empty()) {
                    co_yield ex::with_error(task_error::invalid);
                }
                if (mode == exit_mode::sender_error && values.empty()) {
                    co_await ex::just_error(task_error::busy);
                }
                if (mode == exit_mode::stopped && values.empty()) {
                    co_await ex::just_stopped();
                }
                auto obj = co_await ex::just(counted_object{&objs, acc});
                co_return obj;
            };

            auto work = coro(std::allocator_arg, counting_allocator<std::byte>{&allocs}) |
                        ex::then([&](counted_object obj) noexcept {
                            destroyed_at_completion = destroyed;
                            return obj.value();
                        }) |
                        ex::upon_error([&](auto err) noexcept {
                            destroyed_at_completion = destroyed;
                            if constexpr (std::same_as<decltype(err), task_error>) {
                                return err == task_error::invalid ? -101 : -102;
                            } else {
                                return -103;
                            }
                        }) |
                        ex::upon_stopped([&]() noexcept {
                            destroyed_at_completion = destroyed;
                            return -104;
                        });

            auto run = connect_capture<int>(std::move(work));
            p.assert_that(allocs.allocations == 1);
            run.start();

            p.assert_that(run.completions() == 1);
            p.assert_that(run.valued());
            p.assert_that(destroyed_at_completion);
            p.assert_that(allocs.allocations == 1 && allocs.deallocations == 1);
            p.assert_that(objs.balanced());

            if (mode == exit_mode::normal) {
                int expected = 0;
                for (const int v : values) {
                    expected += v + 1;
                }
                p.assert_that(run.value() == expected);
            } else if (mode == exit_mode::yield_error) {
                p.assert_that(run.value() == -101);
            } else if (mode == exit_mode::sender_error) {
                p.assert_that(run.value() == -102);
            } else {
                p.assert_that(run.value() == -104);
            }
        });
}

TEST_CASE("execution::task handles deep synchronous loops without stack overflow", "[task][coro]") {
    auto tight_sync_loop = [](int iterations) -> ex::task<int> {
        int sum = 0;
        for (int i = 0; i < iterations; ++i) {
            sum += co_await ex::just(1);
        }
        co_return sum;
    };
    expect_value(tight_sync_loop(10'000), 10'000);
}

TEST_CASE("execution::task supports catching exceptions from awaited senders", "[task][coro]") {
    auto catch_exception = []() -> ex::task<int> {
        try {
            co_await ex::just_error(std::make_exception_ptr(std::runtime_error("boom")));
            co_return 0;
        } catch (const std::runtime_error&) {
            co_return 55;
        }
    };
    expect_value(catch_exception(), 55);
}

TEST_CASE("execution::task resumes asynchronously on a FreeRTOS task_context",
          "[task][coro][freertos]") {
    ex::freertos::task_context worker{{.name = "coro", .queue_capacity = 8}};
    auto async_worker_hops = [](ex::scheduler auto sched) -> ex::task<int> {
        int acc = 0;
        for (int i = 1; i <= 4; ++i) {
            co_await (ex::just() | ex::continues_on(sched));
            acc += i;
        }
        co_return acc;
    };
    const auto result =
        ex::freertos::wait(async_worker_hops(worker.get_scheduler()) |
                           ex::upon_error([](std::exception_ptr) noexcept { return -1; }));
    REQUIRE(result.has_value());
    REQUIRE(std::get<0>(*result) == 10);
}

TEST_CASE("execution::task defaults and braced-init co_return match C++26", "[task][coro]") {
    STATIC_REQUIRE(std::same_as<ex::task<int>::allocator_type, std::allocator<std::byte>>);
    STATIC_REQUIRE(std::same_as<ex::task<int>::start_scheduler_type, ex::inline_scheduler>);
    STATIC_REQUIRE(ex::forwarding_query(ex::get_allocator));
    STATIC_REQUIRE_FALSE(std::invocable<ex::get_allocator_t, const ex::empty_env&>);

    auto braced_pair_task = []() -> ex::task<std::pair<int, int>> {
        const int base = co_await ex::just(10);
        co_return {base, base + 5};
    };
    auto braced_aggregate_task = []() -> ex::task<point2d> {
        const int x = co_await ex::just(3);
        co_return {x, x * 4};
    };

    expect_value(braced_pair_task(), std::pair{10, 15});
    auto run = connect_capture<point2d, std::exception_ptr>(braced_aggregate_task());
    run.start();
    REQUIRE(run.value().x == 3);
    REQUIRE(run.value().y == 12);
}

TEST_CASE("execution::task supports pmr monotonic_buffer_resource frame allocation",
          "[task][coro][allocator]") {
    alignas(std::max_align_t) std::array<std::byte, 4096> storage{};
    std::pmr::monotonic_buffer_resource arena{storage.data(), storage.size(),
                                              std::pmr::null_memory_resource()};
    // Intentionally advance the buffer cursor by 1 byte to verify aligned block rebinding.
    (void)arena.allocate(1, 1);

    auto pmr_frame_task = [](std::allocator_arg_t, std::pmr::polymorphic_allocator<std::byte>,
                             int a, int b) -> typed_task<int> {
        const int lhs = co_await ex::just(a);
        const int rhs = co_await ex::just(b);
        co_return lhs + rhs;
    };

    std::pmr::polymorphic_allocator<std::byte> alloc{&arena};
    expect_value(pmr_frame_task(std::allocator_arg, alloc, 19, 23), 42);

    const pmr_member_factory factory{.bias = 7};
    expect_value(factory.run(std::allocator_arg, alloc, 35), 42);
}

TEST_CASE("execution::task decouples frame allocator from receiver get_allocator (P3980R1)",
          "[task][coro][allocator]") {
    alignas(std::max_align_t) std::array<std::byte, 4096> frame_buf{};
    alignas(std::max_align_t) std::array<std::byte, 256> env_buf{};
    std::pmr::monotonic_buffer_resource frame_resource{frame_buf.data(), frame_buf.size(),
                                                       std::pmr::null_memory_resource()};
    std::pmr::monotonic_buffer_resource env_resource{env_buf.data(), env_buf.size(),
                                                     std::pmr::null_memory_resource()};

    auto inspect = [](std::allocator_arg_t, std::pmr::polymorphic_allocator<std::byte>)
        -> ex::task<std::pmr::memory_resource*, pmr_child_env> {
        co_return (co_await ex::read_env(ex::get_allocator)).resource();
    };

    const std::pmr::polymorphic_allocator<std::byte> frame_alloc{&frame_resource};

    SECTION("child sender receives connected receiver's allocator, not frame allocator") {
        const std::pmr::polymorphic_allocator<std::byte> env_alloc{&env_resource};
        expect_value_with_env(inspect(std::allocator_arg, frame_alloc),
                              ex::prop{ex::get_allocator, env_alloc}, &env_resource);
    }

    SECTION("falls back to default allocator_type() when receiver provides no get_allocator") {
        expect_value(inspect(std::allocator_arg, frame_alloc), std::pmr::get_default_resource());
    }
}

TEST_CASE("execution::task forwards custom Environment forwarding queries to awaited senders",
          "[task][coro][environment]") {
    auto read_tag = []() -> ex::task<int, tagged_task_env> {
        co_return co_await ex::read_env(tag_query);
    };
    expect_value_with_env(read_tag(), ex::prop{tag_query, 99}, 99);
}

TEST_CASE("execution::task executes typed error and value paths without std::exception_ptr",
          "[task][nonthrowing]") {
    enum class err_t { failed };
    struct task_env {
        using error_types = ex::completion_signatures<ex::set_error_t(err_t)>;
    };
    struct receiver {
        using receiver_concept = ex::receiver_tag;
        int* value;
        int* errors;
        void set_value(int v) && noexcept { *value = v; }
        void set_error(err_t) && noexcept { ++*errors; }
        void set_stopped() && noexcept {}
    };

    auto ok_coro = []() -> ex::task<int, task_env> {
        const int x = co_await ex::just(40);
        co_return x + 2;
    };
    auto fail_coro = []() -> ex::task<int, task_env> {
        co_await ex::just_error(err_t::failed);
        co_return 0;
    };

    int value = 0;
    int errors = 0;
    auto ok_op = ex::connect(ok_coro(), receiver{&value, &errors});
    ex::start(ok_op);
    CHECK(value == 42);
    CHECK(errors == 0);

    auto fail_op = ex::connect(fail_coro(), receiver{&value, &errors});
    ex::start(fail_op);
    CHECK(errors == 1);
}

TEST_CASE("execution::task rejects reference, const, and throwing-move value types",
          "[task][coro]") {
    struct throwing_move_value {
        throwing_move_value() = default;
        throwing_move_value(throwing_move_value&&) noexcept(false) {}
    };
    STATIC_REQUIRE(ex::support::valid_template_application<ex::task, void>);
    STATIC_REQUIRE(ex::support::valid_template_application<ex::task, int>);
    STATIC_REQUIRE_FALSE(ex::support::valid_template_application<ex::task, int&>);
    STATIC_REQUIRE_FALSE(ex::support::valid_template_application<ex::task, const int>);
    STATIC_REQUIRE_FALSE(ex::support::valid_template_application<ex::task, throwing_move_value>);
}
