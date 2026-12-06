// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <sdkconfig.h>

#include <atomic>
#include <cstddef>
#include <exception>
#include <expected>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/ext/callback_sender.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/then.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"

#if CONFIG_IDF_TARGET_LINUX
#include <chrono>
#include <semaphore>
#include <thread>
#endif

namespace {
namespace execution = esp::execution;

struct move_only_value {
    int value;
    explicit move_only_value(int value) noexcept : value(value) {}
    move_only_value(const move_only_value&) = delete;
    move_only_value(move_only_value&&) = default;
};

struct copy_only_value {
    int value;
    explicit copy_only_value(int value) noexcept : value(value) {}
    copy_only_value(const copy_only_value&) noexcept = default;
    copy_only_value(copy_only_value&&) = delete;
};

struct result {
    int values = 0;
    int value = 0;
    int errors = 0;
    int error = 0;
    int stopped = 0;
    bool used_long_overload = false;
};

struct receiver {
    using receiver_concept = execution::receiver_tag;
    result* state;

    void set_value() && noexcept { ++state->values; }
    void set_value(int value) && noexcept {
        ++state->values;
        state->value = value;
    }
    void set_value(long value) && noexcept {
        ++state->values;
        state->value = static_cast<int>(value);
        state->used_long_overload = true;
    }
    void set_value(int first, int second) && noexcept {
        ++state->values;
        state->value = first + second;
    }
    void set_value(move_only_value value) && noexcept {
        ++state->values;
        state->value = value.value;
    }
    void set_value(const copy_only_value& value) && noexcept {
        ++state->values;
        state->value = value.value;
    }
    void set_error(int error) && noexcept {
        ++state->errors;
        state->error = error;
    }
    void set_error(std::exception_ptr) && noexcept {
        ++state->errors;
        state->error = -2;
    }
    void set_stopped() && noexcept { ++state->stopped; }
};

struct source_lifetime {
    int constructions = 0;
    int destructions = 0;
};

struct tracked_source {
    source_lifetime* lifetime;
    explicit tracked_source(source_lifetime* lifetime = nullptr) noexcept : lifetime(lifetime) {
        if (lifetime != nullptr) {
            ++lifetime->constructions;
        }
    }
    ~tracked_source() {
        if (lifetime != nullptr) {
            ++lifetime->destructions;
        }
    }
};

struct destruction_state {
    result completion;
    void* operation = nullptr;
    void (*destroy)(void*) noexcept = nullptr;
};

struct destroying_receiver {
    using receiver_concept = execution::receiver_tag;
    destruction_state* state;

    void set_value(auto&&...) && noexcept {
        ++state->completion.values;
        destroy();
    }
    void set_error(auto) && noexcept {
        ++state->completion.errors;
        destroy();
    }

private:
    void destroy() noexcept {
        auto* operation = std::exchange(state->operation, nullptr);
        state->destroy(operation);
    }
};

// Inline storage makes self-destruction coverage independent of allocation.
void complete_and_destroy_inline(execution::sender auto sender, auto run, bool error = false) {
    destruction_state state;
    using operation = decltype(execution::connect(std::move(sender), destroying_receiver{&state}));
    alignas(operation) std::byte storage[sizeof(operation)];
    auto* op = ::new (static_cast<void*>(storage))
        operation(execution::connect(std::move(sender), destroying_receiver{&state}));
    state.operation = op;
    state.destroy = [](void* erased) noexcept { std::destroy_at(static_cast<operation*>(erased)); };
    run(*op);
    const bool destroyed_by_completion = state.operation == nullptr;
    if (!destroyed_by_completion) {
        state.destroy(std::exchange(state.operation, nullptr));
    }
    REQUIRE(destroyed_by_completion);
    REQUIRE(state.completion.values == (error ? 0 : 1));
    REQUIRE(state.completion.errors == (error ? 1 : 0));
}

struct endpoint_state {
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int), execution::set_error_t(int)>;
    using outcome_type = std::expected<int, int>;
    using completion = execution::ext::callback_node<outcome_type>;
    source_lifetime lifetime;
    completion* pending = nullptr;
    int* argument = nullptr;
    int submissions = 0;
    bool inline_value = false;
    bool reject = false;

    void deliver() noexcept {
        auto* endpoint = std::exchange(pending, nullptr);
        const int value = *std::exchange(argument, nullptr);
        endpoint->finish(value);
    }
};

struct request_source;

