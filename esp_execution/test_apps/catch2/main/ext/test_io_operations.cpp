// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/io/operations.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

enum class native_error { failed, timeout };

struct move_only_error {
    int code;
    explicit move_only_error(int code) noexcept : code(code) {}
    move_only_error(move_only_error&&) noexcept = default;
    move_only_error(const move_only_error&) = delete;
};

struct typed_output {
    int values = 0, errors = 0, code = 0;
};
struct typed_receiver {
    using receiver_concept = ex::receiver_tag;
    typed_output* out;
    void set_value() && noexcept { ++out->values; }
    void set_error(native_error error) && noexcept {
        ++out->errors;
        CHECK(error == native_error::failed);
    }
    void set_error(move_only_error error) && noexcept {
        ++out->errors;
        out->code = error.code;
    }
    void set_error(int error) && noexcept {
        ++out->errors;
        out->code = error;
    }
    void set_error(std::error_code) && noexcept { FAIL_CHECK("Unexpected facade error"); }
    void set_error(std::exception_ptr) && noexcept { FAIL_CHECK("Unexpected exception"); }
    void set_stopped() && noexcept { FAIL_CHECK("Unexpected stop"); }
};

struct choice_endpoint {
    enum class outcome { success, native_condition, move_only_condition, upstream_error };
    outcome completion;
    unsigned calls = 0;
    struct source {
        using sender_concept = ex::sender_tag;
        choice_endpoint* endpoint;
        using completion_signatures =
            ex::completion_signatures<ex::set_value_t(std::optional<native_error>, std::size_t),
                                      ex::set_value_t(std::optional<move_only_error>, std::size_t),
                                      ex::set_error_t(int)>;
        template <class Receiver> struct operation {
            using operation_state_concept = ex::operation_state_tag;
            choice_endpoint* endpoint;
            Receiver receiver;
            void start() & noexcept {
                ++endpoint->calls;
                switch (endpoint->completion) {
                case outcome::success:
                    ex::set_value(std::move(receiver), std::optional<native_error>{},
                                  std::size_t{1});
                    break;
                case outcome::native_condition:
                    ex::set_value(std::move(receiver), std::optional{native_error::failed},
                                  std::size_t{1});
                    break;
                case outcome::move_only_condition:
                    ex::set_value(std::move(receiver),
                                  std::optional<move_only_error>{std::in_place, 17},
                                  std::size_t{1});
                    break;
                case outcome::upstream_error:
                    ex::set_error(std::move(receiver), 42);
                }
            }
        };
        auto connect(ex::receiver auto receiver) const noexcept {
            return operation<decltype(receiver)>{endpoint, std::move(receiver)};
        }
    };
    auto async_read_some(std::span<std::byte>) noexcept { return source{this}; }
};

template <class Error> struct borrowed_error_endpoint {
    Error error;
    bool fail = false, deferred = false;
    unsigned calls = 0;
    void* pending = nullptr;
    void (*complete_pending)(void*) noexcept = nullptr;

    void drain(std::size_t limit) {
        REQUIRE(pending != nullptr);
        for (std::size_t n = 0; pending != nullptr; ++n) {
            REQUIRE(n < limit);
            complete_pending(std::exchange(pending, nullptr));
        }
    }

    struct source {
        using sender_concept = ex::sender_tag;
        borrowed_error_endpoint* endpoint;
        std::size_t size;
        using completion_signatures =
            ex::completion_signatures<ex::set_value_t(std::optional<Error>, std::size_t),
                                      ex::set_error_t(const Error&)>;
        template <class Receiver> struct operation {
            using operation_state_concept = ex::operation_state_tag;
            borrowed_error_endpoint* endpoint;
            std::size_t size;
            Receiver receiver;
            void complete() noexcept {
                if (endpoint->fail) {
                    ex::set_error(std::move(receiver), std::as_const(endpoint->error));
                } else {
                    ex::set_value(std::move(receiver), std::optional<Error>{},
                                  std::min(size, std::size_t{1}));
                }
            }
            void start() & noexcept {
                ++endpoint->calls;
                if (endpoint->deferred) {
                    CHECK(endpoint->pending == nullptr);
                    endpoint->pending = this;
                    endpoint->complete_pending = [](void* pending) noexcept {
                        static_cast<operation*>(pending)->complete();
                    };
                } else {
                    complete();
                }
            }
        };
        auto connect(ex::receiver auto receiver) const noexcept {
            return operation<decltype(receiver)>{endpoint, size, std::move(receiver)};
        }
    };
    auto async_read_some(std::span<std::byte> buffer) noexcept {
        return source{this, buffer.size()};
    }
    auto async_write_some(std::span<const std::byte> buffer) noexcept {
        return source{this, buffer.size()};
    }
};

struct copied_error {
    int code;
    bool throws;
    copied_error(int code, bool throws) noexcept : code(code), throws(throws) {}
    copied_error(const copied_error& other) : code(other.code), throws(other.throws) {
        if (throws) {
            throw 47;
        }
    }
    copied_error(copied_error&&) noexcept = default;
};

struct independent_state {
    std::array<std::byte, 8> input{}, output{};
    std::array<char, 32> trace{};
    std::size_t read_position = 0, write_position = 0, trace_size = 0, chunk = 2;
    bool write_error = false, read_error = false, stop_write = false, stop_read = false,
         deferred = false;
    std::size_t error_count = 0;
    void* pending = nullptr;
    void (*complete_pending)(void*) noexcept = nullptr;

    void step() {
        REQUIRE(pending != nullptr);
        complete_pending(std::exchange(pending, nullptr));
    }
};

