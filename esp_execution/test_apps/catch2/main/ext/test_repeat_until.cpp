// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <memory>
#include <stdexcept>
#include <tuple>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution/continues_on.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"
#include "ext/repeat_test_helpers.hpp"

namespace {

namespace execution = esp::execution;
using namespace esp_execution_test;
using namespace esp_execution_test::repeat_helpers;

using default_receiver = capture_receiver<void, int, execution::empty_env>;
using repeat_env_receiver = capture_receiver<void, int, struct repeat_test_env>;

template <class Factory> struct value_factory_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(std::invoke_result_t<Factory&>)>;

    Factory factory;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        Factory factory;
        Receiver receiver;

        void start() & noexcept { execution::set_value(std::move(receiver), factory()); }
    };

    auto connect(execution::receiver auto&& receiver) const& {
        return operation<std::decay_t<decltype(receiver)>>{
            factory, std::forward<decltype(receiver)>(receiver)};
    }
};

struct repeat_test_env {};

struct environment_dependent_sender {
    template <class Receiver> class operation {
    public:
        using operation_state_concept = execution::operation_state_tag;

        explicit operation(Receiver receiver) : receiver_(std::move(receiver)) {}

        operation(const operation&) = delete;
        operation(operation&&) = delete;
        operation& operator=(const operation&) = delete;
        operation& operator=(operation&&) = delete;

        void start() & noexcept {
            if constexpr (std::same_as<execution::env_of_t<Receiver>, repeat_test_env>) {
                execution::set_value(std::move(receiver_), 1, 2);
            } else {
                execution::set_value(std::move(receiver_), 1);
            }
        }

    private:
        Receiver receiver_;
    };

    using sender_concept = execution::sender_tag;

    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        if constexpr ((std::same_as<Env, repeat_test_env> || ...)) {
            return execution::completion_signatures<execution::set_value_t(int, int)>{};
        } else {
            return execution::completion_signatures<execution::set_value_t(int)>{};
        }
    }

    auto connect(execution::receiver auto&& receiver) const& {
        using receiver_type = std::decay_t<decltype(receiver)>;
        return operation<receiver_type>{std::forward<decltype(receiver)>(receiver)};
    }
};

struct multi_value_predicate {
    bool operator()(int) noexcept { return false; }
    bool operator()(int, int) noexcept { return true; }
};

struct single_value_predicate {
    bool operator()(int) noexcept { return false; }
};

struct throwing_predicate {
    bool operator()(int) { return false; }
};

template <class Sender, class Predicate>
concept can_repeat_until = requires(Sender&& sender, Predicate&& predicate) {
    requires execution::sender_in<decltype(execution::ext::repeat_until(
        std::forward<Sender>(sender), std::forward<Predicate>(predicate)))>;
};

} // namespace

TEST_CASE("repeat_until exposes value and predecessor terminal completions",
          "[repeat_until][signatures]") {
    using repeated_sender =
        decltype(execution::ext::repeat_until(multi_value_sender{}, multi_value_predicate{}));
    STATIC_REQUIRE(
        std::same_as<
            execution::completion_signatures_of_t<repeated_sender>,
            execution::completion_signatures<execution::set_value_t(), execution::set_error_t(int),
                                             execution::set_stopped_t()>>);
}

TEST_CASE("repeat_until validates predicate shape and throwing signatures",
          "[repeat_until][constraints]") {
    STATIC_REQUIRE(can_repeat_until<multi_value_sender, multi_value_predicate>);
    STATIC_REQUIRE_FALSE(can_repeat_until<multi_value_sender, single_value_predicate>);
    STATIC_REQUIRE(can_repeat_until<decltype(execution::just(1)), throwing_predicate>);
    STATIC_REQUIRE(
        std::same_as<execution::completion_signatures_of_t<decltype(execution::ext::repeat_until(
                         execution::just(1), throwing_predicate{}))>,
                     execution::completion_signatures<execution::set_value_t(),
                                                      execution::set_error_t(std::exception_ptr)>>);
    auto non_boolean_predicate = [](int) noexcept {};
    STATIC_REQUIRE_FALSE(
        can_repeat_until<decltype(execution::just(1)), decltype(non_boolean_predicate)>);
}

