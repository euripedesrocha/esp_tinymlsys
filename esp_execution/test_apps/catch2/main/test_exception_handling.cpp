// SPDX-License-Identifier: Apache-2.0
#include <exception>
#include <functional>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution/let.hpp"
#include "esp_execution/then.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"

namespace {
namespace execution = esp::execution;
using namespace esp_execution_test;

struct failure {
    int stage;
};

void check_failure_ptr(const std::exception_ptr& err, int expected_stage) {
    REQUIRE(err != nullptr);
    try {
        std::rethrow_exception(err);
    } catch (const failure& error) {
        REQUIRE(error.stage == expected_stage);
    }
}

struct any_value_exception_receiver {
    using receiver_concept = execution::receiver_tag;

    std::exception_ptr* captured;
    int* completions;

    void set_value(auto&&...) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected exception, got set_value");
    }
    void set_error(std::exception_ptr err) && noexcept {
        ++(*completions);
        *captured = std::move(err);
    }
    void set_error(auto&&) && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected exception_ptr, got typed error");
    }
    void set_stopped() && noexcept {
        ++(*completions);
        FAIL_CHECK("Expected exception, got set_stopped");
    }
};

void check_exception(execution::sender auto&& source, int stage) {
    std::exception_ptr captured{};
    int completions = 0;
    auto op = execution::connect(std::forward<decltype(source)>(source),
                                 any_value_exception_receiver{&captured, &completions});
    execution::start(op);
    REQUIRE(completions == 1);
    check_failure_ptr(captured, stage);
}

struct stage_destroying_receiver {
    using receiver_concept = execution::receiver_tag;

    detail::expect::destroy_hook* hook;
    std::exception_ptr* captured;

    void set_value(auto&&...) && noexcept {
        FAIL_CHECK("Expected exception, got set_value");
        hook->run();
    }
    void set_error(std::exception_ptr err) && noexcept {
        *captured = std::move(err);
        hook->run();
    }
    void set_error(auto&&) && noexcept {
        FAIL_CHECK("Expected exception_ptr, got typed error");
        hook->run();
    }
    void set_stopped() && noexcept {
        FAIL_CHECK("Expected exception, got set_stopped");
        hook->run();
    }
};

void check_exception_and_destroy(execution::sender auto&& source, int stage) {
    std::exception_ptr captured{};
    detail::expect::destroy_hook hook{};
    detail::expect::run_and_destroy_inline(std::forward<decltype(source)>(source),
                                           stage_destroying_receiver{&hook, &captured}, hook);
    check_failure_ptr(captured, stage);
}

struct retained_input {
    int* live;
    bool fail_copy;
    retained_input(int& count, bool fail) : live(&count), fail_copy(fail) { ++*live; }
    retained_input(const retained_input& other) : live(other.live), fail_copy(other.fail_copy) {
        if (fail_copy) {
            throw failure{1};
        }
        ++*live;
    }
    ~retained_input() { --*live; }
};

struct connection_sender {
    using sender_concept = execution::sender_tag;
    int* connections;
    int* starts;
    bool fail;
    int fail_at = 1;
    using completion_signatures = execution::completion_signatures<execution::set_value_t(int)>;
    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        Receiver receiver;
        int* starts;
        void start() & noexcept {
            ++*starts;
            execution::set_value(std::move(receiver), 42);
        }
    };
    auto connect(execution::receiver auto receiver) const {
        ++*connections;
        if (fail && *connections == fail_at) {
            throw failure{3};
        }
        return operation<decltype(receiver)>{std::move(receiver), starts};
    }
};

// Copying this sender is safe; moving its copy into an operation may fail.
struct move_failing_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures = execution::completion_signatures<execution::set_value_t()>;

    bool* fail_move;
    explicit move_failing_sender(bool& fail) noexcept : fail_move(&fail) {}
    move_failing_sender(const move_failing_sender&) noexcept = default;
    move_failing_sender(move_failing_sender&& other) : fail_move(other.fail_move) {
        if (*fail_move) {
            throw failure{7};
        }
    }

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        Receiver receiver;
        void start() & noexcept { execution::set_value(std::move(receiver)); }
    };

    auto connect(execution::receiver auto receiver) const noexcept {
        return operation<decltype(receiver)>{std::move(receiver)};
    }
};