struct independent_endpoint {
    independent_state& state;
    auto transfer(bool write, std::span<const std::byte> command,
                  std::span<std::byte> response) noexcept
        -> std::pair<std::optional<std::error_code>, std::size_t> {
        state.trace[state.trace_size++] = write ? 'w' : 'r';
        const bool failed = write ? state.write_error : state.read_error;
        const auto count = std::min(failed ? state.error_count : state.chunk,
                                    write ? command.size() : response.size());
        if (write) {
            std::copy_n(command.begin(), count, state.output.begin() + state.write_position);
            state.write_position += count;
        } else {
            std::copy_n(state.input.begin() + state.read_position, count, response.begin());
            state.read_position += count;
        }
        return {failed ? std::optional{std::make_error_code(std::errc::io_error)} : std::nullopt,
                count};
    }
    struct source {
        using sender_concept = ex::sender_tag;
        independent_endpoint* endpoint;
        bool write;
        std::span<const std::byte> command;
        std::span<std::byte> response;
        using completion_signatures =
            ex::completion_signatures<ex::set_value_t(std::optional<std::error_code>, std::size_t),
                                      ex::set_stopped_t()>;
        auto get_env() const noexcept { return ex::empty_env{}; }
        template <class Receiver> struct operation {
            using operation_state_concept = ex::operation_state_tag;
            independent_endpoint* endpoint;
            bool write;
            std::span<const std::byte> command;
            std::span<std::byte> response;
            Receiver receiver;
            void complete() noexcept {
                auto& state = endpoint->state;
                if (write ? state.stop_write : state.stop_read) {
                    ex::set_stopped(std::move(receiver));
                    return;
                }
                auto [error, count] = endpoint->transfer(write, command, response);
                ex::set_value(std::move(receiver), error, count);
            }
            void start() & noexcept {
                auto& state = endpoint->state;
                if (state.deferred) {
                    CHECK(!state.pending);
                    state.pending = this;
                    state.complete_pending = [](void* pending) noexcept {
                        static_cast<operation*>(pending)->complete();
                    };
                } else {
                    complete();
                }
            }
        };
        auto connect(ex::receiver auto receiver) const {
            return operation<decltype(receiver)>{endpoint, write, command, response,
                                                 std::move(receiver)};
        }
    };
    auto async_read_some(std::span<std::byte> buffer) { return source{this, false, {}, buffer}; }
    auto async_write_some(std::span<const std::byte> buffer) {
        return source{this, true, buffer, {}};
    }
};

struct async_input {
    independent_endpoint& endpoint;
    auto async_read_some(std::span<std::byte> buffer) { return endpoint.async_read_some(buffer); }
};
struct async_output {
    independent_endpoint& endpoint;
    auto async_write_some(std::span<const std::byte> buffer) {
        return endpoint.async_write_some(buffer);
    }
};

struct sequence_output {
    unsigned values = 0, errors = 0, stopped = 0;
    std::error_code error;
};
struct sequence_receiver {
    using receiver_concept = ex::receiver_tag;
    sequence_output* output;
    void set_value() && noexcept { ++output->values; }
    void set_error(std::error_code error) && noexcept {
        ++output->errors;
        output->error = error;
    }
    void set_error(std::exception_ptr) && noexcept {
        FAIL_CHECK("Unexpected completion in I/O test");
    }
    void set_stopped() && noexcept { ++output->stopped; }
};

struct query_state {
    unsigned factories = 0, connections = 0, submissions = 0;
    bool factory_throws = false, connect_throws = false, deferred = false, stopped = false;
    std::optional<native_error> error{};
    std::span<const std::byte> command{};
    std::span<std::byte> response{};
    void* pending = nullptr;
    void (*complete_pending)(void*) noexcept = nullptr;

    void step() {
        REQUIRE(pending != nullptr);
        complete_pending(std::exchange(pending, nullptr));
    }
};

struct query_only_endpoint {
    query_state& state;
    struct source {
        using sender_concept = ex::sender_tag;
        query_state* state;
        using completion_signatures =
            ex::completion_signatures<ex::set_value_t(), ex::set_error_t(native_error),
                                      ex::set_stopped_t()>;
        template <class Receiver> struct operation {
            using operation_state_concept = ex::operation_state_tag;
            query_state* state;
            Receiver receiver;
            void complete() noexcept {
                if (state->stopped) {
                    ex::set_stopped(std::move(receiver));
                    return;
                }
                if (state->error) {
                    ex::set_error(std::move(receiver), *state->error);
                    return;
                }
                std::fill(state->response.begin(), state->response.end(), std::byte{7});
                ex::set_value(std::move(receiver));
            }
            void start() & noexcept {
                ++state->submissions;
                if (state->deferred) {
                    CHECK(state->pending == nullptr);
                    state->pending = this;
                    state->complete_pending = [](void* pending) noexcept {
                        static_cast<operation*>(pending)->complete();
                    };
                } else {
                    complete();
                }
            }
        };
        auto connect(ex::receiver auto receiver) const {
            ++state->connections;
            if (state->connect_throws) {
                throw 43;
            }
            return operation<decltype(receiver)>{state, std::move(receiver)};
        }
    };
    auto async_query(std::span<const std::byte> command, std::span<std::byte> response) {
        ++state.factories;
        if (state.factory_throws) {
            throw 42;
        }
        state.command = command;
        state.response = response;
        return source{&state};
    }
};