TEST_CASE("repeat_until needs only its advertised value handler", "[repeat_until][signatures]") {
    int completions = 0;
    int iterations = 0;
    auto work = execution::ext::repeat_until(
        execution::just(), [&iterations]() noexcept { return ++iterations == 3; });
    using value_receiver = strict_value_receiver<execution::empty_env>;
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                execution::completion_signatures<execution::set_value_t()>>);
    STATIC_REQUIRE(noexcept(execution::connect(work, value_receiver{})));
    auto operation = execution::connect(work, value_receiver{{}, nullptr, &completions});
    execution::start(operation);
    REQUIRE(iterations == 3);
    REQUIRE(completions == 1);
}

TEST_CASE("repeat_until catches predicate exceptions into set_error(std::exception_ptr)",
          "[repeat_until][exceptions]") {
    int starts = 0;
    int calls = 0;
    auto work = numbered_iteration_sender{.iterations_started = &starts,
                                          .iterations_before_terminal = 5,
                                          .terminal = terminate_as::error} |
                execution::ext::repeat_until([&](int value) -> bool {
                    ++calls;
                    if (value == 3) {
                        throw std::runtime_error("predicate failed");
                    }
                    return false;
                });
    STATIC_REQUIRE(
        std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                     execution::completion_signatures<
                         execution::set_value_t(), execution::set_error_t(int),
                         execution::set_error_t(std::exception_ptr), execution::set_stopped_t()>>);
    expect_exception<std::runtime_error>(std::move(work));
    REQUIRE(starts == 3);
    REQUIRE(calls == 3);
}

TEST_CASE("repeat_until validates its predicate against the receiver environment",
          "[repeat_until][environment]") {
    using default_only = decltype(execution::ext::repeat_until(environment_dependent_sender{},
                                                               single_value_predicate{}));
    using environment_aware = decltype(execution::ext::repeat_until(environment_dependent_sender{},
                                                                    multi_value_predicate{}));

    STATIC_REQUIRE_FALSE(can_connect<default_only, repeat_env_receiver>);
    STATIC_REQUIRE(can_connect<environment_aware, repeat_env_receiver>);

    auto work = execution::ext::repeat_until(move_only_sender{environment_dependent_sender{}},
                                             multi_value_predicate{});
    expect_void(std::move(work), repeat_test_env{});
}

TEST_CASE("repeat_until assembles without predecessor signatures in empty_env",
          "[repeat_until][environment]") {
    int starts = 0;
    auto source = numbered_iteration_sender{.iterations_started = &starts,
                                            .iterations_before_terminal = 5,
                                            .terminal = terminate_as::error};
    auto work = execution::ext::repeat_until(
        environment_only_sender<decltype(source), repeat_test_env>{source},
        [](int value) noexcept { return value == 3; });
    using sender = decltype(work);
    STATIC_REQUIRE_FALSE(execution::sender_in<sender>);
    STATIC_REQUIRE(execution::sender_in<sender, repeat_test_env>);
    STATIC_REQUIRE_FALSE(can_connect<sender, default_receiver>);

    SECTION("rvalue connection") { expect_void(std::move(work), repeat_test_env{}); }
    SECTION("const lvalue connection") { expect_void(std::as_const(work), repeat_test_env{}); }
    REQUIRE(starts == 3);
}

TEST_CASE("repeat_until completes when its predicate becomes true", "[repeat_until]") {
    const int successes = GENERATE(1, 4);
    CAPTURE(successes);

    int starts = 0;
    int predicate_calls = 0;
    auto work = numbered_iteration_sender{.iterations_started = &starts,
                                          .iterations_before_terminal = successes,
                                          .terminal = terminate_as::error} |
                execution::ext::repeat_until([&](int value) noexcept {
                    predicate_calls += 1;
                    return value == successes;
                });
    expect_void(work);
    REQUIRE(starts == successes);
    REQUIRE(predicate_calls == successes);
}

TEST_CASE("repeat_until reconnects a move-only predecessor until its predicate succeeds",
          "[repeat_until][ownership]") {
    int starts = 0;
    int predicate_calls = 0;
    auto work = move_only_sender{numbered_iteration_sender{.iterations_started = &starts,
                                                           .iterations_before_terminal = 3,
                                                           .terminal = terminate_as::error}} |
                execution::ext::repeat_until([&predicate_calls](int iteration) noexcept {
                    predicate_calls += 1;
                    return iteration == 3;
                });
    STATIC_REQUIRE_FALSE(std::copy_constructible<decltype(work)>);
    STATIC_REQUIRE(can_connect<decltype(work), default_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<decltype(work)&, default_receiver>);
    auto op = connect_capture<void, int>(std::move(work));
    REQUIRE(starts == 0);
    op.start();
    REQUIRE(starts == 3);
    REQUIRE(predicate_calls == 3);
    REQUIRE(op.valued());
}

