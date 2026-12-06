// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <coroutine>
#include <exception>
#include <stdexcept>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/as_awaitable.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution/read_env.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

struct test_env_query : ex::forwarding_query_t {
    constexpr auto operator()(const auto& e) const noexcept -> decltype(auto(e.query(*this))) {
        return e.query(*this);
    }
};

struct direct_awaiter {
    int value;
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    int await_resume() const noexcept { return value; }
};

struct member_awaitable {
    int value;
    auto operator co_await() const noexcept -> direct_awaiter { return {value}; }
};

struct free_awaitable {
    int value;
};
auto operator co_await(const free_awaitable& a) noexcept -> direct_awaiter { return {a.value}; }

template <class Expr, class Promise>
concept can_as_awaitable = requires(Expr&& expr, Promise& promise) {
    ex::as_awaitable(std::forward<Expr>(expr), promise);
};

// Minimal standalone coroutine driver exercising with_awaitable_senders and as_awaitable directly.
template <bool DirectIntError> struct coro_driver {
    struct outcome {
        int value = 0;
        int direct_error = 0;
        bool stopped = false;
        bool finished = false;
        int destroyed = 0;
    };

    struct promise_type : ex::with_awaitable_senders<promise_type> {
        outcome* out = nullptr;
        int env_value = 99;

        auto get_return_object() noexcept -> coro_driver {
            return {std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        auto initial_suspend() noexcept -> std::suspend_always { return {}; }
        auto final_suspend() noexcept -> std::suspend_always { return {}; }
        void return_value(int v) noexcept {
            out->value = v;
            out->finished = true;
        }
        void unhandled_exception() { std::rethrow_exception(std::current_exception()); }

        auto get_env() const noexcept { return ex::prop{test_env_query{}, env_value}; }

        void unhandled_error(int err) noexcept
            requires DirectIntError
        {
            out->direct_error = err;
        }
        void unhandled_stopped() noexcept { out->stopped = true; }
        void complete_and_destroy() noexcept {
            ++out->destroyed;
            std::coroutine_handle<promise_type>::from_promise(*this).destroy();
        }
    };

    std::coroutine_handle<promise_type> handle;

    void run(outcome& out, int env_val = 99) {
        handle.promise().out = &out;
        handle.promise().env_value = env_val;
        handle.resume();
        if (out.destroyed == 0 && handle.done()) {
            handle.destroy();
            ++out.destroyed;
        }
    }
};

using direct_err_coro = coro_driver<true>;
using throwing_err_coro = coro_driver<false>;

} // namespace

TEST_CASE("as_awaitable passes through already-awaitable types and enforces sender constraints",
          "[as_awaitable][coro]") {
    direct_err_coro::promise_type promise{};

    // Direct awaiter, member operator co_await, and free operator co_await pass through unchanged.
    direct_awaiter direct{11};
    auto& direct_ref = ex::as_awaitable(direct, promise);
    STATIC_REQUIRE(std::same_as<decltype(direct_ref), direct_awaiter&>);
    REQUIRE(&direct_ref == &direct);
    REQUIRE(ex::as_awaitable(member_awaitable{22}, promise).value == 22);
    REQUIRE(ex::as_awaitable(free_awaitable{33}, promise).value == 33);

    // Non-awaitable, non-sender types and ambiguous multi-value senders are rejected cleanly.
    using ambiguous_sender = signature_sender<ex::set_value_t(int), ex::set_value_t(double)>;
    STATIC_REQUIRE_FALSE(can_as_awaitable<int, direct_err_coro::promise_type>);
    STATIC_REQUIRE_FALSE(can_as_awaitable<ambiguous_sender, direct_err_coro::promise_type>);

    // Sender awaitables are immovable because their receiver holds a pointer to *this.
    using awaitable_t =
        decltype(ex::as_awaitable(ex::just(1), std::declval<direct_err_coro::promise_type&>()));
    STATIC_REQUIRE_FALSE(std::copy_constructible<awaitable_t>);
    STATIC_REQUIRE_FALSE(std::move_constructible<awaitable_t>);

    auto coro = []() -> direct_err_coro {
        const int a = co_await direct_awaiter{10};
        const int b = co_await member_awaitable{12};
        const int c = co_await free_awaitable{20};
        co_return a + b + c;
    }();
    direct_err_coro::outcome out{};
    coro.run(out);
    REQUIRE((out.finished && out.value == 42 && out.destroyed == 1));
}

TEST_CASE("as_awaitable maps void, single, tuple, move-only, and env-queried sender values",
          "[as_awaitable][coro]") {
    auto coro = []() -> direct_err_coro {
        co_await ex::just();
        const int single = co_await ex::just(10);
        auto [x, y] = co_await ex::just(5, 7);
        auto owned = co_await ex::just(move_only<int>{8});
        const int queried = co_await ex::read_env(test_env_query{});
        co_return single + x + y + owned.value + queried;
    }();
    direct_err_coro::outcome out{};
    coro.run(out, 12);
    REQUIRE((out.finished && out.value == 42 && out.destroyed == 1));
}

TEST_CASE("as_awaitable handles inline vs deferred resumption and error/stopped routing",
          "[as_awaitable][coro]") {
    SECTION("deferred value completion suspends and resumes coroutine") {
        deferred_completion pending{};
        auto coro = [&pending]() -> direct_err_coro {
            co_await deferred_sender{&pending};
            co_return 77;
        }();
        direct_err_coro::outcome out{};
        coro.run(out);
        REQUIRE((pending.starts == 1 && !out.finished && out.destroyed == 0));
        pending.deliver(completion_kind::value);
        REQUIRE((out.finished && out.value == 77));
        coro.handle.destroy();
    }

    SECTION("direct_error_handler routes typed errors to unhandled_error without resuming") {
        bool resumed_after = false;
        auto inline_coro = [&]() -> direct_err_coro {
            co_await ex::just_error(19);
            resumed_after = true;
            co_return 0;
        }();
        direct_err_coro::outcome inline_out{};
        inline_coro.run(inline_out);
        REQUIRE((!inline_out.finished && !resumed_after && inline_out.direct_error == 19 &&
                 inline_out.destroyed == 1));

        deferred_completion pending{};
        auto deferred_coro = [&]() -> direct_err_coro {
            co_await deferred_sender{&pending};
            resumed_after = true;
            co_return 0;
        }();
        direct_err_coro::outcome deferred_out{};
        deferred_coro.run(deferred_out);
        pending.deliver(completion_kind::error);
        REQUIRE((!deferred_out.finished && !resumed_after && deferred_out.direct_error == 42 &&
                 deferred_out.destroyed == 1));
    }

    SECTION("fallback error path throws exception_ptr, system_error, and arbitrary errors") {
        auto coro = []() -> throwing_err_coro {
            int sum = 0;
            try {
                co_await ex::just_error(std::make_exception_ptr(std::runtime_error("boom")));
            } catch (const std::runtime_error&) {
                sum += 10;
            }
            try {
                co_await ex::just_error(std::make_error_code(std::errc::timed_out));
            } catch (const std::system_error& e) {
                if (e.code() == std::errc::timed_out) {
                    sum += 20;
                }
            }
            try {
                co_await ex::just_error(12);
            } catch (int code) {
                sum += code;
            }
            co_return sum;
        }();
        throwing_err_coro::outcome out{};
        coro.run(out);
        REQUIRE((out.finished && out.value == 42 && out.destroyed == 1));
    }

    SECTION("stopped completion invokes unhandled_stopped and destroys frame (inline & deferred)") {
        bool resumed_after = false;
        auto inline_coro = [&]() -> direct_err_coro {
            co_await ex::just_stopped();
            resumed_after = true;
            co_return 0;
        }();
        direct_err_coro::outcome inline_out{};
        inline_coro.run(inline_out);
        REQUIRE((!inline_out.finished && !resumed_after && inline_out.stopped &&
                 inline_out.destroyed == 1));

        deferred_completion pending{};
        auto deferred_coro = [&]() -> direct_err_coro {
            co_await deferred_sender{&pending};
            resumed_after = true;
            co_return 0;
        }();
        direct_err_coro::outcome deferred_out{};
        deferred_coro.run(deferred_out);
        pending.deliver(completion_kind::stopped);
        REQUIRE((!deferred_out.finished && !resumed_after && deferred_out.stopped &&
                 deferred_out.destroyed == 1));
    }
}
