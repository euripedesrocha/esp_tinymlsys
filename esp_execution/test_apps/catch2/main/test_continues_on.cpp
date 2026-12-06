// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution/continues_on.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {
namespace execution = esp::execution;
using namespace esp_execution_test;

struct non_nothrow_move {
    non_nothrow_move(const non_nothrow_move&) noexcept;
    non_nothrow_move(non_nothrow_move&&) noexcept(false);
};

struct non_nothrow_copy {
    non_nothrow_copy(const non_nothrow_copy&) noexcept(false);
    non_nothrow_copy(non_nothrow_copy&&) noexcept;
};

struct alternate_env {};
struct unavailable_env {};
struct unstorable_env {};

struct environment_storage_source {
    using sender_concept = execution::sender_tag;
    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        if constexpr ((matches_required_env<Env, unstorable_env> || ...)) {
            return execution::completion_signatures<execution::set_value_t(
                const non_nothrow_copy&)>{};
        } else {
            return execution::completion_signatures<execution::set_value_t(int)>{};
        }
    }
};

struct rvalue_scheduler {
    using scheduler_concept = execution::scheduler_tag;

    struct schedule_sender
        : decltype(execution::just()){auto get_env() const noexcept {return execution::prop{
              execution::get_completion_scheduler<execution::set_value_t>, rvalue_scheduler{}};
}
}; // namespace

auto schedule() && noexcept { return schedule_sender{execution::just()}; }
friend bool operator==(rvalue_scheduler, rvalue_scheduler) noexcept = default;
}
;

struct payload_destroying_receiver {
    using receiver_concept = execution::receiver_tag;

    detail::expect::destroy_hook* hook;
    int* out;

    void set_value(std::unique_ptr<int>&& value) && noexcept {
        auto* target = out;
        hook->run();
        // The payload must remain alive after the parent and its variant die.
        *target = *value;
    }
    void set_error(auto&&) && noexcept {
        FAIL_CHECK("Unexpected error");
        hook->run();
    }
    void set_stopped() && noexcept {
        FAIL_CHECK("Unexpected stopped");
        hook->run();
    }
};

enum class input_kind { value, const_reference };

struct reference_source {
    using sender_concept = execution::sender_tag;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int),
                                         execution::set_value_t(const int&)>;

    const int* value;
    input_kind kind;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        const int* value;
        input_kind kind;
        Receiver receiver;

        void start() & noexcept {
            if (kind == input_kind::value) {
                execution::set_value(std::move(receiver), int{*value});
            } else {
                execution::set_value(std::move(receiver), *value);
            }
        }
    };

    auto connect(execution::receiver auto receiver) const {
        return operation<decltype(receiver)>{
            .value = value, .kind = kind, .receiver = std::move(receiver)};
    }
};

struct environment_scheduler {
    using scheduler_concept = execution::scheduler_tag;

    struct schedule_sender {
        using sender_concept = execution::sender_tag;

        struct environment {
            auto query(execution::get_completion_scheduler_t<execution::set_value_t>) const noexcept
                -> environment_scheduler {
                return {};
            }
        };

        auto get_env() const noexcept -> environment { return {}; }

        template <class Self, class... Env> static consteval auto get_completion_signatures() {
            if constexpr ((matches_required_env<Env, unavailable_env> || ...)) {
                throw execution::invalid_completion_signatures_error{};
            } else if constexpr ((matches_required_env<Env, alternate_env> || ...)) {
                return execution::completion_signatures<execution::set_value_t(),
                                                        execution::set_error_t(long)>{};
            } else {
                return execution::completion_signatures<execution::set_value_t(),
                                                        execution::set_error_t(int)>{};
            }
        }

        auto connect(execution::receiver auto receiver) const {
            if constexpr (matches_required_env<execution::env_of_t<decltype(receiver)>,
                                               alternate_env>) {
                return execution::connect(execution::just_error(73L), std::move(receiver));
            } else {
                return execution::connect(execution::just_error(-1), std::move(receiver));
            }
        }
    };

    auto schedule() const noexcept { return schedule_sender{}; }
    friend bool operator==(environment_scheduler, environment_scheduler) noexcept = default;
};

struct environment_source {
    using sender_concept = execution::sender_tag;
    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        if constexpr ((matches_required_env<Env, alternate_env> || ...)) {
            return execution::completion_signatures<execution::set_value_t(int, int)>{};
        } else {
            return execution::completion_signatures<execution::set_value_t(int)>{};
        }
    }
    auto connect(execution::receiver auto receiver) const {
        if constexpr (matches_required_env<execution::env_of_t<decltype(receiver)>,
                                           alternate_env>) {
            return execution::connect(execution::just(20, 22), std::move(receiver));
        } else {
            return execution::connect(execution::just(42), std::move(receiver));
        }
    }
};

