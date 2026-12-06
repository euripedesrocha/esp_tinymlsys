// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <concepts>
#include <exception>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"

namespace {

namespace execution = esp::execution;
using namespace esp_execution_test;

struct throwing_error_handler {
    void operator()(int) const;
};

struct throwing_stopped_handler {
    void operator()() const;
};

struct multi_error_sender {
    using sender_concept = execution::sender_tag;

    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(), execution::set_error_t(int),
                                         execution::set_error_t(long), execution::set_stopped_t()>;
};

struct multi_error_handler {
    void operator()(int) const noexcept {}
    void operator()(long) const noexcept {}
};

struct stopped_handler {
    void operator()() const noexcept {}
};
template <class Sender, class Callable>
concept can_upon_error = requires(Sender&& sender, Callable&& callable) {
    requires execution::sender_in<decltype(execution::upon_error(
        std::forward<Sender>(sender), std::forward<Callable>(callable)))>;
};

template <class Sender, class Callable>
concept can_upon_stopped = requires(Sender&& sender, Callable&& callable) {
    requires execution::sender_in<decltype(execution::upon_stopped(
        std::forward<Sender>(sender), std::forward<Callable>(callable)))>;
};

struct continuation_env_query : execution::forwarding_query_t {};
struct unavailable_env_query : execution::forwarding_query_t {};

struct continuation_test_env {
    constexpr void query(continuation_env_query) const noexcept {}
};

struct unavailable_env {
    constexpr void query(unavailable_env_query) const noexcept {}
};

template <class Env, class Query>
concept has_env_query = requires(const Env& env, Query query) { env.query(query); };

template <class Tag> struct environment_dependent_sender {
    using sender_concept = execution::sender_tag;

    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        if constexpr ((has_env_query<Env, unavailable_env_query> || ...)) {
            throw execution::invalid_completion_signatures_error{};
        } else if constexpr (std::same_as<Tag, execution::set_stopped_t>) {
            if constexpr ((has_env_query<Env, continuation_env_query> || ...)) {
                return execution::completion_signatures<execution::set_stopped_t()>{};
            } else {
                return execution::completion_signatures<execution::set_value_t(int)>{};
            }
        } else {
            return execution::completion_signatures<Tag(
                std::conditional_t<(has_env_query<Env, continuation_env_query> || ...), long,
                                   int>)>{};
        }
    }

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        Receiver receiver;

        void start() & noexcept {
            if constexpr (has_env_query<execution::env_of_t<Receiver>, continuation_env_query>) {
                if constexpr (std::same_as<Tag, execution::set_stopped_t>) {
                    Tag{}(std::move(receiver));
                } else {
                    Tag{}(std::move(receiver), 1L);
                }
            } else if constexpr (std::same_as<Tag, execution::set_stopped_t>) {
                execution::set_value(std::move(receiver), 1);
            } else {
                Tag{}(std::move(receiver), 1);
            }
        }
    };

    auto connect(execution::receiver auto receiver) const {
        return operation<decltype(receiver)>{std::move(receiver)};
    }
};

struct environment_handler {
    int operator()(int) const noexcept { return 1; }
    int operator()(long) const noexcept { return 42; }
    int operator()() const noexcept { return 42; }
};

struct default_environment_handler {
    int operator()(int) const noexcept { return 1; }
    int operator()(long) const = delete;
    int operator()() const = delete;
};

struct throwing_environment_handler {
    int operator()(int) const noexcept { return 1; }
    int operator()(long) const noexcept(false) { return 42; }
    int operator()() const noexcept(false) { return 42; }
};

template <class Tag> void check_receiver_environment(auto adaptor) {
    using source = environment_dependent_sender<Tag>;
    using valid = decltype(adaptor(source{}, environment_handler{}));
    using incompatible = decltype(adaptor(source{}, default_environment_handler{}));
    using throwing = decltype(adaptor(source{}, throwing_environment_handler{}));
    using receiver = capture_receiver<int, std::exception_ptr, continuation_test_env>;
    using unavailable_receiver = capture_receiver<int, std::exception_ptr, unavailable_env>;

    STATIC_REQUIRE(execution::sender_in<valid, continuation_test_env>);
    STATIC_REQUIRE(execution::sender_in<incompatible>);
    STATIC_REQUIRE(execution::sender_in<throwing>);
    STATIC_REQUIRE_FALSE(execution::sender_in<incompatible, continuation_test_env>);
    STATIC_REQUIRE(execution::sender_in<throwing, continuation_test_env>);
    STATIC_REQUIRE_FALSE(execution::sender_in<valid, unavailable_env>);
    STATIC_REQUIRE_FALSE(can_connect<valid, unavailable_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<const valid&, unavailable_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<incompatible, receiver>);
    STATIC_REQUIRE_FALSE(can_connect<const incompatible&, receiver>);
    STATIC_REQUIRE(can_connect<throwing, receiver>);
    STATIC_REQUIRE(can_connect<const throwing&, receiver>);

    auto work = adaptor(source{}, environment_handler{});
    SECTION("rvalue connection") {
        expect_value_with_env(std::move(work), continuation_test_env{}, 42);
    }
    SECTION("const lvalue connection") {
        expect_value_with_env(std::as_const(work), continuation_test_env{}, 42);
    }
}