struct throwing_storage_callable {
    bool* fail_copy;
    bool* fail_move;

    throwing_storage_callable(bool& copy, bool& move) noexcept
        : fail_copy(&copy), fail_move(&move) {}
    throwing_storage_callable(const throwing_storage_callable& other)
        : fail_copy(other.fail_copy), fail_move(other.fail_move) {
        if (*fail_copy) {
            throw failure{4};
        }
    }
    throwing_storage_callable(throwing_storage_callable&& other)
        : fail_copy(other.fail_copy), fail_move(other.fail_move) {
        if (*fail_move) {
            throw failure{5};
        }
    }
    int operator()(auto&&...) && noexcept { return 42; }
};

void check_callable_storage(auto adaptor, execution::sender auto source) {
    bool fail_copy = false, fail_move = false;
    auto work = adaptor(std::move(source), throwing_storage_callable{fail_copy, fail_move});
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                execution::completion_signatures<execution::set_value_t(int)>>);
    const bool copy = GENERATE(false, true);
    const bool fail = GENERATE(false, true);
    fail_copy = copy && fail;
    fail_move = !copy && fail;
    auto check_connection = [&](auto&& sender) {
        if (fail) {
            capture_state<int, int> state{};
            REQUIRE_THROWS_AS(
                execution::connect(std::forward<decltype(sender)>(sender),
                                   capture_receiver<int, int, execution::empty_env>{&state, {}}),
                failure);
            REQUIRE(state.completions == 0);
        } else {
            expect_value(std::forward<decltype(sender)>(sender), 42);
        }
    };
    if (copy) {
        check_connection(std::as_const(work));
    } else {
        check_connection(std::move(work));
    }
}

struct throwing_copy_receiver {
    using receiver_concept = execution::receiver_tag;

    int* values;
    bool* fail_copy;

    throwing_copy_receiver(int& v, bool& fail) noexcept : values(&v), fail_copy(&fail) {}
    throwing_copy_receiver(const throwing_copy_receiver& other)
        : values(other.values), fail_copy(other.fail_copy) {
        if (*fail_copy) {
            throw failure{6};
        }
    }
    throwing_copy_receiver(throwing_copy_receiver&&) noexcept = default;

    void set_value(auto&&...) && noexcept { ++*values; }
    void set_error(auto&&) && noexcept { FAIL_CHECK("Unexpected error"); }
    void set_stopped() && noexcept { FAIL_CHECK("Unexpected stopped"); }
};

void check_receiver_copy(execution::sender auto work) {
    int values = 0;
    bool fail = GENERATE(false, true);
    throwing_copy_receiver receiver{values, fail};
    STATIC_REQUIRE(execution::receiver<throwing_copy_receiver&>);
    STATIC_REQUIRE_FALSE(noexcept(execution::connect(std::move(work), receiver)));
    STATIC_REQUIRE(noexcept(execution::connect(std::move(work), std::move(receiver))));
    if (fail) {
        REQUIRE_THROWS_AS(execution::connect(std::move(work), receiver), failure);
        REQUIRE(values == 0);
    } else {
        auto operation = execution::connect(std::move(work), receiver);
        REQUIRE(values == 0);
        execution::start(operation);
        REQUIRE(values == 1);
    }
}

struct connection_env {};
struct noncopyable_env {
    noncopyable_env() = default;
    noncopyable_env(const noncopyable_env&) = delete;
};

template <class Env, bool Alternate = false> struct connection_receiver {
    using receiver_concept = execution::receiver_tag;

    capture_state<int, std::exception_ptr>* state;
    std::remove_cvref_t<Env>* environment;

    Env get_env() const noexcept { return *environment; }
    void set_value(int v) && noexcept {
        state->value.emplace(v);
        ++state->completions;
    }
    void set_error(std::exception_ptr err) && noexcept {
        state->error.emplace(std::move(err));
        ++state->completions;
    }
    void set_stopped() && noexcept {
        state->stopped = true;
        ++state->completions;
    }
};