struct test_request {
    using state_type = request_source;
    endpoint_state* state;
    int value;
};

// Constructed directly at its final address; it need not support copying or moving.
struct request_source : tracked_source {
    using completion_signatures = endpoint_state::completion_signatures;
    using outcome_type = endpoint_state::outcome_type;
    endpoint_state* state;

    int value;

    explicit request_source(test_request request) noexcept
        : tracked_source(&request.state->lifetime), state(request.state), value(request.value) {}
    request_source(const request_source&) = delete;
    request_source(request_source&&) = delete;

    void start(endpoint_state::completion& endpoint) noexcept {
        auto& external = *state;
        ++external.submissions;
        if (external.reject) {
            endpoint.finish(std::unexpected(17));
        } else if (external.inline_value) {
            endpoint.finish(value);
        } else {
            external.argument = &value;
            external.pending = &endpoint;
        }
    }

    static void deliver(auto&& rcvr, outcome_type&& outcome) noexcept {
        if (outcome.has_value()) {
            execution::set_value(std::move(rcvr), *outcome);
        } else {
            execution::set_error(std::move(rcvr), outcome.error());
        }
    }
};

struct payload_request {
    using state_type = payload_request;
    using completion_signatures = execution::completion_signatures<
        execution::set_value_t(int, int), execution::set_value_t(move_only_value),
        execution::set_value_t(int), execution::set_value_t(long), execution::set_stopped_t()>;
    using outcome_type =
        std::variant<std::pair<int, int>, move_only_value, int, long, execution::set_stopped_t>;
    using completion = execution::ext::callback_node<outcome_type>;

    void (*signal)(completion&) noexcept;

    void start(completion& callback) noexcept { signal(callback); }

    static void deliver(auto&& rcvr, outcome_type&& outcome) noexcept {
        std::visit(
            [&]<class Value>(Value&& value) noexcept {
                using bare = std::remove_cvref_t<Value>;
                if constexpr (std::same_as<bare, std::pair<int, int>>) {
                    execution::set_value(std::move(rcvr), value.first, value.second);
                } else if constexpr (std::same_as<bare, execution::set_stopped_t>) {
                    execution::set_stopped(std::move(rcvr));
                } else {
                    execution::set_value(std::move(rcvr), std::forward<Value>(value));
                }
            },
            std::move(outcome));
    }
};

struct copy_only_request {
    using state_type = copy_only_request;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(copy_only_value)>;
    using outcome_type = copy_only_value;

    copy_only_value value;

    void start(execution::ext::callback_node<copy_only_value>& callback) noexcept {
        callback.finish(value);
    }
};

#if CONFIG_IDF_TARGET_LINUX
struct publication_state {
    using completion_signatures = execution::completion_signatures<execution::set_value_t()>;
    using completion = execution::ext::callback_node<>;
    completion* pending = nullptr;
    std::binary_semaphore ready{0};
    std::binary_semaphore delivered{0};
    bool received_endpoint = false;
    bool completed_before_start_returned = false;
    static constexpr auto timeout = std::chrono::seconds{5};

    void deliver() noexcept {
        received_endpoint = ready.try_acquire_for(timeout);
        if (!received_endpoint) {
            return;
        }
        auto* callback = std::exchange(pending, nullptr);
        callback->finish();
        delivered.release();
    }
};

struct published_source;

struct publication_request {
    using state_type = published_source;
    publication_state* publication;
    source_lifetime* lifetime;
};

struct published_source : tracked_source {
    using completion_signatures = publication_state::completion_signatures;
    publication_state* publication;

    explicit published_source(publication_request request) noexcept
        : tracked_source(request.lifetime), publication(request.publication) {}

    void start(publication_state::completion& callback) noexcept {
        // Snapshot the external synchronization before publishing: completion
        // destroys this source while start is still waiting to return.
        auto& state = *publication;
        state.pending = &callback;
        state.ready.release();
        state.completed_before_start_returned = state.delivered.try_acquire_for(state.timeout);
    }
};
#endif
} // namespace

