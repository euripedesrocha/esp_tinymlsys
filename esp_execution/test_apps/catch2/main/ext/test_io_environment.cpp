// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <optional>
#include <system_error>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/ext/io/primitives.hpp"
#include "esp_execution/let.hpp"
#include "esp_execution_test/expect.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;
struct io_key : ex::forwarding_query_t {};
struct local_key {};
struct environment {
    int query(io_key) const noexcept { return 42; }
    int query(local_key) const noexcept { return 99; }
};
template <class Env>
concept supports_io = requires(const Env& env) { env.query(io_key{}); };

struct source {
    using sender_concept = ex::sender_tag;
    unsigned* calls;
    template <class Self, supports_io Env> static consteval auto get_completion_signatures() {
        return ex::completion_signatures<ex::set_value_t(std::optional<std::error_code>,
                                                         std::size_t)>{};
    }
    auto get_env() const noexcept { return ex::empty_env{}; }
    auto connect(ex::detail::receiver_for_sender<source> auto receiver) const {
        return ex::connect(ex::just() | ex::let_value([calls = calls]() noexcept {
                               ++*calls;
                               return ex::just(std::optional<std::error_code>{}, std::size_t{1});
                           }),
                           std::move(receiver));
    }
};
struct device {
    unsigned calls = 0;
    auto async_read_some(std::span<std::byte>) { return source{&calls}; }
    auto async_write_some(std::span<const std::byte>) { return source{&calls}; }
};
struct buffer_source {
    using sender_concept = ex::sender_tag;
    std::span<std::byte> buffer;
    template <class Self, supports_io Env> static consteval auto get_completion_signatures() {
        return ex::completion_signatures<ex::set_value_t(std::span<std::byte>)>{};
    }
    auto get_env() const noexcept { return ex::empty_env{}; }
    auto connect(ex::detail::receiver_for_sender<buffer_source> auto receiver) const {
        return ex::connect(ex::just(buffer), std::move(receiver));
    }
};
} // namespace

SCENARIO("I/O primitives obtain their required environment from the receiver",
         "[io][environment]") {
    GIVEN("an endpoint whose senders require the receiver's I/O environment") {
        device object;
        std::array<std::byte, 1> bytes{};
        auto run_checked = [&object](ex::sender auto sender) {
            STATIC_REQUIRE(!ex::sender_in<decltype(sender)>);
            STATIC_REQUIRE(ex::sender_in<decltype(sender), environment>);
            expect_value_with_env(std::move(sender), environment{},
                                  std::optional<std::error_code>{}, std::size_t{1});
            CHECK(object.calls == 1);
        };

        WHEN("a read is connected and started using the direct form") {
            run_checked(ex::ext::io::async_read_some(object, bytes));
        }
        WHEN("a write is connected and started using the direct form") {
            run_checked(ex::ext::io::async_write_some(object, bytes));
        }
        WHEN("a read follows a buffer sender using the explicit predecessor form") {
            run_checked(ex::ext::io::async_read_some(ex::just(std::span{bytes}), object));
        }
        WHEN("a write follows a buffer sender using the pipe form") {
            run_checked(ex::just(std::span{bytes}) | ex::ext::io::async_write_some(object));
        }
        WHEN("a read follows a predecessor that also requires the I/O environment") {
            run_checked(buffer_source{bytes} | ex::ext::io::async_read_some(object));
        }
    }
}
