// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <sdkconfig.h>

#include <cstddef>
#include <exception>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/ext/callback_sender.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/then.hpp"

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
    using completion = execution::ext::callback_completion_ref<completion_signatures>;
    source_lifetime lifetime;
    const completion* pending = nullptr;
    int* argument = nullptr;
    int submissions = 0;
    bool inline_value = false;
    bool reject = false;

    void deliver() noexcept {
        const auto* endpoint = std::exchange(pending, nullptr);
        const int value = *std::exchange(argument, nullptr);
        endpoint->set_value(value);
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
    endpoint_state* state;

    int value;

    explicit request_source(test_request request) noexcept
        : tracked_source(&request.state->lifetime), state(request.state), value(request.value) {}
    request_source(const request_source&) = delete;
    request_source(request_source&&) = delete;

    void start(const endpoint_state::completion& endpoint) noexcept {
        auto& external = *state;
        ++external.submissions;
        if (external.reject) {
            endpoint.set_error(17);
        } else if (external.inline_value) {
            endpoint.set_value(value);
        } else {
            external.argument = &value;
            external.pending = &endpoint;
        }
    }
};

struct payload_request {
    using state_type = payload_request;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int, int),
                                         execution::set_value_t(move_only_value),
                                         execution::set_value_t(copy_only_value),
                                         execution::set_value_t(int), execution::set_value_t(long)>;
    using completion = execution::ext::callback_completion_ref<completion_signatures>;

    void (*signal)(const completion&) noexcept;

    void start(const completion& callback) noexcept { signal(callback); }
};

#if CONFIG_IDF_TARGET_LINUX
struct publication_state {
    using completion_signatures = execution::completion_signatures<execution::set_value_t()>;
    using completion = execution::ext::callback_completion_ref<completion_signatures>;
    std::optional<completion> pending;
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
        auto callback = *pending;
        pending.reset();
        callback.set_value();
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

    void start(publication_state::completion callback) noexcept {
        // Snapshot the external synchronization before publishing: completion
        // destroys this source while start is still waiting to return.
        auto& state = *publication;
        state.pending.emplace(callback);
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
            deliver([](const auto& callback) noexcept { callback.set_value(10, 15); });
        CHECK(completion.value == 25);
    }
    SECTION("move-only value") {
        const auto completion =
            deliver([](const auto& callback) noexcept { callback.set_value(move_only_value{33}); });
        CHECK(completion.value == 33);
    }
    SECTION("copy-only value") {
        const auto completion = deliver([](const auto& callback) noexcept {
            const copy_only_value value{41};
            callback.set_value(value);
        });
        CHECK(completion.value == 41);
    }
    SECTION("exact long match beats conversion to int") {
        const auto completion =
            deliver([](const auto& callback) noexcept { callback.set_value(59L); });
        CHECK(completion.value == 59);
        CHECK(completion.used_long_overload);
    }
    SECTION("short promotes to int instead of converting to long") {
        const auto completion =
            deliver([](const auto& callback) noexcept { callback.set_value(short{67}); });
        CHECK(completion.value == 67);
        CHECK_FALSE(completion.used_long_overload);
    }
}

TEST_CASE("callback senders move a move-only request into connected state",
          "[callback_sender][request]") {
    struct move_only_request {
        using state_type = move_only_request;
        using completion_signatures = execution::completion_signatures<execution::set_value_t(int)>;

        std::unique_ptr<int> value;

        void start(const execution::ext::callback_completion_ref<completion_signatures>&
                       callback) noexcept {
            callback.set_value(*value);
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
        void start(const execution::ext::callback_completion_ref<completion_signatures>&) noexcept {
        }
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