TEST_CASE("typed callback delivery forwards the selected completion signature",
          "[callback_sender][typed]") {
    const auto deliver = [](auto signal) {
        result completion;
        auto operation = execution::connect(execution::ext::from_callback(payload_request{signal}),
                                            receiver{&completion});
        execution::start(operation);
        REQUIRE(completion.values == 1);
        REQUIRE(completion.errors == 0);
        return completion;
    };

    SECTION("two arguments") {
        const auto completion =
            deliver([](auto& callback) noexcept { callback.finish(std::pair{10, 15}); });
        CHECK(completion.value == 25);
    }
    SECTION("move-only value") {
        const auto completion =
            deliver([](auto& callback) noexcept { callback.finish(move_only_value{33}); });
        CHECK(completion.value == 33);
    }
    SECTION("copy-only value") {
        result completion;
        const copy_only_value value{41};
        auto operation = execution::connect(execution::ext::from_callback(copy_only_request{value}),
                                            receiver{&completion});
        execution::start(operation);
        REQUIRE(completion.values == 1);
        CHECK(completion.value == 41);
    }
    SECTION("exact long match beats conversion to int") {
        const auto completion = deliver([](auto& callback) noexcept { callback.finish(59L); });
        CHECK(completion.value == 59);
        CHECK(completion.used_long_overload);
    }
    SECTION("int overload does not use long") {
        const auto completion = deliver([](auto& callback) noexcept { callback.finish(67); });
        CHECK(completion.value == 67);
        CHECK_FALSE(completion.used_long_overload);
    }
    SECTION("stopped completion") {
        result completion;
        auto operation = execution::connect(
            execution::ext::from_callback(payload_request{
                [](auto& callback) noexcept { callback.finish(execution::set_stopped_t{}); }}),
            receiver{&completion});
        execution::start(operation);
        REQUIRE(completion.stopped == 1);
        REQUIRE(completion.values == 0);
        REQUIRE(completion.errors == 0);
    }
}

TEST_CASE("callback senders move a move-only request into connected state",
          "[callback_sender][request]") {
    struct move_only_request {
        using state_type = move_only_request;
        using completion_signatures = execution::completion_signatures<execution::set_value_t(int)>;
        using outcome_type = int;

        std::unique_ptr<int> value;

        void start(execution::ext::callback_node<int>& callback) noexcept {
            callback.finish(*value);
        }
    };

    result completion;
    auto sender = execution::ext::from_callback(move_only_request{std::make_unique<int>(42)});
    auto operation = execution::connect(std::move(sender), receiver{&completion});
    REQUIRE(completion.values == 0);
    execution::start(operation);
    REQUIRE(completion.values == 1);
    REQUIRE(completion.value == 42);
}

TEST_CASE("callback senders construct inactive sources in connected operation storage",
          "[callback_sender][typed][endpoint]") {
    endpoint_state state;
    result completion;
    {
        auto sender = execution::ext::from_callback(test_request{&state, 42});
        auto moved = std::move(sender);
        REQUIRE(state.lifetime.constructions == 0);
        auto operation = execution::connect(std::move(moved), receiver{&completion});
        REQUIRE(state.lifetime.constructions == 1);
        REQUIRE(state.submissions == 0);
        REQUIRE(state.pending == nullptr);
        execution::start(operation);
        REQUIRE(state.submissions == 1);
        REQUIRE(state.pending != nullptr);
        REQUIRE(completion.values == 0);
        state.deliver();
        REQUIRE(state.pending == nullptr);
        REQUIRE(completion.values == 1);
        REQUIRE(completion.value == 42);
        REQUIRE(state.lifetime.destructions == 0);
    }
    REQUIRE(state.lifetime.destructions == 1);
}

TEST_CASE("callback completion can destroy its immovable source and endpoint",
          "[callback_sender][typed][lifetime]") {
    endpoint_state state;
    SECTION("inline value") { state.inline_value = true; }
    SECTION("inline error") { state.reject = true; }
    SECTION("deferred delivery") {}
    complete_and_destroy_inline(
        execution::ext::from_callback(test_request{&state, 42}),
        [&state](auto& operation) {
            execution::start(operation);
            if (state.pending != nullptr) {
                state.deliver();
            }
        },
        state.reject);
    REQUIRE(state.lifetime.constructions == 1);
    REQUIRE(state.lifetime.destructions == 1);
}

TEST_CASE("callback senders reconnect with independent inactive sources",
          "[callback_sender][typed][repeat]") {
    endpoint_state state;
    state.inline_value = true;
    int observed = 0;
    result completion;
    auto iteration = execution::ext::from_callback(test_request{&state, 42}) |
                     execution::then([&observed](int value) noexcept { observed += value; });
    {
        auto operation = execution::connect(std::move(iteration) | execution::ext::repeat_n(4),
                                            receiver{&completion});
        execution::start(operation);
    }
    REQUIRE(state.submissions == 4);
    REQUIRE(state.lifetime.constructions == 4);
    REQUIRE(state.lifetime.destructions == 4);
    REQUIRE(observed == 168);
    REQUIRE(completion.values == 1);
    REQUIRE(completion.errors == 0);
}