TEST_CASE("repeat_until forwards terminal completions", "[repeat_until][terminal]") {
    const auto terminal = GENERATE(terminate_as::error, terminate_as::stopped);
    const int successes = GENERATE(0, 2);
    CAPTURE(terminal, successes);

    int starts = 0;
    int predicate_calls = 0;
    auto work = numbered_iteration_sender{.iterations_started = &starts,
                                          .iterations_before_terminal = successes,
                                          .terminal = terminal} |
                execution::ext::repeat_until([&predicate_calls](int) noexcept {
                    predicate_calls += 1;
                    return false;
                });
    if (terminal == terminate_as::error) {
        expect_error(work, successes + 1);
    } else {
        expect_stopped(work);
    }

    REQUIRE(starts == successes + 1);
    REQUIRE(predicate_calls == successes);
}

TEST_CASE("repeat_until invokes the predicate for alternating value shapes",
          "[repeat_until][values]") {
    int starts = 0;
    int single_calls = 0;
    int pair_calls = 0;
    bool arguments_valid = true;
    auto work = multi_value_sender{.starts = &starts} |
                execution::ext::repeat_until([&](auto... values) noexcept {
                    if constexpr (sizeof...(values) == 1) {
                        single_calls += 1;
                        arguments_valid &= std::tuple{values...} == std::tuple{1};
                    } else {
                        pair_calls += 1;
                        arguments_valid &= std::tuple{values...} == std::tuple{1, 2};
                    }
                    return single_calls + pair_calls == 4;
                });
    expect_void(work);

    REQUIRE(starts == 4);
    REQUIRE(single_calls == 2);
    REQUIRE(pair_calls == 2);
    REQUIRE(arguments_valid);
}

TEST_CASE("repeat_until gives each connection independent predicate state",
          "[repeat_until][ownership]") {
    int starts = 0;
    const auto work = iteration_sender{.iterations_started = &starts,
                                       .iterations_before_terminal = 6,
                                       .terminal = terminate_as::error} |
                      execution::ext::repeat_until(
                          [remaining = 3]() mutable noexcept { return --remaining == 0; });
    auto first_op = connect_capture<void, int>(work);
    REQUIRE(starts == 0);
    first_op.start();
    REQUIRE(starts == 3);
    REQUIRE(first_op.valued());

    auto second_op = connect_capture<void, int>(work);
    REQUIRE(starts == 3);
    second_op.start();
    REQUIRE(starts == 6);
    REQUIRE(second_op.valued());
    REQUIRE(first_op.valued());
}

TEST_CASE("repeat_until forwards move-only values to an rvalue predicate argument",
          "[repeat_until][values]") {
    int starts = 0;
    int predicate_calls = 0;
    std::unique_ptr<int> received;
    auto work =
        value_factory_sender{[&starts]() noexcept { return std::make_unique<int>(++starts); }} |
        execution::ext::repeat_until([&](std::unique_ptr<int>&& value) noexcept {
            predicate_calls += 1;
            received = std::move(value);
            return *received == 3;
        });
    expect_void(work);

    REQUIRE(starts == 3);
    REQUIRE(predicate_calls == 3);
    REQUIRE(received != nullptr);
    REQUIRE(*received == 3);
}

TEST_CASE("repeat_until preserves reference identity and predicate mutations",
          "[repeat_until][values]") {
    int source_value = 0;
    int predicate_calls = 0;
    bool same_object = true;
    auto work = value_factory_sender{[&source_value]() noexcept -> int& { return source_value; }} |
                execution::ext::repeat_until([&](int& value) noexcept {
                    predicate_calls += 1;
                    same_object &= std::addressof(value) == std::addressof(source_value);
                    value += 1;
                    return predicate_calls == 3;
                });
    expect_void(work);

    REQUIRE(predicate_calls == 3);
    REQUIRE(same_object);
    REQUIRE(source_value == 3);
}

