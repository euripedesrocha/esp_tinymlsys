// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/async_generator.hpp"
#include "esp_execution/ext/next.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

enum class stream_error { failed };
enum class stop_mode { normal, early_break, error, stopped };

struct typed_stream_env {
    using error_types = ex::completion_signatures<ex::set_error_t(stream_error)>;
};

struct mixed_stream_env {
    using error_types = ex::completion_signatures<ex::set_error_t(stream_error),
                                                  ex::set_error_t(ex::freertos::schedule_error),
                                                  ex::set_error_t(std::exception_ptr)>;
};

struct scope_guard {
    int* counter;
    ~scope_guard() { ++(*counter); }
};

struct static_pool_counts {
    static inline std::size_t allocations = 0;
    static inline std::size_t deallocations = 0;
};

template <class T> struct pool_allocator {
    using value_type = T;

    pool_allocator() = default;
    template <class U> pool_allocator(const pool_allocator<U>&) noexcept {}

    T* allocate(std::size_t count) {
        ++static_pool_counts::allocations;
        return static_cast<T*>(::operator new(count * sizeof(T)));
    }

    void deallocate(T* ptr, std::size_t count) noexcept {
        ++static_pool_counts::deallocations;
        ::operator delete(ptr, count * sizeof(T));
    }

    bool operator==(const pool_allocator&) const = default;
};

struct pool_stream_env {
    using allocator_type = pool_allocator<std::byte>;
    using error_types = ex::completion_signatures<>;
};

} // namespace

TEST_CASE("ext::async_generator preserves values, single allocation, and RAII cleanup across paths",
          "[ext][async_generator][property]") {
    check_property(
        "async_generator lifecycle across arbitrary streams and termination modes", [](auto& prop) {
            const auto input = prop.vector_in_range(0, 23, -1000, 1000);
            const auto mode = prop.one_of(stop_mode::normal, stop_mode::early_break,
                                          stop_mode::error, stop_mode::stopped);
            const auto cut =
                input.empty() ? std::size_t{0} : prop.in_range(std::size_t{0}, input.size());

            allocation_counts allocs{};
            object_counts objs{};
            int guard_destroyed = 0;
            int destroyed_at_error = -1;
            std::vector<int> observed;

            auto produce = [&](std::allocator_arg_t, counting_allocator<std::byte>)
                -> ex::ext::async_generator<counted_object, typed_stream_env> {
                scope_guard guard{&guard_destroyed};
                for (std::size_t i = 0; i < input.size(); ++i) {
                    if (mode == stop_mode::error && i == cut) {
                        co_yield ex::with_error(stream_error::failed);
                    }
                    if (mode == stop_mode::stopped && i == cut) {
                        co_await ex::just_stopped();
                    }
                    co_yield counted_object{&objs, input[i]};
                }
                if (mode == stop_mode::error && input.empty()) {
                    co_yield ex::with_error(stream_error::failed);
                }
                if (mode == stop_mode::stopped && input.empty()) {
                    co_await ex::just_stopped();
                }
            };

            auto consume = [&]() -> ex::task<int, typed_stream_env> {
                auto stream = produce(std::allocator_arg, counting_allocator<std::byte>{&allocs});
                while (const auto item = co_await ex::ext::next(stream)) {
                    observed.push_back(item->value());
                    if (mode == stop_mode::early_break && observed.size() > cut) {
                        break;
                    }
                }
                co_return static_cast<int>(observed.size());
            };

            auto work = consume() | ex::upon_error([&](stream_error err) noexcept {
                            destroyed_at_error = guard_destroyed;
                            return err == stream_error::failed ? -7 : -1;
                        });
            auto run = connect_capture<int>(std::move(work));
            run.start();

            prop.assert_that(run.completions() == 1);
            prop.assert_that(allocs.allocations == 1);
            prop.assert_that(allocs.deallocations == 1);
            prop.assert_that(objs.balanced());
            prop.assert_that(guard_destroyed == 1);

            if (mode == stop_mode::normal) {
                prop.assert_that(run.valued());
                prop.assert_that(observed == input);
            } else if (mode == stop_mode::early_break) {
                prop.assert_that(run.valued());
                const auto expected_len = input.empty() ? std::size_t{0} : cut + 1;
                prop.assert_that(observed.size() == expected_len);
                for (std::size_t i = 0; i < expected_len; ++i) {
                    prop.assert_that(observed[i] == input[i]);
                }
            } else if (mode == stop_mode::error) {
                prop.assert_that(run.valued());
                prop.assert_that(run.value() == -7);
                prop.assert_that(destroyed_at_error == 1);
                prop.assert_that(observed.size() == cut);
            } else {
                prop.assert_that(run.stopped());
                prop.assert_that(observed.size() == cut);
            }
        });
}

TEST_CASE("ext::async_generator allocates once for the whole stream and runs O(1) stack sync",
          "[ext][async_generator][allocator]") {
    allocation_counts stats{};
    constexpr int count = 10'000;

    auto produce = [](std::allocator_arg_t, counting_allocator<std::byte>,
                      int limit) -> ex::ext::async_generator<int, typed_stream_env> {
        for (int i = 0; i < limit; ++i) {
            const int v = co_await ex::just(i);
            co_yield v;
        }
    };

    auto consume = [&]() -> ex::task<int, typed_stream_env> {
        int seen = 0;
        auto stream = produce(std::allocator_arg, counting_allocator<std::byte>{&stats}, count);
        while (const auto item = co_await ex::ext::next(stream)) {
            CHECK(*item == seen);
            ++seen;
        }
        co_return seen;
    };

    expect_value(consume(), count);
    REQUIRE(stats.allocations == 1);
    REQUIRE(stats.deallocations == 1);
}