TEST_CASE("callback backend constructor exceptions propagate from connect",
          "[callback_sender][typed][exception]") {
    struct factory_error {};
    result completion;
    struct failing_source;
    struct failing_request {
        using state_type = failing_source;
    };
    struct failing_source {
        using completion_signatures = execution::completion_signatures<execution::set_value_t()>;
        explicit failing_source(failing_request) { throw factory_error{}; }
        void start(execution::ext::callback_node<>&) noexcept {}
    };
    auto sender = execution::ext::from_callback(failing_request{});
    REQUIRE_THROWS_AS(execution::connect(std::move(sender), receiver{&completion}), factory_error);
    REQUIRE(completion.values == 0);
    REQUIRE(completion.errors == 0);
}

#if CONFIG_IDF_TARGET_LINUX
TEST_CASE("callback backend and endpoint can die before start returns",
          "[callback_sender][typed][lifetime][concurrency]") {
    publication_state publication;
    source_lifetime lifetime;
    complete_and_destroy_inline(
        execution::ext::from_callback(publication_request{&publication, &lifetime}),
        [&](auto& operation) {
            std::jthread worker([&] { publication.deliver(); });
            execution::start(operation);
            worker.join();
            CHECK(publication.received_endpoint);
            CHECK(publication.completed_before_start_returned);
        });
    REQUIRE(lifetime.constructions == 1);
    REQUIRE(lifetime.destructions == 1);
}
#endif

namespace {
using namespace esp_execution_test;

class test_spinlock {
    std::atomic_flag locked_ = ATOMIC_FLAG_INIT;

public:
    void lock() noexcept {
        while (locked_.test_and_set(std::memory_order_acquire)) {
        }
    }
    void unlock() noexcept { locked_.clear(std::memory_order_release); }
};

using rv_error = std::variant<execution::ext::callback_error, int>;
enum class rv_step {
    idle_notify,
    short_value,
    short_error,
    expected_error,
    early_value,
    early_error,
    park_value,
    park_error,
};

} // namespace

TEST_CASE("callback_node is a single function pointer", "[callback_sender][node]") {
    STATIC_REQUIRE(sizeof(execution::ext::callback_node<>) == sizeof(void (*)()));
    STATIC_REQUIRE(sizeof(execution::ext::callback_node<int>) == sizeof(void (*)()));
}

TEST_CASE("callback_event and callback_rendezvous enforce payload and noexcept constraints",
          "[callback_sender][rendezvous][constraints]") {
    using execution::ext::callback_event;
    using execution::ext::callback_idle_policy;
    using execution::ext::callback_rendezvous;

    struct non_assignable_payload {
        const int value;
        explicit non_assignable_payload(int value) noexcept : value(value) {}
        non_assignable_payload(non_assignable_payload&&) noexcept = default;
        non_assignable_payload& operator=(non_assignable_payload&&) = delete;
    };

    STATIC_REQUIRE(callback_event<void>);
    STATIC_REQUIRE(callback_event<int>);
    STATIC_REQUIRE(callback_event<non_assignable_payload>);
    STATIC_REQUIRE_FALSE(callback_event<int&>);
    STATIC_REQUIRE_FALSE(callback_event<const int>);
    STATIC_REQUIRE_FALSE(callback_event<int[2]>);

    SECTION("latch and take_pending work with non-move-assignable Event and Error") {
        callback_rendezvous<test_spinlock, non_assignable_payload, callback_idle_policy::latch,
                            non_assignable_payload>
            rendezvous;
        rendezvous.notify(non_assignable_payload{29});

        int delivered_value = 0;
        int delivered_error = 0;
        struct payload_receiver {
            using receiver_concept = execution::receiver_tag;
            int* value_out;
            int* error_out;

            void set_value(non_assignable_payload payload) && noexcept {
                *value_out = payload.value;
            }
            void set_error(non_assignable_payload error) && noexcept { *error_out = error.value; }
            void set_error(execution::ext::callback_error) && noexcept { *error_out = -1; }
        };

        auto value_op = execution::connect(rendezvous.async_wait(),
                                           payload_receiver{&delivered_value, &delivered_error});
        execution::start(value_op);
        REQUIRE(delivered_value == 29);
        REQUIRE(delivered_error == 0);

        rendezvous.notify_error(non_assignable_payload{73});
        auto error_op = execution::connect(rendezvous.async_wait(),
                                           payload_receiver{&delivered_value, &delivered_error});
        execution::start(error_op);
        REQUIRE(delivered_error == 73);
    }

    SECTION("async_wait propagates conditional noexcept from activator move construction") {
        struct throwing_move_activator {
            throwing_move_activator() = default;
            throwing_move_activator(throwing_move_activator&&) noexcept(false) {}
            void operator()() const noexcept {}
        };
        struct nothrow_move_activator {
            void operator()() const noexcept {}
        };

        callback_rendezvous<test_spinlock, void, callback_idle_policy::ignore> rendezvous;
        STATIC_REQUIRE(noexcept(rendezvous.async_wait(nothrow_move_activator{})));
        STATIC_REQUIRE_FALSE(noexcept(rendezvous.async_wait(throwing_move_activator{})));
    }
}