TEST_CASE("repeat_until owns a move-only predicate through an rvalue adaptor",
          "[repeat_until][ownership]") {
    auto predicate = [remaining = std::make_unique<int>(3)]() mutable noexcept {
        return --*remaining == 0;
    };
    STATIC_REQUIRE(can_repeat_until<iteration_sender, decltype(predicate)>);
    STATIC_REQUIRE_FALSE(can_repeat_until<iteration_sender, decltype(predicate)&>);
    auto adaptor = execution::ext::repeat_until(std::move(predicate));
    STATIC_REQUIRE(std::invocable<decltype(adaptor), iteration_sender>);
    STATIC_REQUIRE_FALSE(std::invocable<decltype(adaptor)&, iteration_sender>);

    int starts = 0;
    auto work = iteration_sender{.iterations_started = &starts,
                                 .iterations_before_terminal = 3,
                                 .terminal = terminate_as::error} |
                std::move(adaptor);
    STATIC_REQUIRE_FALSE(std::copy_constructible<decltype(work)>);
    STATIC_REQUIRE(can_connect<decltype(work), default_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<decltype(work)&, default_receiver>);
    auto op = connect_capture<void, int>(std::move(work));
    REQUIRE(starts == 0);
    op.start();
    REQUIRE(starts == 3);
    REQUIRE(op.valued());
}

TEST_CASE("repeat_until waits for deferred values before invoking its predicate",
          "[repeat_until][deferred]") {
    const int successes = GENERATE(1, 3);
    CAPTURE(successes);
    deferred_completion pending;
    int predicate_calls = 0;
    auto work = execution::ext::repeat_until(deferred_sender{.pending = &pending}, [&]() noexcept {
        return ++predicate_calls == successes;
    });
    auto op = connect_capture<void, int>(work);
    REQUIRE(pending.starts == 0);
    op.start();
    REQUIRE(pending.starts == 1);
    REQUIRE(predicate_calls == 0);
    REQUIRE_FALSE(op.done());

    for (int iteration = 1; iteration <= successes; ++iteration) {
        CAPTURE(iteration);
        pending.deliver(completion_kind::value);
        REQUIRE(predicate_calls == iteration);
        REQUIRE(pending.starts == (iteration < successes ? iteration + 1 : successes));
        REQUIRE(op.valued() == (iteration == successes));
        REQUIRE_FALSE(op.errored());
        REQUIRE_FALSE(op.stopped());
        REQUIRE((pending.operation != nullptr) == (iteration < successes));
        REQUIRE((pending.complete != nullptr) == (iteration < successes));
    }
}

TEST_CASE("repeat_until permits its operation to be destroyed by the final deferred value",
          "[repeat_until][deferred][lifecycle]") {
    const int successes = GENERATE(1, 3);
    CAPTURE(successes);
    deferred_completion pending;
    int predicate_calls = 0;
    const auto completion = run_and_destroy_outcome(
        execution::ext::repeat_until(deferred_sender{.pending = &pending},
                                     [&]() noexcept { return ++predicate_calls == successes; }),
        [&](auto& operation) {
            execution::start(operation);
            REQUIRE(predicate_calls == 0);
            for (int iteration = 1; iteration <= successes; ++iteration) {
                CAPTURE(iteration);
                REQUIRE(pending.starts == iteration);
                pending.deliver(completion_kind::value);
                REQUIRE(predicate_calls == iteration);
            }
        });

    REQUIRE(predicate_calls == successes);
    REQUIRE(pending.starts == successes);
    REQUIRE(completion.values == 1);
    REQUIRE(completion.errors == 0);
    REQUIRE(completion.stopped == 0);
}

TEST_CASE("repeat_until matches predicate-stop and early-terminal model across schedules",
          "[repeat_until][property]") {
    check_property(
        "repeat_until across arbitrary stop points, terminal positions, and dispatch modes",
        [](auto& p) {
            const int stop_at = p.in_range(1, 25);
            const int successes_before_terminal = p.in_range(0, 30);
            const auto terminal = p.one_of(terminate_as::error, terminate_as::stopped);
            const auto mode = p.one_of(dispatch_mode::queued, dispatch_mode::immediate);

            int starts = 0;
            int predicate_calls = 0;
            int active = 0;
            child_lifetime lifetime{};
            test_run_loop loop{.id = 4};
            {
                auto body = numbered_iteration_sender{.iterations_started = &starts,
                                                      .iterations_before_terminal =
                                                          successes_before_terminal,
                                                      .terminal = terminal,
                                                      .lifetime = &lifetime} |
                            execution::continues_on(loop.get_scheduler(active, mode));
                auto op = connect_capture<void, int>(
                    execution::ext::repeat_until(std::move(body), [&](int iter) noexcept {
                        ++predicate_calls;
                        return iter == stop_at;
                    }));
                op.start();
                loop.drain(active);

                if (stop_at <= successes_before_terminal) {
                    p.assert_that(starts == stop_at);
                    p.assert_that(predicate_calls == stop_at);
                    p.assert_that(op.valued());
                } else {
                    p.assert_that(starts == successes_before_terminal + 1);
                    p.assert_that(predicate_calls == successes_before_terminal);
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