struct pair_receiver {
    using receiver_concept = execution::receiver_tag;
    int* result;
    alternate_env get_env() const noexcept { return {}; }
    void set_value(int first, int second) && noexcept { *result = first + second; }
    void set_error(int error) && noexcept { *result = -error; }
    void set_stopped() && noexcept { *result = -2; }
};

template <class Sender>
concept transferable = requires(Sender source, manual_scheduler scheduler) {
    requires execution::sender_in<decltype(execution::continues_on(std::move(source), scheduler))>;
};

template <class Source, class Scheduler>
concept can_form_transfer_sender =
    requires { typename execution::detail::continues_on::sender<Source, Scheduler>; };
} // namespace

TEST_CASE(
    "continues_on validates sender/scheduler at assembly and storage in get_completion_signatures",
    "[continues_on][constraints]") {
    using source = decltype(execution::just(42));
    using work = decltype(execution::continues_on(std::declval<source>(), manual_scheduler{}));
    using full_receiver = capture_receiver<int, int, execution::empty_env>;
    STATIC_REQUIRE(can_form_transfer_sender<source, manual_scheduler>);
    STATIC_REQUIRE_FALSE(can_form_transfer_sender<int, manual_scheduler>);
    STATIC_REQUIRE_FALSE(can_form_transfer_sender<source, int>);
    STATIC_REQUIRE_FALSE(transferable<decltype(execution::just(std::declval<non_nothrow_move>()))>);
    STATIC_REQUIRE(transferable<signature_sender<execution::set_value_t(non_nothrow_copy)>>);
    STATIC_REQUIRE_FALSE(
        transferable<signature_sender<execution::set_value_t(const non_nothrow_copy&)>>);
    STATIC_REQUIRE_FALSE(
        transferable<signature_sender<execution::set_value_t(int, const non_nothrow_copy&)>>);
    STATIC_REQUIRE_FALSE(
        transferable<signature_sender<execution::set_error_t(const non_nothrow_copy&)>>);
    STATIC_REQUIRE_FALSE(
        transferable<signature_sender<execution::set_value_t(const non_nothrow_move&)>>);
    STATIC_REQUIRE(can_connect<work, full_receiver&>);
    STATIC_REQUIRE(can_connect<const work&, full_receiver&>);
    STATIC_REQUIRE_FALSE(can_connect<work, strict_value_receiver<execution::empty_env, int>>);
    STATIC_REQUIRE_FALSE(
        can_connect<const work&, strict_value_receiver<execution::empty_env, int>>);

    // Dependent senders assemble cleanly and propagate dependency until an environment is supplied.
    using gated_source = environment_only_sender<environment_source, alternate_env>;
    using gated_transfer =
        decltype(execution::continues_on(std::declval<gated_source>(), manual_scheduler{}));
    STATIC_REQUIRE_FALSE(execution::sender_in<gated_transfer>);
    STATIC_REQUIRE(execution::dependent_sender<gated_transfer>);
    STATIC_REQUIRE(execution::sender_in<gated_transfer, alternate_env>);
}

TEST_CASE("continues_on defers each source completion until scheduling succeeds",
          "[continues_on]") {
    const auto kind =
        GENERATE(completion_kind::value, completion_kind::error, completion_kind::stopped);
    deferred_completion input;
    deferred_completion destination;
    auto op = connect_capture<void, int>(deferred_sender{.pending = &input} |
                                         execution::continues_on(manual_scheduler{&destination}));
    REQUIRE(input.starts == 0);
    REQUIRE(destination.starts == 0);
    op.start();
    REQUIRE(input.starts == 1);
    REQUIRE(destination.starts == 0);
    input.deliver(kind);
    REQUIRE(destination.starts == 1);
    REQUIRE_FALSE(op.done());
    destination.deliver(completion_kind::value);
    REQUIRE(op.valued() == (kind == completion_kind::value));
    REQUIRE(op.errored() == (kind == completion_kind::error));
    REQUIRE(op.stopped() == (kind == completion_kind::stopped));
    if (kind == completion_kind::error) {
        REQUIRE(op.error() == 42);
    }
}