struct native_query_endpoint : query_only_endpoint {
    auto async_read_some(std::span<std::byte> buffer) noexcept {
        FAIL_CHECK("Native query must take precedence over separate reads");
        return ex::just(std::optional<native_error>{}, buffer.size());
    }
    auto async_write_some(std::span<const std::byte> buffer) noexcept {
        FAIL_CHECK("Native query must take precedence over separate writes");
        return ex::just(std::optional<native_error>{}, buffer.size());
    }
};

struct query_result {
    unsigned values = 0, errors = 0, stopped = 0;
    std::optional<native_error> error;
    int exception = 0;
};
struct query_receiver {
    using receiver_concept = ex::receiver_tag;
    query_result* result;
    void set_value() && noexcept { ++result->values; }
    void set_error(native_error error) && noexcept {
        ++result->errors;
        result->error = error;
    }
    void set_error(std::exception_ptr error) && noexcept {
        ++result->errors;
        try {
            std::rethrow_exception(error);
        } catch (int value) {
            result->exception = value;
        } catch (...) {
            FAIL_CHECK("Unexpected exception in native query test");
        }
    }
    void set_stopped() && noexcept { ++result->stopped; }
};

struct throwing_dtor_error {
    throwing_dtor_error() noexcept = default;
    throwing_dtor_error(const throwing_dtor_error&) noexcept = default;
    throwing_dtor_error(throwing_dtor_error&&) noexcept = default;
    ~throwing_dtor_error() noexcept(false) {}
};

struct const_endpoint {
    auto async_read_some(std::span<std::byte> buffer) const noexcept {
        return ex::just(std::optional<native_error>{}, buffer.size());
    }
    auto async_write_some(std::span<const std::byte> buffer) const noexcept {
        return ex::just(std::optional<native_error>{}, buffer.size());
    }
};

TEST_CASE("Native queries are lazy and take precedence over separate transfers",
          "[io][operations]") {
    query_state state{.deferred = GENERATE(false, true)};
    const std::array command{std::byte{1}, std::byte{2}};
    std::array<std::byte, 3> response{};
    query_result output;

    auto run_and_verify = [&](ex::sender auto sender) {
        CHECK((state.factories == 0 && state.connections == 0 && state.submissions == 0));
        auto op = ex::connect(std::move(sender), query_receiver{&output});
        CHECK((state.factories == 0 && state.connections == 0 && state.submissions == 0));
        ex::start(op);
        CHECK((state.factories == 1 && state.connections == 1 && state.submissions == 1));
        if (state.deferred) {
            CHECK((output.values == 0 && output.errors == 0 && output.stopped == 0));
            state.step();
        }
        CHECK((output.values == 1 && output.errors == 0 && output.stopped == 0));
        CHECK((state.command.data() == command.data() && state.command.size() == command.size()));
        CHECK(
            (state.response.data() == response.data() && state.response.size() == response.size()));
        CHECK(std::all_of(response.begin(), response.end(),
                          [](auto b) { return b == std::byte{7}; }));
    };

    SECTION("query-only endpoint direct") {
        query_only_endpoint endpoint{state};
        run_and_verify(ex::ext::io::async_query(endpoint, command, response));
    }
    SECTION("native endpoint direct") {
        native_query_endpoint endpoint{{state}};
        run_and_verify(ex::ext::io::async_query(endpoint, command, response));
    }
    SECTION("native endpoint with explicit sender") {
        native_query_endpoint endpoint{{state}};
        run_and_verify(
            ex::ext::io::async_query(ex::just(std::span{command}, std::span{response}), endpoint));
    }
    SECTION("native endpoint piped") {
        native_query_endpoint endpoint{{state}};
        run_and_verify(ex::just(std::span{command}, std::span{response}) |
                       ex::ext::io::async_query(endpoint));
    }
}

TEST_CASE("Native query errors and stopped completions do not trigger fallback",
          "[io][operations]") {
    query_state state;
    state.error = native_error::timeout;
    native_query_endpoint endpoint{{state}};
    std::array<std::byte, 3> buffer{};
    query_result output;

    auto start_query = [&](ex::sender auto sender) {
        auto op = ex::connect(std::move(sender), query_receiver{&output});
        ex::start(op);
        if (state.deferred && state.pending != nullptr) {
            CHECK((output.values == 0 && output.errors == 0 && output.stopped == 0));
            state.step();
        }
    };

    SECTION("factory throws") {
        state.factory_throws = true;
        start_query(ex::ext::io::async_query(endpoint, buffer, buffer));
        CHECK((output.values == 0 && output.errors == 1 && output.stopped == 0));
        CHECK((output.exception == 42 && !output.error));
        CHECK((state.factories == 1 && state.submissions == 0));
    }
    SECTION("connect throws") {
        state.connect_throws = true;
        start_query(ex::ext::io::async_query(endpoint, buffer, buffer));
        CHECK((output.values == 0 && output.errors == 1 && output.stopped == 0));
        CHECK((output.exception == 43 && !output.error));
        CHECK((state.factories == 1 && state.submissions == 0));
    }
    SECTION("typed error immediate or deferred") {
        state.deferred = GENERATE(false, true);
        start_query(ex::ext::io::async_query(endpoint, buffer, buffer));
        CHECK((output.values == 0 && output.errors == 1 && output.stopped == 0));
        CHECK((output.exception == 0 && output.error == native_error::timeout));
        CHECK((state.factories == 1 && state.submissions == 1));
    }
    SECTION("stopped immediate or deferred") {
        state.stopped = true;
        state.deferred = GENERATE(false, true);
        start_query(ex::ext::io::async_query(endpoint, buffer, buffer));
        CHECK((output.values == 0 && output.errors == 0 && output.stopped == 1));
        CHECK((output.exception == 0 && !output.error));
        CHECK((state.factories == 1 && state.submissions == 1));
    }
    SECTION("predecessor stopped skips native query") {
        start_query(ex::just_stopped() | ex::ext::io::async_query(endpoint));
        CHECK((output.values == 0 && output.errors == 0 && output.stopped == 1));
        CHECK((state.factories == 0 && state.submissions == 0));
    }
}