void check_environment_only_composition(execution::sender auto work) {
    using sender = decltype(work);
    using default_receiver = capture_receiver<int, std::exception_ptr, execution::empty_env>;
    using unavailable_receiver = capture_receiver<int, std::exception_ptr, unavailable_env>;
    STATIC_REQUIRE_FALSE(execution::sender_in<sender>);
    STATIC_REQUIRE(execution::sender_in<sender, continuation_test_env>);
    STATIC_REQUIRE_FALSE(execution::sender_in<sender, unavailable_env>);
    STATIC_REQUIRE_FALSE(can_connect<sender, default_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<const sender&, unavailable_receiver>);

    SECTION("rvalue connection") {
        expect_value_with_env(std::move(work), continuation_test_env{}, 42);
    }
    SECTION("const lvalue connection") {
        expect_value_with_env(std::as_const(work), continuation_test_env{}, 42);
    }
}

} // namespace
TEST_CASE("upon_error handles errors as value completions", "[upon_error]") {
    int handled = 0;
    auto work = execution::just_error(17) | execution::upon_error([&handled](int error) noexcept {
                    handled = error;
                    return 42;
                });
    expect_value(std::move(work), 42);
    REQUIRE(handled == 17);
    STATIC_REQUIRE(can_upon_error<decltype(execution::just_error(1)), throwing_error_handler>);
}

TEST_CASE("upon_error deduplicates transformed signatures", "[upon_error][signatures]") {
    using transformed_sender =
        decltype(execution::upon_error(multi_error_sender{}, multi_error_handler{}));

    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<transformed_sender>,
                                execution::completion_signatures<execution::set_value_t(),
                                                                 execution::set_stopped_t()>>);
}

TEST_CASE("upon_error leaves values and stopped completions unchanged", "[upon_error]") {
    auto handler = [](int) noexcept { return 0; };
    expect_value(execution::just(42) | execution::upon_error(handler), 42);
    expect_stopped(execution::just_stopped() | execution::upon_error(handler));
}

TEST_CASE("upon_stopped handles stopped as a value completion", "[upon_stopped]") {
    int handled = 0;
    auto work = execution::just_stopped() | execution::upon_stopped([&handled]() noexcept {
                    handled += 1;
                    return 42;
                });
    expect_value(std::move(work), 42);
    REQUIRE(handled == 1);
    STATIC_REQUIRE(can_upon_stopped<decltype(execution::just_stopped()), throwing_stopped_handler>);
}

TEST_CASE("upon_stopped deduplicates transformed signatures", "[upon_stopped][signatures]") {
    using transformed_sender =
        decltype(execution::upon_stopped(multi_error_sender{}, stopped_handler{}));

    STATIC_REQUIRE(
        std::same_as<
            execution::completion_signatures_of_t<transformed_sender>,
            execution::completion_signatures<execution::set_value_t(), execution::set_error_t(int),
                                             execution::set_error_t(long)>>);
}

TEST_CASE("upon_stopped leaves values and errors unchanged", "[upon_stopped]") {
    int handled = 0;
    auto handler = [&handled]() noexcept {
        handled += 1;
        return 0;
    };
    expect_value(execution::just(42) | execution::upon_stopped(handler), 42);
    expect_error(execution::just_error(17) | execution::upon_stopped(handler), 17);
    REQUIRE(handled == 0);
}

TEST_CASE("then validates its callable against the receiver environment", "[then][environment]") {
    check_receiver_environment<execution::set_value_t>(execution::then);
}

TEST_CASE("upon_error validates its callable against the receiver environment",
          "[upon_error][environment]") {
    check_receiver_environment<execution::set_error_t>(execution::upon_error);
}

TEST_CASE("upon_stopped validates its callable against the receiver environment",
          "[upon_stopped][environment]") {
    check_receiver_environment<execution::set_stopped_t>(execution::upon_stopped);
}