TEST_CASE("continues_on identifies destination scheduler and preserves upstream forwarding attrs",
          "[continues_on][scheduler][attributes]") {
    struct custom_fwd_query : execution::forwarding_query_t {};
    struct custom_local_query {};
    struct custom_attrs {
        int tag = 77;
        constexpr auto query(custom_fwd_query) const noexcept -> int { return tag; }
        constexpr auto query(custom_local_query) const noexcept -> int { return 1; }
    };
    struct tagged_sender
        : decltype(execution::just(42)){auto get_env() const noexcept -> custom_attrs{return {77};
}
}
;

deferred_completion destination;
const manual_scheduler scheduler{&destination};
const auto work = execution::continues_on(tagged_sender{execution::just(42)}, scheduler);
const auto attributes = execution::get_env(work);

REQUIRE(execution::get_completion_scheduler<execution::set_value_t>(attributes) == scheduler);
REQUIRE(attributes.query(custom_fwd_query{}) == 77);
STATIC_REQUIRE_FALSE(has_query<decltype(attributes), custom_local_query>);
STATIC_REQUIRE_FALSE(
    std::invocable<decltype(execution::get_completion_scheduler<execution::set_error_t>),
                   const decltype(attributes)&>);
STATIC_REQUIRE_FALSE(
    std::invocable<decltype(execution::get_completion_scheduler<execution::set_stopped_t>),
                   const decltype(attributes)&>);
}

TEST_CASE("continues_on schedules its owned scheduler with the declared value category",
          "[continues_on][scheduler]") {
    auto work = execution::continues_on(execution::just(42), rvalue_scheduler{});
    SECTION("rvalue connection") { expect_value(std::move(work), 42); }
    SECTION("const lvalue connection") { expect_value(std::as_const(work), 42); }
}

TEST_CASE("continues_on delivers scheduler rejection instead of the source result",
          "[continues_on][error]") {
    const auto rejection = GENERATE(completion_kind::error, completion_kind::stopped);
    deferred_completion destination;
    auto op = connect_capture<int, int>(
        execution::continues_on(execution::just(7), manual_scheduler{&destination}));
    op.start();
    destination.deliver(rejection);
    REQUIRE_FALSE(op.valued());
    REQUIRE(op.errored() == (rejection == completion_kind::error));
    REQUIRE(op.stopped() == (rejection == completion_kind::stopped));
    if (rejection == completion_kind::error) {
        REQUIRE(op.error() == 42);
    }
}

TEST_CASE("continues_on owns move-only payloads across the handoff", "[continues_on][ownership]") {
    deferred_completion destination;
    object_counts counts{};
    {
        auto op = connect_capture<counted_object, int>(
            execution::just(counted_object{&counts, 42}) |
            execution::continues_on(manual_scheduler{&destination}));
        op.start();
        REQUIRE_FALSE(op.done());
        destination.deliver(completion_kind::value);
        REQUIRE(op.valued());
        REQUIRE(op.value() == 42);
    }
    REQUIRE(counts.balanced());
}

TEST_CASE("continues_on detaches borrowed payloads before receiver-triggered destruction",
          "[continues_on][ownership][lifecycle]") {
    SECTION("deferred scheduler") {
        deferred_completion destination;
        auto work = execution::just(std::make_unique<int>(42)) |
                    execution::continues_on(manual_scheduler{&destination});
        int observed = 0;
        detail::expect::destroy_hook hook{};
        using op_type = decltype(execution::connect(std::move(work),
                                                    payload_destroying_receiver{&hook, &observed}));
        auto* op = new op_type(
            execution::connect(std::move(work), payload_destroying_receiver{&hook, &observed}));
        hook.operation = op;
        hook.destroy = [](void* erased) noexcept { delete static_cast<op_type*>(erased); };
        execution::start(*op);
        destination.deliver(completion_kind::value);
        REQUIRE(hook.operation == nullptr);
        REQUIRE(observed == 42);
    }
    SECTION("immediate scheduler") {
        int observed = 0;
        detail::expect::destroy_hook hook{};
        detail::expect::run_and_destroy_inline(execution::just(std::make_unique<int>(42)) |
                                                   execution::continues_on(rvalue_scheduler{}),
                                               payload_destroying_receiver{&hook, &observed}, hook);
        REQUIRE(observed == 42);
    }
}