TEST_CASE("Composed queries preserve transfer order and terminal results", "[io][operations]") {
    independent_state state;
    independent_endpoint endpoint{state};
    const std::array command{std::byte{1}, std::byte{2}, std::byte{3}};
    std::array<std::byte, 5> response{};
    state.input.fill(std::byte{7});
    sequence_output output;

    auto run = [&](ex::sender auto sender) {
        auto op = ex::connect(std::move(sender), sequence_receiver{&output});
        ex::start(op);
        if (state.deferred) {
            REQUIRE(state.pending != nullptr);
            CHECK((state.read_position == 0 && output.values == 0));
            for (unsigned n = 0; state.pending != nullptr; ++n) {
                REQUIRE(n < 5);
                REQUIRE(state.write_position <= command.size());
                REQUIRE(state.read_position <= response.size());
                state.step();
            }
        }
    };

    SECTION("writes full command before reading response (immediate or deferred)") {
        state.deferred = GENERATE(false, true);
        run(ex::ext::io::async_query(endpoint, command, response));
        CHECK((output.values == 1 && output.errors == 0 && output.stopped == 0));
        CHECK((state.write_position == 3 && state.read_position == 5));
        CHECK((state.trace_size == 5 && state.trace[0] == 'w' && state.trace[1] == 'w' &&
               state.trace[2] == 'r'));
        CHECK(std::equal(command.begin(), command.end(), state.output.begin()));
        CHECK(std::all_of(response.begin(), response.end(),
                          [](auto b) { return b == std::byte{7}; }));
    }
    SECTION("first write error aborts before read") {
        state.write_error = true;
        run(ex::ext::io::async_query(endpoint, command, response));
        CHECK((output.values == 0 && output.errors == 1 && output.stopped == 0));
        CHECK((state.write_position == 0 && state.read_position == 0 && state.trace_size == 1));
    }
    SECTION("read phase error stops after command") {
        state.read_error = true;
        run(ex::ext::io::async_query(endpoint, command, response));
        CHECK((output.values == 0 && output.errors == 1 && output.stopped == 0));
        CHECK((state.write_position == 3 && state.read_position == 0 && state.trace_size == 3));
    }
    SECTION("first write stopped aborts cleanly") {
        state.stop_write = true;
        run(ex::ext::io::async_query(endpoint, command, response));
        CHECK((output.values == 0 && output.errors == 0 && output.stopped == 1));
        CHECK((state.write_position == 0 && state.read_position == 0 && state.trace_size == 0));
    }
    SECTION("chained query and write preserve w-r-w order") {
        const auto first = std::span{command}.first(1);
        const auto next = std::span{command}.subspan(1, 1);
        run(ex::ext::io::async_query(endpoint, first, std::span{response}.first(1)) |
            ex::let_value([&endpoint, next] { return ex::ext::io::async_write(endpoint, next); }));
        CHECK((output.values == 1 && output.errors == 0 && output.stopped == 0));
        CHECK((state.trace_size == 3 && state.trace[0] == 'w' && state.trace[1] == 'r' &&
               state.trace[2] == 'w'));
    }
    SECTION("empty buffers complete without submitting") {
        run(ex::ext::io::async_query(endpoint, {}, {}));
        CHECK((output.values == 1 && output.errors == 0 && output.stopped == 0));
        CHECK((state.trace_size == 0 && state.read_position == 0 && state.write_position == 0));
    }
}

TEST_CASE("Exact transfers support directional endpoints, boundaries, and deferred children",
          "[io][operations]") {
    independent_state state;
    independent_endpoint endpoint{state};
    const std::array command{std::byte{1}, std::byte{2}, std::byte{3}};
    std::array<std::byte, 5> response{};
    state.input.fill(std::byte{7});
    sequence_output output;

    SECTION("read-only and write-only directional endpoints") {
        async_input input{endpoint};
        auto r_op = ex::connect(
            ex::ext::io::async_read(input, response) | ex::let_value([&input, &response] {
                return ex::ext::io::async_read(input, std::span{response}.first(1));
            }),
            sequence_receiver{&output});
        ex::start(r_op);
        CHECK((output.values == 1 && state.read_position == 6 && state.write_position == 0));

        async_output writable{endpoint};
        auto w_op =
            ex::connect(ex::ext::io::async_write(writable, command), sequence_receiver{&output});
        ex::start(w_op);
        CHECK((output.values == 2 && state.write_position == 3 && state.read_position == 6));
    }
    SECTION("deferred second primitive terminal error or stop") {
        state.deferred = true;
        const bool stop_second = GENERATE(false, true);
        auto op =
            ex::connect(ex::ext::io::async_read(endpoint, response), sequence_receiver{&output});
        ex::start(op);
        state.step();
        CHECK((output.values == 0 && output.errors == 0 && output.stopped == 0));
        if (stop_second) {
            state.stop_read = true;
        } else {
            state.read_error = true;
        }
        state.step();
        CHECK((output.values == 0 && state.read_position == 2 && state.pending == nullptr));
        CHECK(output.stopped == (stop_second ? 1U : 0U));
        CHECK(output.errors == (stop_second ? 0U : 1U));
    }
    SECTION("deferred multi-chunk write completes on final chunk") {
        state.deferred = true;
        auto op =
            ex::connect(ex::ext::io::async_write(endpoint, command), sequence_receiver{&output});
        ex::start(op);
        state.step();
        CHECK((output.values == 0 && output.errors == 0 && output.stopped == 0));
        state.step();
        CHECK((output.values == 1 && state.write_position == 3 && state.pending == nullptr));
    }
    SECTION("immediate stopped read, piped buffer sender, and empty read") {
        state.stop_read = true;
        auto stop_op =
            ex::connect(ex::ext::io::async_read(endpoint, response), sequence_receiver{&output});
        ex::start(stop_op);
        CHECK((output.stopped == 1 && state.read_position == 0 && state.trace_size == 0));

        state.stop_read = false;
        auto pipe_op =
            ex::connect(ex::just(std::span{response}) | ex::ext::io::async_read(endpoint),
                        sequence_receiver{&output});
        ex::start(pipe_op);
        CHECK((output.values == 1 && state.read_position == response.size()));

        state.read_position = 0;
        state.trace_size = 0;
        auto empty_op =
            ex::connect(ex::ext::io::async_read(endpoint, {}), sequence_receiver{&output});
        ex::start(empty_op);
        CHECK((output.values == 2 && state.read_position == 0 && state.trace_size == 0));
    }
}