TEST_CASE("ext::async_generator works across FreeRTOS task_context async hops",
          "[ext][async_generator][freertos]") {
    ex::freertos::task_context worker{{.name = "gen_worker", .queue_capacity = 8}};

    auto produce = [&]() -> ex::ext::async_generator<int, mixed_stream_env> {
        for (int i = 1; i <= 5; ++i) {
            co_await ex::schedule(worker.get_scheduler());
            co_yield i;
        }
    };

    auto consume = [&]() -> ex::task<int, mixed_stream_env> {
        int sum = 0;
        auto stream = produce();
        while (const auto item = co_await ex::ext::next(stream)) {
            sum += *item;
        }
        co_return sum;
    };

    const auto result =
        ex::freertos::wait(consume() | ex::upon_error([](auto) noexcept { return -1; }));
    REQUIRE(result.has_value());
    REQUIRE(std::get<0>(*result) == 15);
}

TEST_CASE("ext::next CPO enforces mutable lvalue streams and dispatches generically",
          "[ext][async_generator][cpo]") {
    using gen_type = ex::ext::async_generator<int, typed_stream_env>;
    STATIC_REQUIRE(ex::ext::async_stream<gen_type>);
    STATIC_REQUIRE(std::invocable<ex::ext::next_t, gen_type&>);
    STATIC_REQUIRE_FALSE(std::invocable<ex::ext::next_t, gen_type>);
    STATIC_REQUIRE_FALSE(std::invocable<ex::ext::next_t, const gen_type&>);

    struct counter_stream {
        int current = 0;
        int limit = 3;

        auto next() noexcept {
            if (current < limit) {
                return ex::just(std::optional<int>{++current});
            }
            return ex::just(std::optional<int>{std::nullopt});
        }
    };

    STATIC_REQUIRE(ex::ext::async_stream<counter_stream>);
    counter_stream stream{};
    int sum = 0;
    for (;;) {
        const auto item = ex::freertos::wait(ex::ext::next(stream));
        REQUIRE(item.has_value());
        const auto& value = std::get<0>(*item);
        if (!value) {
            break;
        }
        sum += *value;
    }
    REQUIRE(sum == 6);
}

TEST_CASE("ext::async_generator uses Environment::allocator_type as its default frame allocator",
          "[ext][async_generator][allocator]") {
    STATIC_REQUIRE(std::same_as<ex::ext::async_generator<int, pool_stream_env>::allocator_type,
                                pool_allocator<std::byte>>);

    static_pool_counts::allocations = 0;
    static_pool_counts::deallocations = 0;

    auto produce = []() -> ex::ext::async_generator<int, pool_stream_env> {
        co_yield 20;
        co_yield 22;
    };

    {
        auto stream = produce();
        REQUIRE(static_pool_counts::allocations == 1);
        REQUIRE(static_pool_counts::deallocations == 0);

        int sum = 0;
        for (;;) {
            const auto item = ex::freertos::wait(ex::ext::next(stream));
            REQUIRE(item.has_value());
            const auto& value = std::get<0>(*item);
            if (!value) {
                break;
            }
            sum += *value;
        }
        REQUIRE(sum == 42);
    }

    REQUIRE(static_pool_counts::allocations == 1);
    REQUIRE(static_pool_counts::deallocations == 1);
}

TEST_CASE("ext::async_generator executes values and typed errors without std::exception_ptr",
          "[ext][async_generator][nonthrowing]") {
    enum class err_t { failed };
    struct stream_env {
        using error_types = ex::completion_signatures<ex::set_error_t(err_t)>;
    };
    struct receiver {
        using receiver_concept = ex::receiver_tag;
        int* sum;
        int* errors;
        void set_value(int v) && noexcept { *sum = v; }
        void set_error(err_t) && noexcept { ++*errors; }
        void set_stopped() && noexcept {}
    };

    auto produce_ok = []() -> ex::ext::async_generator<int, stream_env> {
        co_yield 10;
        co_yield 32;
    };
    auto produce_fail = []() -> ex::ext::async_generator<int, stream_env> {
        co_yield 10;
        co_await ex::just_error(err_t::failed);
    };
    auto consume = [](auto make_stream) -> ex::task<int, stream_env> {
        int total = 0;
        auto stream = make_stream();
        while (const auto item = co_await ex::ext::next(stream)) {
            total += *item;
        }
        co_return total;
    };

    int sum = 0;
    int errors = 0;
    auto ok_op = ex::connect(consume(produce_ok), receiver{&sum, &errors});
    ex::start(ok_op);
    CHECK(sum == 42);
    CHECK(errors == 0);

    auto fail_op = ex::connect(consume(produce_fail), receiver{&sum, &errors});
    ex::start(fail_op);
    CHECK(errors == 1);
}

TEST_CASE("ext::async_generator rejects reference, const, and throwing-move value types",
          "[ext][async_generator]") {
    struct throwing_move_value {
        throwing_move_value() = default;
        throwing_move_value(throwing_move_value&&) noexcept(false) {}
    };
    STATIC_REQUIRE(ex::support::valid_template_application<ex::ext::async_generator, int>);
    STATIC_REQUIRE_FALSE(ex::support::valid_template_application<ex::ext::async_generator, int&>);
    STATIC_REQUIRE_FALSE(
        ex::support::valid_template_application<ex::ext::async_generator, const int>);
    STATIC_REQUIRE_FALSE(
        ex::support::valid_template_application<ex::ext::async_generator, throwing_move_value>);
}