TEST_CASE("callback_rendezvous activation, deferral, overlap, and repetition invariants",
          "[callback_sender][rendezvous]") {
    using execution::ext::callback_error;
    using execution::ext::callback_idle_policy;
    using execution::ext::callback_rendezvous;

    SECTION("activate runs only on start and supports infallible void activation") {
        callback_rendezvous<test_spinlock, void, callback_idle_policy::ignore> rendezvous;
        int activations = 0;
        auto sender = rendezvous.async_wait([&]() noexcept { ++activations; });
        REQUIRE(activations == 0);
        auto run = connect_capture<void, rv_error>(std::move(sender));
        REQUIRE(activations == 0);
        run.start();
        REQUIRE(activations == 1);
        REQUIRE_FALSE(run.done());
        rendezvous.notify();
        REQUIRE(run.valued());
        REQUIRE(run.completions() == 1);
    }

    SECTION("early callback and error during activate are deferred until activate returns") {
        callback_rendezvous<test_spinlock, int, callback_idle_policy::ignore, int> rendezvous;

        bool value_completed = false;
        bool deferred_value = false;
        auto first = connect_capture<int, rv_error>(
            rendezvous.async_wait([&]() noexcept -> std::expected<void, int> {
                rendezvous.notify(77);
                deferred_value = !value_completed;
                return {};
            }) |
            execution::then([&](int v) noexcept {
                value_completed = true;
                return v;
            }));
        first.start();
        REQUIRE(deferred_value);
        REQUIRE(first.value() == 77);
        REQUIRE(first.completions() == 1);

        capture_state<int, rv_error> second_state{};
        bool deferred_error = false;
        auto second = execution::connect(
            rendezvous.async_wait([&]() noexcept {
                rendezvous.notify_error(-17);
                deferred_error = (second_state.completions == 0);
            }),
            capture_receiver<int, rv_error, execution::empty_env>{&second_state, {}});
        execution::start(second);
        REQUIRE(deferred_error);
        REQUIRE(second_state.error == rv_error{-17});
        REQUIRE(second_state.completions == 1);
    }

    SECTION("overlapping start during activation fails with busy without disturbing active wait") {
        callback_rendezvous<test_spinlock, int, callback_idle_policy::ignore> rendezvous;
        auto second = connect_capture<int, rv_error>(rendezvous.async_wait());
        auto first = connect_capture<int, rv_error>(
            rendezvous.async_wait([&]() noexcept { second.start(); }));
        first.start();
        REQUIRE(second.completions() == 1);
        REQUIRE(second.error() == rv_error{callback_error::busy});
        REQUIRE_FALSE(first.done());
        rendezvous.notify(12);
        REQUIRE(first.completions() == 1);
        REQUIRE(first.value() == 12);
    }

    SECTION("copyable lazy activation repeats cleanly with ext::repeat_n") {
        callback_rendezvous<test_spinlock, int, callback_idle_policy::ignore> rendezvous;
        int next = 1;
        int sum = 0;
        auto step = rendezvous.async_wait([&]() noexcept { rendezvous.notify(next++); }) |
                    execution::then([&](int value) noexcept { sum += value; });
        expect_void(std::move(step) | execution::ext::repeat_n(4));
        REQUIRE(sum == 10);
    }
}