TEST_CASE("Exact I/O rejects invalid acknowledged counts", "[io][operations]") {
    struct endpoint {
        std::size_t count = 0;
        unsigned calls = 0;
        auto report() noexcept {
            auto error =
                calls++ ? std::optional{std::make_error_code(std::errc::io_error)} : std::nullopt;
            return ex::just(error, count);
        }
        auto async_read_some(std::span<std::byte>) noexcept { return report(); }
        auto async_write_some(std::span<const std::byte>) noexcept { return report(); }
    } object{.count = GENERATE(std::size_t{0}, std::size_t{4})};

    std::array<std::byte, 3> buffer{};
    sequence_output output;
    auto check = [&](ex::sender auto sender) {
        auto op = ex::connect(std::move(sender), sequence_receiver{&output});
        ex::start(op);
        CHECK((output.values == 0 && output.errors == 1 && output.stopped == 0));
        CHECK(output.error == std::errc::io_error);
        CHECK(object.calls == 1);
    };

    SECTION("read") { check(ex::ext::io::async_read(object, buffer)); }
    SECTION("write") { check(ex::ext::io::async_write(object, buffer)); }
}

TEST_CASE("Exact I/O derives typed results from primitive completion signatures",
          "[io][operations]") {
    using outcome = choice_endpoint::outcome;
    choice_endpoint endpoint{outcome::success};
    std::array<std::byte, 2> buffer{};
    typed_output output;
    STATIC_REQUIRE(ex::ext::io::readable<choice_endpoint>);
    using exact_read = decltype(ex::ext::io::async_read(endpoint, buffer));
    STATIC_REQUIRE(std::same_as<
                   ex::completion_signatures_of_t<exact_read>,
                   ex::completion_signatures<ex::set_error_t(native_error),
                                             ex::set_error_t(move_only_error), ex::set_error_t(int),
                                             ex::set_value_t(), ex::set_error_t(std::error_code)>>);

    const auto mode = GENERATE(outcome::success, outcome::native_condition,
                               outcome::move_only_condition, outcome::upstream_error);
    endpoint.completion = mode;
    auto op = ex::connect(ex::ext::io::async_read(endpoint, buffer), typed_receiver{&output});
    ex::start(op);
    if (mode == outcome::success) {
        CHECK((output.values == 1 && output.errors == 0 && endpoint.calls == 2));
    } else {
        CHECK((output.values == 0 && output.errors == 1 && endpoint.calls == 1));
        if (mode == outcome::move_only_condition) {
            CHECK(output.code == 17);
        } else if (mode == outcome::upstream_error) {
            CHECK(output.code == 42);
        }
    }
}

TEST_CASE("Exact transfers own reference-valued errors and handle copy exceptions",
          "[io][operations][exceptions]") {
    using unownable_endpoint = borrowed_error_endpoint<move_only_error>;
    using unownable_read = decltype(ex::ext::io::async_read(std::declval<unownable_endpoint&>(),
                                                            std::span<std::byte>{}));
    STATIC_REQUIRE_FALSE(ex::sender_in<unownable_read>);

    SECTION("borrowed error_code owned independently across read/write and sync/deferred") {
        const auto condition = std::make_error_code(std::errc::connection_reset);
        borrowed_error_endpoint<std::error_code> endpoint{
            .error = condition, .fail = GENERATE(false, true), .deferred = GENERATE(false, true)};
        std::array<std::byte, 3> buffer{};
        sequence_output output;

        auto verify = [&](ex::sender auto sender) {
            STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<decltype(sender)>,
                                        ex::completion_signatures<ex::set_error_t(std::error_code),
                                                                  ex::set_value_t()>>);
            auto op = ex::connect(std::move(sender), sequence_receiver{&output});
            ex::start(op);
            if (endpoint.deferred) {
                CHECK((output.values == 0 && output.errors == 0));
                endpoint.drain(buffer.size());
            }
            endpoint.error.clear();
            CHECK(output.values == (endpoint.fail ? 0U : 1U));
            CHECK(output.errors == (endpoint.fail ? 1U : 0U));
            CHECK(endpoint.calls == (endpoint.fail ? 1U : 3U));
            if (endpoint.fail) {
                CHECK(output.error == condition);
            } else {
                CHECK(!output.error);
            }
        };

        SECTION("read") { verify(ex::ext::io::async_read(endpoint, buffer)); }
        SECTION("write") { verify(ex::ext::io::async_write(endpoint, buffer)); }
    }

    SECTION("borrowed error copy success and throwing copy exception") {
        const bool should_throw = GENERATE(false, true);
        borrowed_error_endpoint<copied_error> endpoint{.error = copied_error{17, should_throw},
                                                       .fail = true};
        std::array<std::byte, 3> buffer{};
        struct result {
            unsigned errors = 0, exceptions = 0;
            int code = 0;
        } output;
        struct error_receiver {
            using receiver_concept = ex::receiver_tag;
            result* out;
            void set_value() && noexcept { FAIL_CHECK("Unexpected value"); }
            void set_error(copied_error e) && noexcept {
                ++out->errors;
                out->code = e.code;
            }
            void set_error(std::error_code) && noexcept { FAIL_CHECK("Unexpected progress error"); }
            void set_error(std::exception_ptr e) && noexcept {
                ++out->exceptions;
                try {
                    std::rethrow_exception(e);
                } catch (int v) {
                    out->code = v;
                } catch (...) {
                    FAIL_CHECK("Unexpected exception");
                }
            }
            void set_stopped() && noexcept { FAIL_CHECK("Unexpected stopped"); }
        };
        auto op = ex::connect(ex::ext::io::async_read(endpoint, buffer), error_receiver{&output});
        ex::start(op);
        CHECK(endpoint.calls == 1);
        CHECK(output.errors == (should_throw ? 0U : 1U));
        CHECK(output.exceptions == (should_throw ? 1U : 0U));
        CHECK(output.code == (should_throw ? 47 : 17));
    }
}