template <class Env> inline constexpr bool is_reference_env_v = std::is_reference_v<Env>;
template <class Inner>
inline constexpr bool is_reference_env_v<execution::support::forwarding_env<Inner>> =
    std::is_reference_v<Inner>;

struct environment_connection_sender {
    using sender_concept = execution::sender_tag;
    bool fail;
    using completion_signatures = execution::completion_signatures<execution::set_value_t(int)>;
    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        Receiver receiver;
        void start() & noexcept { execution::set_value(std::move(receiver), 42); }
    };
    auto connect(execution::receiver auto receiver) const
        noexcept(is_reference_env_v<execution::env_of_t<decltype(receiver)>>) {
        if constexpr (!is_reference_env_v<execution::env_of_t<decltype(receiver)>>) {
            if (fail) {
                throw failure{7};
            }
        }
        return operation<decltype(receiver)>{std::move(receiver)};
    }
};

template <class Env> void check_connection_environment() {
    using first_receiver = connection_receiver<Env>;
    using second_receiver = connection_receiver<Env, true>;
    std::remove_cvref_t<Env> environment;
    capture_state<int, std::exception_ptr> state{};
    const bool fail = GENERATE(false, true);
    environment_connection_sender source{fail};
    STATIC_REQUIRE(noexcept(execution::connect(source, std::declval<first_receiver>())) ==
                   noexcept(execution::connect(source, std::declval<second_receiver>())));
    auto work = execution::just() | execution::let_value([source]() noexcept { return source; });
    using signatures = execution::completion_signatures_of_t<decltype(work), Env>;
    if constexpr (std::is_reference_v<Env>) {
        STATIC_REQUIRE(std::same_as<signatures,
                                    execution::completion_signatures<execution::set_value_t(int)>>);
    } else {
        STATIC_REQUIRE(std::same_as<signatures, execution::completion_signatures<
                                                    execution::set_value_t(int),
                                                    execution::set_error_t(std::exception_ptr)>>);
    }
    auto operation = execution::connect(std::move(work), first_receiver{&state, &environment});
    REQUIRE(state.completions == 0);
    execution::start(operation);
    if (!std::is_reference_v<Env> && fail) {
        REQUIRE(state.error.has_value());
        check_failure_ptr(*state.error, 7);
    } else {
        REQUIRE(state.value.has_value());
        REQUIRE(*state.value == 42);
        REQUIRE_FALSE(state.error.has_value());
    }
}
} // namespace

TEST_CASE("continuations own potentially throwing callables outside their internal receivers",
          "[then][upon_error][upon_stopped][exceptions]") {
    SECTION("then") { check_callable_storage(execution::then, execution::just(1)); }
    SECTION("upon_error") {
        check_callable_storage(execution::upon_error, execution::just_error(1));
    }
    SECTION("upon_stopped") {
        check_callable_storage(execution::upon_stopped, execution::just_stopped());
    }
}

TEST_CASE("initial connection may copy a nonthrowing movable receiver", "[connect][exceptions]") {
    SECTION("just") { check_receiver_copy(execution::just(42)); }
    SECTION("then") {
        check_receiver_copy(execution::just(1) | execution::then([](int) noexcept { return 42; }));
    }
    SECTION("let_value") {
        check_receiver_copy(execution::just() |
                            execution::let_value([]() noexcept { return execution::just(42); }));
    }
    SECTION("let_error") {
        check_receiver_copy(execution::just_error(7) | execution::let_error([](int&) noexcept {
                                return execution::just(42);
                            }));
    }
    SECTION("let_stopped") {
        check_receiver_copy(execution::just_stopped() |
                            execution::let_stopped([]() noexcept { return execution::just(42); }));
    }
    SECTION("repeat_n") { check_receiver_copy(execution::ext::repeat_n(execution::just(), 1)); }
}