TEST_CASE("continues_on shares same-decay storage and copies referenced input before handoff",
          "[continues_on][ownership][signatures]") {
    const auto kind = GENERATE(input_kind::value, input_kind::const_reference);
    int original = 42;
    deferred_completion destination;
    auto work = reference_source{.value = &original, .kind = kind} |
                execution::continues_on(manual_scheduler{&destination});
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                execution::completion_signatures<execution::set_value_t(int),
                                                                 execution::set_error_t(int),
                                                                 execution::set_stopped_t()>>);
    auto op = connect_capture<int, int>(std::move(work));
    op.start();
    REQUIRE(destination.starts == 1);
    REQUIRE_FALSE(op.done());
    original = 99;
    destination.deliver(completion_kind::value);
    REQUIRE(op.valued());
    REQUIRE(op.value() == 42);
}

TEST_CASE("continues_on exposes stored source and scheduler terminal signatures",
          "[continues_on][signatures]") {
    using work = decltype(execution::continues_on(execution::just(42), manual_scheduler{}));
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<work>,
                                execution::completion_signatures<execution::set_value_t(int),
                                                                 execution::set_error_t(int),
                                                                 execution::set_stopped_t()>>);
    STATIC_REQUIRE_FALSE(transferable<decltype(execution::just(
                             non_nothrow_move{std::declval<non_nothrow_move>()}))>);
}

TEST_CASE("continues_on uses the receiver environment for source signatures and connection",
          "[continues_on][environment]") {
    deferred_completion destination;
    int completion = 0;
    auto work = environment_source{} | execution::continues_on(manual_scheduler{&destination});
    STATIC_REQUIRE(
        std::same_as<execution::completion_signatures_of_t<decltype(work), alternate_env>,
                     execution::completion_signatures<execution::set_value_t(int, int),
                                                      execution::set_error_t(int),
                                                      execution::set_stopped_t()>>);
    auto operation = execution::connect(work, pair_receiver{&completion});
    execution::start(operation);
    REQUIRE(completion == 0);
    destination.deliver(completion_kind::value);
    REQUIRE(completion == 42);
}

TEST_CASE("continues_on forwards receiver environment to scheduling and its terminal signatures",
          "[continues_on][environment]") {
    auto work = execution::continues_on(environment_source{}, environment_scheduler{});
    using transfer = decltype(work);
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<transfer>,
                                execution::completion_signatures<execution::set_value_t(int),
                                                                 execution::set_error_t(int)>>);
    STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<transfer, alternate_env>,
                                execution::completion_signatures<execution::set_value_t(int, int),
                                                                 execution::set_error_t(long)>>);
    STATIC_REQUIRE_FALSE(execution::sender_in<transfer, unavailable_env>);
    // Scheduling accepts this environment, but copying the referenced payload
    // into storage may throw.
    using storage_transfer =
        decltype(execution::continues_on(environment_storage_source{}, environment_scheduler{}));
    STATIC_REQUIRE_FALSE(execution::sender_in<storage_transfer, unstorable_env>);
    int completion = 0;
    auto operation = execution::connect(work, pair_receiver{.result = &completion});
    execution::start(operation);
    REQUIRE(completion == -73);
}

TEST_CASE("continues_on transfers values, errors, and stopped to target run_loop context",
          "[continues_on][property]") {
    check_property(
        "continues_on preserves outcome and runs completion in target context", [](auto& p) {
            const int payload = p.template arbitrary<int>();
            const auto kind =
                p.one_of(completion_kind::value, completion_kind::error, completion_kind::stopped);
            const auto mode = p.one_of(dispatch_mode::queued, dispatch_mode::immediate);

            int active_context = 0;
            test_run_loop target{.id = 7};
            auto sched = target.get_scheduler(active_context, mode);

            if (kind == completion_kind::value) {
                auto op = connect_capture<int>(value_sender<int>{payload} |
                                                   execution::continues_on(sched),
                                               {}, &active_context);
                op.start();
                target.drain(active_context);
                p.assert_that(op.valued());
                p.assert_that(op.value() == payload);
                p.assert_that(op.completion_context() == 7);
            } else if (kind == completion_kind::error) {
                auto op = connect_capture<void, int>(error_sender<int>{payload} |
                                                         execution::continues_on(sched),
                                                     {}, &active_context);
                op.start();
                target.drain(active_context);
                p.assert_that(op.errored());
                p.assert_that(op.error() == payload);
                p.assert_that(op.completion_context() == 7);
            } else {
                auto op = connect_capture<void>(stopped_sender{} | execution::continues_on(sched),
                                                {}, &active_context);
                op.start();
                target.drain(active_context);
                p.assert_that(op.stopped());
                p.assert_that(op.completion_context() == 7);
            }
        });
}