TEST_CASE(
    "callback_rendezvous stays reusable across arbitrary activation and notification sequences",
    "[callback_sender][rendezvous][property]") {
    using execution::ext::callback_activation;
    using execution::ext::callback_idle_policy;
    using execution::ext::callback_rendezvous;

    check_property(
        "callback_rendezvous<ignore> handles arbitrary activation/error/notify sequences",
        [](auto& p) {
            callback_rendezvous<test_spinlock, int, callback_idle_policy::ignore, int> rendezvous;
            using activation = callback_activation<int, int>;

            const auto steps = p.in_range(std::size_t{1}, std::size_t{16});
            for (std::size_t i = 0; i < steps; ++i) {
                const auto kind =
                    p.one_of(rv_step::idle_notify, rv_step::short_value, rv_step::short_error,
                             rv_step::expected_error, rv_step::early_value, rv_step::early_error,
                             rv_step::park_value, rv_step::park_error);
                const int val = p.in_range(-200, 200);

                switch (kind) {
                case rv_step::idle_notify:
                    rendezvous.notify(val);
                    rendezvous.notify_error(val);
                    break;
                case rv_step::short_value: {
                    auto run = connect_capture<int, rv_error>(rendezvous.async_wait(
                        [val]() noexcept { return activation::completed(val); }));
                    run.start();
                    p.assert_that(run.completions() == 1 && run.valued() && run.value() == val);
                    break;
                }
                case rv_step::short_error: {
                    auto run = connect_capture<int, rv_error>(rendezvous.async_wait(
                        [val]() noexcept { return activation::failed(val); }));
                    run.start();
                    p.assert_that(run.completions() == 1 && run.errored() &&
                                  run.error() == rv_error{val});
                    break;
                }
                case rv_step::expected_error: {
                    auto run = connect_capture<int, rv_error>(
                        rendezvous.async_wait([val]() noexcept -> std::expected<void, int> {
                            return std::unexpected(val);
                        }));
                    run.start();
                    p.assert_that(run.completions() == 1 && run.errored() &&
                                  run.error() == rv_error{val});
                    break;
                }
                case rv_step::early_value: {
                    auto run = connect_capture<int, rv_error>(rendezvous.async_wait([&]() noexcept {
                        rendezvous.notify(val);
                        return activation::pending();
                    }));
                    run.start();
                    p.assert_that(run.completions() == 1 && run.valued() && run.value() == val);
                    break;
                }
                case rv_step::early_error: {
                    auto run = connect_capture<int, rv_error>(rendezvous.async_wait([&]() noexcept {
                        rendezvous.notify_error(val);
                        return activation::pending();
                    }));
                    run.start();
                    p.assert_that(run.completions() == 1 && run.errored() &&
                                  run.error() == rv_error{val});
                    break;
                }
                case rv_step::park_value: {
                    auto run = connect_capture<int, rv_error>(
                        rendezvous.async_wait([]() noexcept { return activation::pending(); }));
                    run.start();
                    p.assert_that(!run.done());
                    rendezvous.notify(val);
                    p.assert_that(run.completions() == 1 && run.valued() && run.value() == val);
                    break;
                }
                case rv_step::park_error: {
                    auto run = connect_capture<int, rv_error>(
                        rendezvous.async_wait([]() noexcept { return activation::pending(); }));
                    run.start();
                    p.assert_that(!run.done());
                    rendezvous.notify_error(val);
                    p.assert_that(run.completions() == 1 && run.errored() &&
                                  run.error() == rv_error{val});
                    break;
                }
                }
            }
        });
}

TEST_CASE("ext::from_callback preserves zero-overhead operation-state sizing",
          "[callback_sender]") {
    struct empty_request {
        using state_type = empty_request;
        using completion_signatures = execution::completion_signatures<execution::set_value_t()>;
        void start(execution::ext::callback_node<>& node) noexcept { node.finish(); }
    };
    struct empty_void_receiver {
        using receiver_concept = execution::receiver_tag;
        auto get_env() const noexcept -> execution::empty_env { return {}; }
        void set_value() && noexcept {}
    };
    using op_t = decltype(execution::connect(execution::ext::from_callback(empty_request{}),
                                             empty_void_receiver{}));
    STATIC_REQUIRE(sizeof(op_t) == sizeof(execution::ext::callback_node<>));
    STATIC_REQUIRE(sizeof(op_t) == sizeof(void (*)()));
}