TEST_CASE("Exact I/O rejects conditions regardless of acknowledged count", "[io][operations]") {
    independent_state state{.deferred = GENERATE(false, true),
                            .error_count =
                                GENERATE(std::size_t{0}, std::size_t{2}, std::size_t{3})};
    independent_endpoint endpoint{state};
    std::array<std::byte, 3> buffer{};
    sequence_output output;

    auto verify = [&](ex::sender auto sender, std::size_t& position) {
        auto op = ex::connect(std::move(sender), sequence_receiver{&output});
        ex::start(op);
        if (state.deferred) {
            CHECK((output.values == 0 && output.errors == 0 && output.stopped == 0));
            state.step();
        }
        CHECK((output.values == 0 && output.errors == 1 && output.stopped == 0));
        CHECK(output.error == std::errc::io_error);
        CHECK(state.trace_size == 1);
        CHECK(position == state.error_count);
    };

    SECTION("read") {
        state.read_error = true;
        verify(ex::ext::io::async_read(endpoint, buffer), state.read_position);
    }
    SECTION("write") {
        state.write_error = true;
        verify(ex::ext::io::async_write(endpoint, buffer), state.write_position);
    }
}

TEST_CASE(
    "ext::io enforces error destructibility, connectability, self-destruction, and edge cases",
    "[io][operations][constraints]") {
    SECTION("throwing-destructor condition and error types are rejected cleanly") {
        struct bad_cond_ep {
            auto async_read_some(std::span<std::byte>) noexcept {
                return signature_sender<ex::set_value_t(std::optional<throwing_dtor_error>,
                                                        std::size_t)>{};
            }
        } bad_cond{};
        struct bad_err_ep {
            auto async_read_some(std::span<std::byte>) noexcept {
                return signature_sender<ex::set_value_t(std::optional<native_error>, std::size_t),
                                        ex::set_error_t(throwing_dtor_error)>{};
            }
        } bad_err{};
        std::array<std::byte, 2> buf{};
        STATIC_REQUIRE_FALSE(ex::ext::io::readable<bad_cond_ep>);
        STATIC_REQUIRE_FALSE(ex::sender_in<decltype(ex::ext::io::async_read(bad_cond, buf))>);
        STATIC_REQUIRE_FALSE(ex::sender_in<decltype(ex::ext::io::async_read(bad_err, buf))>);
    }

    SECTION("non-connectable primitive sender fails sender_to cleanly without hard error") {
        struct non_connectable_ep {
            auto async_read_some(std::span<std::byte>) noexcept {
                return signature_sender<ex::set_value_t(std::optional<native_error>,
                                                        std::size_t)>{};
            }
        } bad{};
        std::array<std::byte, 2> buf{};
        using sndr_t = decltype(ex::ext::io::async_read(bad, buf));
        STATIC_REQUIRE(ex::sender_in<sndr_t>);
        STATIC_REQUIRE_FALSE(
            ex::sender_to<sndr_t, detail::expect::expect_value_receiver<ex::empty_env>>);
    }

    SECTION("self-destroying receiver works across empty, immediate, and composed query") {
        const_endpoint endpoint{};
        std::array<std::byte, 3> buf{};
        expect_void_and_destroy(ex::ext::io::async_read(endpoint, std::span<std::byte>{}));
        expect_void_and_destroy(ex::ext::io::async_read(endpoint, buf));
        expect_void_and_destroy(ex::ext::io::async_query(endpoint, buf, buf));
    }

    SECTION("engaged condition with count > remaining reports io_error before subspan") {
        struct over_reporting_ep {
            auto async_read_some(std::span<std::byte> buf) noexcept {
                return ex::just(std::optional<native_error>{native_error::failed}, buf.size() + 1);
            }
        } endpoint{};
        std::array<std::byte, 2> buf{};
        expect_error(ex::ext::io::async_read(endpoint, buf),
                     std::make_error_code(std::errc::io_error));
    }

    SECTION("move-only piped sender, const endpoint, and upstream error propagation") {
        const const_endpoint endpoint{};
        std::array<std::byte, 2> buf{};
        expect_void(rvalue_only_value_sender<std::span<std::byte>>{buf} |
                    ex::ext::io::async_read(endpoint));
        expect_error(ex::just_error(native_error::failed) | ex::ext::io::async_read(endpoint),
                     native_error::failed);
    }
}

