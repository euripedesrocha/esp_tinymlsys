// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <limits>
#include <memory>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution/continues_on.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution/let.hpp"
#include "esp_execution/then.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"
#include "ext/repeat_test_helpers.hpp"

namespace {

namespace execution = esp::execution;
using namespace esp_execution_test;
using namespace esp_execution_test::repeat_helpers;

struct repeat_n_test_env {};

template <class Sender>
concept can_repeat_n = requires(Sender&& sender) {
    requires execution::sender_in<decltype(execution::ext::repeat_n(std::forward<Sender>(sender),
                                                                    1))>;
};

template <class Sender>
concept can_connect_to_default = requires(Sender&& sender) {
    execution::connect(std::forward<Sender>(sender),
                       capture_receiver<void, int, execution::empty_env>{});
};

class owning_iteration_sender {
public:
    using sender_concept = execution::sender_tag;

    using completion_signatures = iteration_sender::completion_signatures;

    explicit owning_iteration_sender(std::shared_ptr<iteration_sender> source)
        : source_(std::move(source)) {}

    auto connect(execution::receiver auto&& receiver) const& {
        return source_->connect(std::forward<decltype(receiver)>(receiver));
    }

private:
    std::shared_ptr<iteration_sender> source_;
};

} // namespace

TEST_CASE("repeat_n exposes value and predecessor terminal completions", "[repeat_n][signatures]") {
    using repeated_sender =
        decltype(execution::ext::repeat_n(std::declval<numbered_iteration_sender>(), 3));
    STATIC_REQUIRE(
        std::same_as<
            execution::completion_signatures_of_t<repeated_sender>,
            execution::completion_signatures<execution::set_value_t(), execution::set_error_t(int),
                                             execution::set_stopped_t()>>);
}

TEST_CASE("repeat_n requires a reusable sender with value completions", "[repeat_n][constraints]") {
    STATIC_REQUIRE(can_repeat_n<decltype(execution::just(1))>);
    STATIC_REQUIRE_FALSE(can_repeat_n<rvalue_only_sender>);
}

TEST_CASE("repeat_n rejects receivers missing its value completion", "[repeat_n][constraints]") {
    using finite = decltype(execution::ext::repeat_n(execution::just(), 1));
    STATIC_REQUIRE_FALSE(std::invocable<decltype(execution::connect), finite,
                                        strict_error_receiver<execution::empty_env, int>>);
}

TEST_CASE("repeat_n needs only its advertised value handler", "[repeat_n][signatures]") {
    const auto count = GENERATE(0, 1, 3);
    int completions = 0;
    auto work = execution::ext::repeat_n(execution::just(), count);
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                execution::completion_signatures<execution::set_value_t()>>);
    auto operation = execution::connect(
        work, strict_value_receiver<execution::empty_env>{{}, nullptr, &completions});
    execution::start(operation);
    REQUIRE(completions == 1);
}

TEST_CASE("repeat_n assembles without predecessor signatures in empty_env",
          "[repeat_n][environment]") {
    const int count = GENERATE(0, 3);
    int starts = 0;
    auto source = iteration_sender{.iterations_started = &starts,
                                   .iterations_before_terminal = 5,
                                   .terminal = terminate_as::error};
    auto work = execution::ext::repeat_n(
        environment_only_sender<decltype(source), repeat_n_test_env>{source}, count);
    using sender = decltype(work);
    STATIC_REQUIRE_FALSE(execution::sender_in<sender>);
    STATIC_REQUIRE(execution::sender_in<sender, repeat_n_test_env>);
    STATIC_REQUIRE_FALSE(can_connect_to_default<sender>);

    SECTION("rvalue connection") { expect_void(std::move(work), repeat_n_test_env{}); }
    SECTION("const lvalue connection") { expect_void(std::as_const(work), repeat_n_test_env{}); }
    REQUIRE(starts == count);
}

TEST_CASE("repeat_n completes from cross-thread values while its receiver destroys the operation",
          "[repeat_n][thread][lifecycle]") {
    const auto timing =
        GENERATE(completion_timing::before_start_returns, completion_timing::after_start_returns);
    CAPTURE(timing);

    threaded_completion pending{.timing = timing};
    const auto completion = run_and_destroy_outcome(
        execution::ext::repeat_n(threaded_sender{.pending = pending}, 3),
        [&](auto& operation) { pending.run(operation, 2, completion_kind::value); });

    REQUIRE(pending.starts == 3);
    REQUIRE(completion.values == 1);
    REQUIRE(completion.errors == 0);
    REQUIRE(completion.stopped == 0);
}