TEST_CASE("Connecting a copied repeat sender propagates failures while moving it into storage",
          "[repeat][connect][exceptions]") {
    bool fail_move = false;
    const auto work = execution::ext::repeat_n(move_failing_sender{fail_move}, 1);
    using receiver_t = capture_receiver<void, std::exception_ptr, execution::empty_env>;
    STATIC_REQUIRE_FALSE(noexcept(execution::connect(work, std::declval<receiver_t>())));

    SECTION("the copied sender is moved successfully") { expect_void(work); }
    SECTION("moving the copied sender throws") {
        fail_move = true;
        capture_state<void, std::exception_ptr> state{};
        REQUIRE_THROWS_AS(execution::connect(work, receiver_t{&state, {}}), failure);
        CHECK(state.completions == 0);
    }
}

TEST_CASE("dependent connection guarantees use the exact receiver environment",
          "[let_value][connect][environment][exceptions]") {
    SECTION("value") { check_connection_environment<connection_env>(); }
    SECTION("reference") { check_connection_environment<connection_env&>(); }
    SECTION("const reference") { check_connection_environment<const connection_env&>(); }
    SECTION("noncopyable reference") { check_connection_environment<noncopyable_env&>(); }
}

TEST_CASE("continuations report callable exceptions through set_error",
          "[then][upon_error][upon_stopped][exceptions]") {
    SECTION("then with a value result") {
        auto work = execution::just(1) | execution::then([](int) -> int { throw failure{1}; });
        STATIC_REQUIRE(
            std::same_as<
                execution::completion_signatures_of_t<decltype(work)>,
                execution::completion_signatures<execution::set_value_t(int),
                                                 execution::set_error_t(std::exception_ptr)>>);
        check_exception(std::move(work), 1);
    }
    SECTION("then with a void result") {
        check_exception(execution::just() | execution::then([] { throw failure{2}; }), 2);
    }
    SECTION("upon_error") {
        check_exception(execution::just_error(1) |
                            execution::upon_error([](int) -> int { throw failure{3}; }),
                        3);
    }
    SECTION("upon_stopped") {
        check_exception(execution::just_stopped() |
                            execution::upon_stopped([]() -> int { throw failure{4}; }),
                        4);
    }
    SECTION("an unselected channel does not invoke the callable") {
        auto work =
            execution::just_error(7) | execution::then([](int) -> int { throw failure{5}; });
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                    execution::completion_signatures<execution::set_error_t(int)>>);
        expect_error(std::move(work), 7);
    }
    SECTION("existing exception signatures are deduplicated") {
        auto work = execution::just_error(std::exception_ptr{}) |
                    execution::upon_error([](std::exception_ptr) -> int { throw failure{6}; });
        STATIC_REQUIRE(
            std::same_as<
                execution::completion_signatures_of_t<decltype(work)>,
                execution::completion_signatures<execution::set_value_t(int),
                                                 execution::set_error_t(std::exception_ptr)>>);
        check_exception(std::move(work), 6);
    }
}

TEST_CASE("let_value catches input storage and callable failures",
          "[let_value][exceptions][lifecycle]") {
    int live = 0;
    const bool fail_copy = GENERATE(true, false);
    retained_input input{live, fail_copy};
    int calls = 0;
    auto work = execution::just(std::cref(input)) |
                execution::then([](std::reference_wrapper<const retained_input> value) noexcept
                                    -> const retained_input& { return value.get(); }) |
                execution::let_value([&](retained_input&) -> decltype(execution::just()) {
                    ++calls;
                    throw failure{2};
                });
    check_exception_and_destroy(std::move(work), fail_copy ? 1 : 2);
    REQUIRE(calls == (fail_copy ? 0 : 1));
    REQUIRE(live == 1);
}

