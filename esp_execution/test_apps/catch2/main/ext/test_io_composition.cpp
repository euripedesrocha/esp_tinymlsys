// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <array>
#include <optional>
#include <system_error>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/io/operations.hpp"
#include "esp_execution_test/expect.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

struct endpoint {
    int calls = 0;
    auto async_read_some(std::span<std::byte> b) {
        return ex::just() | ex::let_value([this, b]() noexcept {
                   ++calls;
                   b[0] = std::byte{7};
                   return ex::just(std::optional<std::error_code>{}, std::size_t{1});
               });
    }
};

struct failure_state {
    int factory_calls = 0, connections = 0;
    int fail_factory_at = -1;
    bool fail_connect = false;
};
struct fallible_sender {
    using sender_concept = ex::sender_tag;
    failure_state* state;
    using completion_signatures =
        ex::completion_signatures<ex::set_value_t(std::optional<std::error_code>, std::size_t)>;
    auto get_env() const noexcept { return ex::empty_env{}; }
    auto connect(ex::receiver auto receiver) const {
        ++state->connections;
        if (state->fail_connect) {
            throw 43;
        }
        return ex::connect(ex::just(std::optional<std::error_code>{}, std::size_t{1}),
                           std::move(receiver));
    }
};
struct fallible_endpoint {
    failure_state* state;
    auto make_sender() {
        if (state->factory_calls++ == state->fail_factory_at) {
            throw 42;
        }
        return fallible_sender{state};
    }
    auto async_read_some(std::span<std::byte>) { return make_sender(); }
    auto async_write_some(std::span<const std::byte>) { return make_sender(); }
};
struct int_exception_receiver {
    using receiver_concept = ex::receiver_tag;
    int expected;
    int* matched;
    void set_value(auto...) && noexcept { FAIL_CHECK("Expected exception, got set_value"); }
    void set_error(std::error_code) && noexcept {
        FAIL_CHECK("Expected exception, got error_code");
    }
    void set_error(std::exception_ptr error) && noexcept {
        try {
            std::rethrow_exception(error);
        } catch (int value) {
            CHECK(value == expected);
            ++*matched;
        } catch (...) {
            FAIL_CHECK("Unexpected exception in I/O test");
        }
    }
    void set_stopped() && noexcept { FAIL_CHECK("Expected exception, got set_stopped"); }
};

void expect_int_exception(ex::sender auto&& sender, int expected) {
    int matched = 0;
    auto op = ex::connect(std::forward<decltype(sender)>(sender),
                          int_exception_receiver{expected, &matched});
    ex::start(op);
    REQUIRE(matched == 1);
}

template <class Source> struct copy_throwing_sender {
    using sender_concept = ex::sender_tag;
    Source source;
    unsigned* copies;

    copy_throwing_sender(Source source, unsigned& copies) noexcept
        : source(std::move(source)), copies(&copies) {}
    copy_throwing_sender(const copy_throwing_sender& other)
        : source(other.source), copies(other.copies) {
        ++*copies;
        throw 44;
    }
    copy_throwing_sender(copy_throwing_sender&&) noexcept = default;

    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        return ex::get_completion_signatures<Source, Env...>();
    }
    decltype(auto) get_env() const noexcept { return ex::get_env(source); }
    auto connect(ex::receiver auto receiver) const
        noexcept(noexcept(ex::connect(source, std::move(receiver)))) {
        return ex::connect(source, std::move(receiver));
    }
};

struct reference_endpoint {
    unsigned copies = 0;
    using transfer_source = decltype(ex::just(std::optional<std::error_code>{}, std::size_t{1}));
    using query_source = decltype(ex::just());
    copy_throwing_sender<transfer_source> transfer{
        ex::just(std::optional<std::error_code>{}, std::size_t{1}), copies};
    copy_throwing_sender<query_source> query{ex::just(), copies};

    auto& async_read_some(std::span<std::byte>) noexcept { return transfer; }
    auto& async_write_some(std::span<const std::byte>) noexcept { return transfer; }
    auto& async_query(std::span<const std::byte>, std::span<std::byte>) noexcept { return query; }
};

SCENARIO("Deferred I/O factories report exceptions while copying sender references",
         "[io][exceptions]") {
    reference_endpoint endpoint;
    std::array<std::byte, 1> buffer{};
    auto check_copy_throw = [&endpoint](ex::sender auto sender) {
        CHECK(endpoint.copies == 0);
        int matched = 0;
        auto operation = ex::connect(std::move(sender), int_exception_receiver{44, &matched});
        CHECK(endpoint.copies == 0);
        ex::start(operation);
        CHECK(endpoint.copies == 1);
        CHECK(matched == 1);
    };

    GIVEN("a noexcept read factory returning a sender reference whose copy throws") {
        WHEN("a primitive read is connected and started") {
            check_copy_throw(ex::ext::io::async_read_some(endpoint, buffer));
        }
        WHEN("an exact read is connected and started") {
            check_copy_throw(ex::ext::io::async_read(endpoint, buffer));
        }
    }

    GIVEN("a noexcept write factory returning a sender reference whose copy throws") {
        WHEN("a primitive write is connected and started") {
            check_copy_throw(ex::ext::io::async_write_some(endpoint, buffer));
        }
        WHEN("an exact write is connected and started") {
            check_copy_throw(ex::ext::io::async_write(endpoint, buffer));
        }
    }

    GIVEN("a noexcept native query factory returning a sender reference whose copy throws") {
        WHEN("a native query is connected and started") {
            check_copy_throw(ex::ext::io::async_query(endpoint, buffer, buffer));
        }
    }
}