TEST_CASE("Nonthrowing I/O queries and exact transfers omit std::exception_ptr and stay noexcept",
          "[io][nonthrowing]") {
    std::array<std::byte, 4> buffer{};

    SECTION("native query direct, explicit predecessor, and piped") {
        struct endpoint {
            unsigned factories = 0;
            auto async_query(std::span<const std::byte>, std::span<std::byte>) noexcept {
                ++factories;
                return ex::just();
            }
        } object;
        auto check = [&](ex::sender auto sender) {
            using void_rcvr = strict_value_receiver<ex::empty_env>;
            STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<decltype(sender)>,
                                        ex::completion_signatures<ex::set_value_t()>>);
            STATIC_REQUIRE(noexcept(ex::connect(std::move(sender), void_rcvr{})));
            CHECK(object.factories == 0);
            int completions = 0;
            auto op = ex::connect(std::move(sender), void_rcvr{{}, nullptr, &completions});
            CHECK(object.factories == 0);
            ex::start(op);
            CHECK((completions == 1 && object.factories == 1));
        };
        SECTION("direct") { check(ex::ext::io::async_query(object, buffer, buffer)); }
        SECTION("explicit predecessor") {
            check(ex::ext::io::async_query(ex::just(std::span{buffer}, std::span{buffer}), object));
        }
        SECTION("piped") {
            check(ex::just(std::span{buffer}, std::span{buffer}) |
                  ex::ext::io::async_query(object));
        }
    }

    SECTION("exact transfers and composed queries") {
        struct nonthrowing_device {
            std::optional<native_error> condition;
            auto async_read_some(std::span<std::byte> b) noexcept {
                return ex::just(condition, b.size());
            }
            auto async_write_some(std::span<const std::byte> b) noexcept {
                return ex::just(condition, b.size());
            }
        } object;
        struct exact_receiver {
            using receiver_concept = ex::receiver_tag;
            unsigned* values;
            unsigned* errors;
            std::optional<native_error>* error;
            void set_value() && noexcept { ++*values; }
            void set_error(native_error e) && noexcept {
                ++*errors;
                *error = e;
            }
            void set_error(std::error_code) && noexcept { FAIL_CHECK("Unexpected progress error"); }
        };
        using expected_sigs =
            ex::completion_signatures<ex::set_error_t(native_error), ex::set_value_t(),
                                      ex::set_error_t(std::error_code)>;
        auto verify = [&](ex::sender auto sender, bool expect_err) {
            STATIC_REQUIRE(
                std::same_as<ex::completion_signatures_of_t<decltype(sender)>, expected_sigs>);
            STATIC_REQUIRE(noexcept(ex::connect(std::move(sender), exact_receiver{})));
            unsigned values = 0, errors = 0;
            std::optional<native_error> err;
            auto op = ex::connect(std::move(sender), exact_receiver{&values, &errors, &err});
            ex::start(op);
            CHECK(values == (expect_err ? 0U : 1U));
            CHECK(errors == (expect_err ? 1U : 0U));
            CHECK(err == (expect_err ? std::optional{native_error::failed} : std::nullopt));
        };

        verify(ex::ext::io::async_read(object, buffer), false);
        verify(ex::ext::io::async_write(object, buffer), false);
        verify(ex::ext::io::async_read(object, {}), false);
        verify(ex::just(std::span{buffer}) | ex::ext::io::async_read(object), false);
        verify(ex::just(std::span{buffer}) | ex::ext::io::async_write(object), false);
        verify(ex::ext::io::async_query(object, buffer, buffer), false);
        verify(ex::just(std::span{buffer}, std::span{buffer}) | ex::ext::io::async_query(object),
               false);

        object.condition = native_error::failed;
        verify(ex::ext::io::async_read(object, buffer), true);
        verify(ex::ext::io::async_write(object, buffer), true);
        verify(ex::ext::io::async_query(object, buffer, buffer), true);
    }
}