TEST_CASE("repeat_n transfers predecessor ownership on rvalue connection",
          "[repeat_n][ownership]") {
    int starts = 0;
    child_lifetime lifetime;
    auto source =
        std::make_shared<iteration_sender>(iteration_sender{.iterations_started = &starts,
                                                            .iterations_before_terminal = 3,
                                                            .terminal = terminate_as::error,
                                                            .lifetime = &lifetime});
    const std::weak_ptr<iteration_sender> owned_source = source;
    auto work = owning_iteration_sender{std::move(source)} | execution::ext::repeat_n(3);

    {
        auto op = connect_capture<void, int>(std::move(work));
        REQUIRE(owned_source.use_count() == 1);
        REQUIRE(starts == 0);
        REQUIRE(lifetime.constructed == 0);
        op.start();

        REQUIRE(starts == 3);
        REQUIRE(op.valued());
        REQUIRE(lifetime.constructed == 3);
        REQUIRE(lifetime.destroyed == 2);
        REQUIRE(lifetime.live == 1);
        REQUIRE(lifetime.replacement_order_valid);
    }
    REQUIRE(lifetime.destroyed == 3);
    REQUIRE(lifetime.live == 0);
    REQUIRE(owned_source.expired());
}

TEST_CASE("repeat_n completes after the requested successes", "[repeat_n]") {
    const int count = GENERATE(0, 1, 5);
    CAPTURE(count);

    int starts = 0;
    auto work = numbered_iteration_sender{.iterations_started = &starts,
                                          .iterations_before_terminal = count,
                                          .terminal = terminate_as::error} |
                execution::ext::repeat_n(count);
    expect_void(work);
    REQUIRE(starts == count);
}

TEST_CASE("repeat_n owns a move-only predecessor and reconnects it without copying",
          "[repeat_n][ownership]") {
    const int count = GENERATE(0, 1, 3);
    CAPTURE(count);
    int starts = 0;
    child_lifetime lifetime;
    using predecessor = move_only_sender<iteration_sender>;
    STATIC_REQUIRE_FALSE(can_connect_to_default<predecessor&>);

    auto work =
        execution::ext::repeat_n(predecessor{iteration_sender{.iterations_started = &starts,
                                                              .iterations_before_terminal = count,
                                                              .terminal = terminate_as::error,
                                                              .lifetime = &lifetime}},
                                 count);
    STATIC_REQUIRE(can_connect_to_default<decltype(work)>);
    STATIC_REQUIRE_FALSE(can_connect_to_default<decltype(work)&>);
    {
        auto op = connect_capture<void, int>(std::move(work));
        REQUIRE(starts == 0);
        REQUIRE(lifetime.constructed == 0);
        op.start();
        REQUIRE(starts == count);
        REQUIRE(op.valued());
    }
    REQUIRE(lifetime.constructed == count);
    REQUIRE(lifetime.destroyed == count);
    REQUIRE(lifetime.live == 0);
    REQUIRE(lifetime.replacement_order_valid);
}

TEST_CASE("repeat_n discards any value arguments", "[repeat_n][values]") {
    int starts = 0;
    expect_void(multi_value_sender{.starts = &starts} | execution::ext::repeat_n(2));
    REQUIRE(starts == 2);
}

TEST_CASE("repeat_n waits for each deferred success before completing", "[repeat_n][deferred]") {
    const int count = GENERATE(1, 3);
    CAPTURE(count);
    deferred_completion pending;
    auto work =
        execution::ext::repeat_n(move_only_sender{deferred_sender{.pending = &pending}}, count);
    auto op = connect_capture<void, int>(std::move(work));
    REQUIRE(pending.starts == 0);
    op.start();
    REQUIRE(pending.starts == 1);
    REQUIRE_FALSE(op.done());

    for (int iteration = 1; iteration <= count; ++iteration) {
        CAPTURE(iteration);
        pending.deliver(completion_kind::value);
        REQUIRE(pending.starts == (iteration < count ? iteration + 1 : count));
        REQUIRE(op.valued() == (iteration == count));
        REQUIRE_FALSE(op.errored());
        REQUIRE_FALSE(op.stopped());
        REQUIRE((pending.operation != nullptr) == (iteration < count));
        REQUIRE((pending.complete != nullptr) == (iteration < count));
    }
}

TEST_CASE("repeat_n forwards a terminal completion before its count", "[repeat_n][terminal]") {
    terminate_as terminal = terminate_as::error;
    SECTION("error completion") { terminal = terminate_as::error; }
    SECTION("stopped completion") { terminal = terminate_as::stopped; }

    int starts = 0;
    auto work = execution::ext::repeat_n(numbered_iteration_sender{.iterations_started = &starts,
                                                                   .iterations_before_terminal = 1,
                                                                   .terminal = terminal},
                                         3);
    if (terminal == terminate_as::error) {
        expect_error(work, 2);
    } else {
        expect_stopped(work);
    }
    REQUIRE(starts == 2);
}

TEST_CASE("repeat_n preserves large counts until an early deferred terminal completion",
          "[repeat_n][deferred][terminal]") {
    const auto count = GENERATE(std::size_t{256}, std::numeric_limits<std::size_t>::max());
    const auto terminal = GENERATE(completion_kind::error, completion_kind::stopped);
    CAPTURE(count, terminal);
    deferred_completion pending;
    auto op = connect_capture<void, int>(
        execution::ext::repeat_n(deferred_sender{.pending = &pending}, count));

    op.start();
    REQUIRE(pending.starts == 1);
    REQUIRE_FALSE(op.done());
    pending.deliver(completion_kind::value);
    REQUIRE(pending.starts == 2);
    REQUIRE_FALSE(op.done());

    pending.deliver(terminal);
    REQUIRE(pending.starts == 2);
    REQUIRE_FALSE(op.valued());
    REQUIRE(op.errored() == (terminal == completion_kind::error));
    REQUIRE(op.stopped() == (terminal == completion_kind::stopped));
    if (terminal == completion_kind::error) {
        REQUIRE(op.error() == 42);
    }
}