TEST_CASE("let_value catches dependent connection failures after start",
          "[let_value][exceptions]") {
    int factories = 0, connections = 0, starts = 0;
    auto work = execution::just(1) | execution::let_value([&](int&) noexcept {
                    ++factories;
                    return connection_sender{&connections, &starts, true};
                });
    STATIC_REQUIRE(
        std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                     execution::completion_signatures<execution::set_value_t(int),
                                                      execution::set_error_t(std::exception_ptr)>>);
    auto op = connect_capture<int, std::exception_ptr>(std::move(work));
    REQUIRE(factories == 0);
    REQUIRE(connections == 0);
    op.start();
    REQUIRE(op.errored());
    check_failure_ptr(op.error(), 3);
    REQUIRE(factories == 1);
    REQUIRE(connections == 1);
    REQUIRE(starts == 0);
}

TEST_CASE("let_error and let_stopped catch callable and dependent connection failures",
          "[let_error][let_stopped][exceptions]") {
    SECTION("let_error throwing callable") {
        auto work =
            execution::just_error(1) |
            execution::let_error([](int&) -> decltype(execution::just(0)) { throw failure{2}; });
        STATIC_REQUIRE(
            std::same_as<
                execution::completion_signatures_of_t<decltype(work)>,
                execution::completion_signatures<execution::set_value_t(int),
                                                 execution::set_error_t(std::exception_ptr)>>);
        check_exception(std::move(work), 2);
    }
    SECTION("let_error throwing dependent connect") {
        int connections = 0, starts = 0;
        auto work = execution::just_error(1) | execution::let_error([&](int&) noexcept {
                        return connection_sender{&connections, &starts, true};
                    });
        check_exception(std::move(work), 3);
        REQUIRE(connections == 1);
        REQUIRE(starts == 0);
    }
    SECTION("let_stopped throwing callable") {
        auto work =
            execution::just_stopped() |
            execution::let_stopped([]() -> decltype(execution::just(0)) { throw failure{4}; });
        STATIC_REQUIRE(
            std::same_as<
                execution::completion_signatures_of_t<decltype(work)>,
                execution::completion_signatures<execution::set_value_t(int),
                                                 execution::set_error_t(std::exception_ptr)>>);
        check_exception(std::move(work), 4);
    }
    SECTION("let_stopped throwing dependent connect") {
        int connections = 0, starts = 0;
        auto work = execution::just_stopped() | execution::let_stopped([&]() noexcept {
                        return connection_sender{&connections, &starts, true};
                    });
        check_exception(std::move(work), 3);
        REQUIRE(connections == 1);
        REQUIRE(starts == 0);
    }
}

TEST_CASE("initial connection exceptions propagate to the caller", "[let_value][exceptions]") {
    int connections = 0, starts = 0;
    auto work = execution::let_value(connection_sender{&connections, &starts, true},
                                     [](int& value) noexcept { return execution::just(value); });
    capture_state<int, std::exception_ptr> state{};
    REQUIRE_THROWS_AS(
        execution::connect(
            std::move(work),
            capture_receiver<int, std::exception_ptr, execution::empty_env>{&state, {}}),
        failure);
    REQUIRE(connections == 1);
    REQUIRE(starts == 0);
    REQUIRE(state.completions == 0);
}

TEST_CASE("exception completions may destroy their operation", "[then][exceptions][lifecycle]") {
    check_exception_and_destroy(execution::just() | execution::then([] { throw failure{1}; }), 1);
}

TEST_CASE("repetition reports child connection failures",
          "[repeat][repeat_n][repeat_until][exceptions]") {
    const int fail_at = GENERATE(1, 3);
    int connections = 0, starts = 0;
    connection_sender source{&connections, &starts, true, fail_at};
    SECTION("repeat") { check_exception(execution::ext::repeat(source), 3); }
    SECTION("repeat_until") {
        check_exception(execution::ext::repeat_until(source, [](int) noexcept { return false; }),
                        3);
    }
    SECTION("repeat_n with destruction on error") {
        auto work = execution::ext::repeat_n(source, 3);
        STATIC_REQUIRE(
            std::same_as<
                execution::completion_signatures_of_t<decltype(work)>,
                execution::completion_signatures<execution::set_value_t(),
                                                 execution::set_error_t(std::exception_ptr)>>);
        check_exception_and_destroy(std::move(work), 3);
    }
    REQUIRE(connections == fail_at);
    REQUIRE(starts == fail_at - 1);
}