TEST_CASE("Exact async_read and async_write handle arbitrary chunked payloads, errors, and EOF",
          "[io][operations][property]") {
    enum class fault_mode { none, error_midstream, eof_zero_progress };

    struct chunked_endpoint {
        std::vector<std::byte> rx_source;
        std::vector<std::byte> tx_sink;
        std::vector<std::size_t> chunk_sizes;
        std::size_t rx_pos = 0;
        std::size_t chunk_index = 0;
        fault_mode fault = fault_mode::none;
        std::size_t fault_at_call = 0;
        std::size_t calls = 0;
        test_run_loop::scheduler sched;

        auto next_limit(std::size_t requested) noexcept -> std::size_t {
            if (chunk_sizes.empty()) {
                return requested;
            }
            const std::size_t lim = chunk_sizes[chunk_index++ % chunk_sizes.size()];
            return std::min(requested, lim);
        }

        auto async_read_some(std::span<std::byte> dst) noexcept {
            const std::size_t call_id = calls++;
            return ex::schedule(sched) | ex::then([this, dst, call_id]() noexcept {
                       if (fault == fault_mode::eof_zero_progress && call_id == fault_at_call) {
                           return std::pair<std::optional<std::error_code>, std::size_t>{
                               std::nullopt, std::size_t{0}};
                       }
                       const std::size_t avail = rx_source.size() - rx_pos;
                       const std::size_t n = std::min(avail, next_limit(dst.size()));
                       std::copy_n(rx_source.begin() + static_cast<std::ptrdiff_t>(rx_pos), n,
                                   dst.begin());
                       rx_pos += n;
                       if (fault == fault_mode::error_midstream && call_id == fault_at_call) {
                           return std::pair<std::optional<std::error_code>, std::size_t>{
                               std::make_error_code(std::errc::connection_reset), n};
                       }
                       return std::pair<std::optional<std::error_code>, std::size_t>{std::nullopt,
                                                                                     n};
                   }) |
                   ex::let_value(
                       [](std::pair<std::optional<std::error_code>, std::size_t>& res) noexcept {
                           return ex::just(res.first, res.second);
                       });
        }

        auto async_write_some(std::span<const std::byte> src) noexcept {
            const std::size_t call_id = calls++;
            return ex::schedule(sched) | ex::then([this, src, call_id]() noexcept {
                       if (fault == fault_mode::eof_zero_progress && call_id == fault_at_call) {
                           return std::pair<std::optional<std::error_code>, std::size_t>{
                               std::nullopt, std::size_t{0}};
                       }
                       const std::size_t n = next_limit(src.size());
                       tx_sink.insert(tx_sink.end(), src.begin(),
                                      src.begin() + static_cast<std::ptrdiff_t>(n));
                       if (fault == fault_mode::error_midstream && call_id == fault_at_call) {
                           return std::pair<std::optional<std::error_code>, std::size_t>{
                               std::make_error_code(std::errc::broken_pipe), n};
                       }
                       return std::pair<std::optional<std::error_code>, std::size_t>{std::nullopt,
                                                                                     n};
                   }) |
                   ex::let_value(
                       [](std::pair<std::optional<std::error_code>, std::size_t>& res) noexcept {
                           return ex::just(res.first, res.second);
                       });
        }
    };

    auto make_payload = [](auto& p) {
        const auto raw = p.vector_in_range(0, 64, 0, 255);
        std::vector<std::byte> payload;
        payload.reserve(raw.size());
        for (int b : raw) {
            payload.push_back(static_cast<std::byte>(b));
        }
        return payload;
    };

    check_property(
        "chunked async_read reassembles arbitrary payloads or reports exact fault", [&](auto& p) {
            const auto payload = make_payload(p);
            const auto chunks = p.vector_in_range(1, 8, std::size_t{1}, std::size_t{16});
            const auto fault = p.one_of(fault_mode::none, fault_mode::error_midstream,
                                        fault_mode::eof_zero_progress);
            const auto fault_call = p.in_range(std::size_t{0}, std::size_t{5});
            const auto mode = p.one_of(dispatch_mode::queued, dispatch_mode::immediate);

            int active = 0;
            test_run_loop loop{.id = 1};
            chunked_endpoint ep{.rx_source = payload,
                                .tx_sink = {},
                                .chunk_sizes = chunks,
                                .fault = fault,
                                .fault_at_call = fault_call,
                                .sched = loop.get_scheduler(active, mode)};
            std::vector<std::byte> dst(payload.size(), std::byte{0xAA});

            auto op =
                connect_capture<void, std::error_code>(ex::ext::io::async_read(ep, std::span{dst}));
            op.start();
            loop.drain(active);

            if (payload.empty()) {
                p.assert_that(op.valued() && ep.calls == 0);
            } else if (fault == fault_mode::none || ep.calls <= fault_call) {
                p.assert_that(op.valued() && dst == payload);
            } else if (fault == fault_mode::error_midstream) {
                p.assert_that(op.errored() && op.error() == std::errc::connection_reset);
                p.assert_that(std::equal(dst.begin(),
                                         dst.begin() + static_cast<std::ptrdiff_t>(ep.rx_pos),
                                         payload.begin()));
            } else {
                p.assert_that(op.errored() && op.error() == std::errc::io_error);
            }
        });

    check_property(
        "chunked async_write emits arbitrary payloads or reports exact fault", [&](auto& p) {
            const auto payload = make_payload(p);
            const auto chunks = p.vector_in_range(1, 8, std::size_t{1}, std::size_t{16});
            const auto fault = p.one_of(fault_mode::none, fault_mode::error_midstream,
                                        fault_mode::eof_zero_progress);
            const auto fault_call = p.in_range(std::size_t{0}, std::size_t{5});
            const auto mode = p.one_of(dispatch_mode::queued, dispatch_mode::immediate);

            int active = 0;
            test_run_loop loop{.id = 1};
            chunked_endpoint ep{.rx_source = {},
                                .tx_sink = {},
                                .chunk_sizes = chunks,
                                .fault = fault,
                                .fault_at_call = fault_call,
                                .sched = loop.get_scheduler(active, mode)};

            auto op = connect_capture<void, std::error_code>(
                ex::ext::io::async_write(ep, std::span<const std::byte>{payload}));
            op.start();
            loop.drain(active);

            if (payload.empty()) {
                p.assert_that(op.valued() && ep.calls == 0);
            } else if (fault == fault_mode::none || ep.calls <= fault_call) {
                p.assert_that(op.valued() && ep.tx_sink == payload);
            } else if (fault == fault_mode::error_midstream) {
                p.assert_that(op.errored() && op.error() == std::errc::broken_pipe);
                p.assert_that(std::equal(ep.tx_sink.begin(), ep.tx_sink.end(), payload.begin()));
            } else {
                p.assert_that(op.errored() && op.error() == std::errc::io_error);
            }
        });
}

} // namespace