SCENARIO("I/O compositions propagate factory and connection exceptions", "[io][exceptions]") {
    std::array<std::byte, 2> bytes{};
    std::span<std::byte> buffer{bytes};
    failure_state state;
    fallible_endpoint endpoint{&state};
    using exact_read = decltype(ex::ext::io::async_read(endpoint, buffer));
    STATIC_REQUIRE(
        std::same_as<
            ex::completion_signatures_of_t<exact_read>,
            ex::completion_signatures<ex::set_error_t(std::error_code),
                                      ex::set_error_t(std::exception_ptr), ex::set_value_t()>>);

    GIVEN("an endpoint whose primitive sender factory throws") {
        state.fail_factory_at = 0;

        WHEN("an exact read is started") {
            expect_int_exception(ex::ext::io::async_read(endpoint, buffer), 42);
            CHECK((state.factory_calls == 1 && state.connections == 0));
        }
        WHEN("an exact write follows a buffer sender") {
            expect_int_exception(ex::just(buffer) | ex::ext::io::async_write(endpoint), 42);
            CHECK((state.factory_calls == 1 && state.connections == 0));
        }
        WHEN("a composed query follows command and response buffers") {
            expect_int_exception(ex::just(buffer, buffer) | ex::ext::io::async_query(endpoint), 42);
            CHECK((state.factory_calls == 1 && state.connections == 0));
        }
    }

    GIVEN("an endpoint whose primitive connection throws") {
        state.fail_connect = true;

        WHEN("an exact read is started") {
            expect_int_exception(ex::ext::io::async_read(endpoint, buffer), 43);
            CHECK((state.factory_calls == 1 && state.connections == 1));
        }
        WHEN("an exact write follows a buffer sender") {
            expect_int_exception(ex::just(buffer) | ex::ext::io::async_write(endpoint), 43);
            CHECK((state.factory_calls == 1 && state.connections == 1));
        }
        WHEN("a composed query follows command and response buffers") {
            expect_int_exception(ex::just(buffer, buffer) | ex::ext::io::async_query(endpoint), 43);
            CHECK((state.factory_calls == 1 && state.connections == 1));
        }
    }

    GIVEN("a second read primitive cannot be constructed") {
        state.fail_factory_at = 1;

        WHEN("the composed operation is started") {
            expect_int_exception(ex::ext::io::async_read(endpoint, buffer), 42);
            CHECK((state.factory_calls == 2 && state.connections == 1));
        }
    }

    GIVEN("the read phase of a composed query cannot be constructed") {
        state.fail_factory_at = 2;

        WHEN("the composed operation is started") {
            expect_int_exception(ex::ext::io::async_query(endpoint, buffer, buffer), 42);
            CHECK((state.factory_calls == 3 && state.connections == 2));
        }
    }
}

} // namespace

SCENARIO("I/O operations compose with predecessors", "[io][composition]") {
    endpoint ep;
    static std::array<std::byte, 10000> buffer;
    buffer.fill(std::byte{});

    GIVEN("an endpoint acknowledging one byte per primitive") {
        auto check_one_byte = [&ep](ex::sender auto sender) {
            CHECK(ep.calls == 0);
            expect_value(std::move(sender), std::optional<std::error_code>{}, std::size_t{1});
            CHECK(ep.calls == 1);
            CHECK(buffer.front() == std::byte{7});
        };

        WHEN("a primitive read is started directly") {
            check_one_byte(ex::ext::io::async_read_some(ep, buffer));
        }
        WHEN("a primitive read follows a buffer through the pipe form") {
            check_one_byte(ex::just(std::span{buffer}) | ex::ext::io::async_read_some(ep));
        }
        WHEN("a primitive read follows an explicit buffer sender") {
            check_one_byte(ex::ext::io::async_read_some(ex::just(std::span{buffer}), ep));
        }
        WHEN("an exact read requests all ten thousand bytes") {
            expect_void(ex::ext::io::async_read(ep, buffer));
            CHECK(ep.calls == buffer.size());
            CHECK(std::all_of(buffer.begin(), buffer.end(),
                              [](auto byte) { return byte == std::byte{7}; }));
        }
    }
}