TEST_CASE("repeat_n permits its operation to be destroyed by value completion",
          "[repeat_n][lifecycle]") {
    int starts = 0;
    expect_void_and_destroy(
        execution::ext::repeat_n(numbered_iteration_sender{.iterations_started = &starts,
                                                           .iterations_before_terminal = 1,
                                                           .terminal = terminate_as::error},
                                 1));
    REQUIRE(starts == 1);
}

TEST_CASE("repeat_n permits its operation to be destroyed by the final deferred value",
          "[repeat_n][deferred][lifecycle]") {
    const int count = GENERATE(1, 3);
    CAPTURE(count);
    deferred_completion pending;
    const auto completion = run_and_destroy_outcome(
        execution::ext::repeat_n(deferred_sender{.pending = &pending}, count),
        [&](auto& operation) {
            execution::start(operation);
            for (int iteration = 1; iteration <= count; ++iteration) {
                CAPTURE(iteration);
                REQUIRE(pending.starts == iteration);
                pending.deliver(completion_kind::value);
            }
        });

    REQUIRE(pending.starts == count);
    REQUIRE(completion.values == 1);
    REQUIRE(completion.errors == 0);
    REQUIRE(completion.stopped == 0);
}

TEST_CASE("nonthrowing repeat_n omits std::exception_ptr and stays noexcept",
          "[repeat][nonthrowing]") {
    int iterations = 0;
    int completions = 0;
    auto work = execution::ext::repeat_n(
        execution::just() | execution::then([&]() noexcept { ++iterations; }), 3);
    using value_receiver = strict_value_receiver<execution::empty_env>;
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                execution::completion_signatures<execution::set_value_t()>>);
    STATIC_REQUIRE(noexcept(execution::connect(std::move(work), value_receiver{})));
    auto operation = execution::connect(std::move(work), value_receiver{{}, nullptr, &completions});
    execution::start(operation);
    CHECK(iterations == 3);
    CHECK(completions == 1);
}

TEST_CASE("nonthrowing repeat_n with let_value preserves noncopyable reference environments",
          "[repeat][environment][nonthrowing]") {
    struct environment {
        environment() = default;
        environment(const environment&) = delete;
    };
    struct receiver {
        using receiver_concept = execution::receiver_tag;
        environment* env;
        int* completions;
        const environment& get_env() const noexcept { return *env; }
        void set_value() && noexcept { ++*completions; }
    };
    environment env;
    int completions = 0;
    auto source = execution::just() | execution::let_value([]() noexcept {
                      return execution::just() | execution::then([]() noexcept {});
                  });
    auto work = execution::ext::repeat_n(std::move(source), 2);
    STATIC_REQUIRE(
        std::same_as<execution::completion_signatures_of_t<decltype(work), const environment&>,
                     execution::completion_signatures<execution::set_value_t()>>);
    STATIC_REQUIRE(noexcept(execution::connect(std::move(work), receiver{})));
    auto operation = execution::connect(std::move(work), receiver{&env, &completions});
    execution::start(operation);
    CHECK(completions == 1);
}

TEST_CASE("repeat_n matches exact count and early-termination model across schedules",
          "[repeat_n][property]") {
    check_property(
        "repeat_n across arbitrary counts, terminal positions, and dispatch modes", [](auto& p) {
            const int requested = p.in_range(0, 25);
            const int successes_before_terminal = p.in_range(0, 30);
            const auto terminal = p.one_of(terminate_as::error, terminate_as::stopped);
            const auto mode = p.one_of(dispatch_mode::queued, dispatch_mode::immediate);

            int starts = 0;
            int active = 0;
            child_lifetime lifetime{};
            test_run_loop loop{.id = 3};
            {
                auto body =
                    iteration_sender{.iterations_started = &starts,
                                     .iterations_before_terminal = successes_before_terminal,
                                     .terminal = terminal,
                                     .lifetime = &lifetime} |
                    execution::continues_on(loop.get_scheduler(active, mode));
                auto op = connect_capture<void, int>(
                    execution::ext::repeat_n(std::move(body), requested));
                op.start();
                loop.drain(active);

                if (requested <= successes_before_terminal) {
                    p.assert_that(starts == requested);
                    p.assert_that(op.valued());
                } else {
                    p.assert_that(starts == successes_before_terminal + 1);
                    if (terminal == terminate_as::error) {
                        p.assert_that(op.errored());
                        p.assert_that(op.error() == successes_before_terminal + 1);
                    } else {
                        p.assert_that(op.stopped());
                    }
                }
            }
            p.assert_that(lifetime.constructed == starts);
            p.assert_that(lifetime.destroyed == starts);
            p.assert_that(lifetime.live == 0);
            p.assert_that(lifetime.replacement_order_valid);
        });
}