TEST_CASE("then assembles before its required receiver environment is available",
          "[then][environment]") {
    using source = environment_dependent_sender<execution::set_value_t>;
    SECTION("predecessor has no signatures in empty_env") {
        using gated = esp_execution_test::environment_only_sender<source, continuation_test_env>;
        check_environment_only_composition(execution::then(gated{source{}}, environment_handler{}));
    }
    SECTION("callable accepts only the receiver environment's value shape") {
        check_environment_only_composition(
            execution::then(source{}, [](std::same_as<long> auto) noexcept { return 42; }));
    }
}

TEST_CASE("upon_error assembles before its required receiver environment is available",
          "[upon_error][environment]") {
    using source = environment_dependent_sender<execution::set_error_t>;
    SECTION("predecessor has no signatures in empty_env") {
        using gated = esp_execution_test::environment_only_sender<source, continuation_test_env>;
        check_environment_only_composition(
            execution::upon_error(gated{source{}}, environment_handler{}));
    }
    SECTION("callable accepts only the receiver environment's error shape") {
        check_environment_only_composition(
            execution::upon_error(source{}, [](std::same_as<long> auto) noexcept { return 42; }));
    }
}

TEST_CASE("upon_stopped assembles before its required receiver environment is available",
          "[upon_stopped][environment]") {
    using source = environment_dependent_sender<execution::set_stopped_t>;
    using gated = esp_execution_test::environment_only_sender<source, continuation_test_env>;
    check_environment_only_composition(
        execution::upon_stopped(gated{source{}}, environment_handler{}));
}

TEST_CASE("nonthrowing continuations omit std::exception_ptr and stay noexcept",
          "[then][upon_error][upon_stopped][nonthrowing]") {
    using Catch::Generators::table;
    static constexpr auto run = [](execution::sender auto source) noexcept {
        // A fully nonthrowing path needs neither an exception error signature nor
        // an exception handler on its receiver.
        using value_receiver = strict_value_receiver<execution::empty_env, int>;
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(source)>,
                                    execution::completion_signatures<execution::set_value_t(int)>>);
        STATIC_REQUIRE(noexcept(execution::connect(std::move(source), value_receiver{})));
        std::tuple<int> out{0};
        int completions = 0;
        auto operation =
            execution::connect(std::move(source), value_receiver{{}, &out, &completions});
        execution::start(operation);
        return std::get<0>(out);
    };
    const auto [name, run_case] = GENERATE(table<const char*, int (*)() noexcept>({
        {"then",
         []() noexcept {
             return run(execution::just(40) |
                        execution::then([](int n) noexcept { return n + 2; }));
         }},
        {"upon_error",
         []() noexcept {
             return run(execution::just_error(7) |
                        execution::upon_error([](int n) noexcept { return n + 35; }));
         }},
        {"upon_stopped",
         []() noexcept {
             return run(execution::just_stopped() |
                        execution::upon_stopped([]() noexcept { return 42; }));
         }},
    }));
    CAPTURE(name);
    CHECK(run_case() == 42);
}

TEST_CASE("continuation adaptors satisfy algebraic functor and recovery properties",
          "[then][upon_error][upon_stopped][property]") {
    check_property("then functor composition", [](auto& p) {
        const int x = p.template arbitrary<int>();
        const int a = p.template arbitrary<int>();
        const int b = p.template arbitrary<int>();
        auto f = [a](int v) noexcept { return v + a; };
        auto g = [b](int v) noexcept { return v ^ b; };

        auto lhs =
            connect_capture<int>(execution::just(x) | execution::then(f) | execution::then(g));
        auto rhs = connect_capture<int>(execution::just(x) |
                                        execution::then([&](int v) noexcept { return g(f(v)); }));
        lhs.start();
        rhs.start();
        p.assert_that(lhs.value() == rhs.value());
    });

    check_property("upon_error maps arbitrary errors and preserves values", [](auto& p) {
        const int err = p.template arbitrary<int>();
        const int bias = p.template arbitrary<int>();
        auto recovered = connect_capture<int>(
            execution::just_error(err) |
            execution::upon_error([bias](int e) noexcept { return e ^ bias; }));
        recovered.start();
        p.assert_that(recovered.valued());
        p.assert_that(recovered.value() == (err ^ bias));

        auto passthrough = connect_capture<int>(
            execution::just(err) |
            execution::upon_error([bias](int e) noexcept { return e ^ bias; }));
        passthrough.start();
        p.assert_that(passthrough.valued());
        p.assert_that(passthrough.value() == err);
    });

    check_property("upon_stopped recovers stopped with arbitrary fallback", [](auto& p) {
        const int fallback = p.template arbitrary<int>();
        auto recovered = connect_capture<int>(
            execution::just_stopped() |
            execution::upon_stopped([fallback]() noexcept { return fallback; }));
        recovered.start();
        p.assert_that(recovered.valued());
        p.assert_that(recovered.value() == fallback);
    });
}
