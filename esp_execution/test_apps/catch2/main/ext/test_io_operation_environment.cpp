// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <array>
#include <optional>
#include <system_error>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/ext/io/operations.hpp"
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
concept has_local_key =
    requires(const std::remove_reference_t<Env>& env) { env.query(local_key{}); };
template <class Sender> struct gated_sender {
    using sender_concept = ex::sender_tag;
    Sender source;
    template <class Self, class Env>
        requires requires(const std::remove_reference_t<Env>& env) { env.query(io_key{}); }
    static consteval auto get_completion_signatures() {
        return ex::get_completion_signatures<Sender, Env>();
    }
    auto get_env() const noexcept { return ex::empty_env{}; }
    auto connect(ex::detail::receiver_for_sender<gated_sender> auto receiver) const {
        return ex::connect(source, std::move(receiver));
    }
};
template <class Sender> struct fwd_only_gated_sender {
    using sender_concept = ex::sender_tag;
    Sender source;
    template <class Self, class Env>
        requires requires(const std::remove_reference_t<Env>& env) { env.query(io_key{}); } &&
                 (!has_local_key<Env>)
    static consteval auto get_completion_signatures() {
        return ex::get_completion_signatures<Sender, Env>();
    }
    auto get_env() const noexcept { return ex::empty_env{}; }
    auto connect(ex::detail::receiver_for_sender<fwd_only_gated_sender> auto receiver) const {
        return ex::connect(source, std::move(receiver));
    }
};
struct fwd_env_device {
    unsigned reads = 0;
    auto async_read_some(std::span<std::byte> buffer) {
        return fwd_only_gated_sender{ex::just() | ex::let_value([this, buffer]() noexcept {
                                         ++reads;
                                         buffer.front() = std::byte{7};
                                         return ex::just(std::optional<std::error_code>{},
                                                         std::size_t{1});
                                     })};
    }
};
struct ref_env_receiver {
    using receiver_concept = ex::receiver_tag;
    const environment* env;
    unsigned* values;
    auto get_env() const noexcept -> const environment& { return *env; }
    void set_value() && noexcept { ++*values; }
    void set_error(auto) && noexcept { FAIL_CHECK("Unexpected completion in I/O test"); }
    void set_stopped() && noexcept { FAIL_CHECK("Unexpected completion in I/O test"); }
};
struct device {
    unsigned reads = 0, writes = 0;
    auto async_read_some(std::span<std::byte> buffer) {
        return gated_sender{ex::just() | ex::let_value([this, buffer]() noexcept {
                                ++reads;
                                buffer.front() = std::byte{7};
                                return ex::just(std::optional<std::error_code>{}, std::size_t{1});
                            })};
    }
    auto async_write_some(std::span<const std::byte>) {
        return gated_sender{ex::just() | ex::let_value([this]() noexcept {
                                ++writes;
                                return ex::just(std::optional<std::error_code>{}, std::size_t{1});
                            })};
    }
};
struct native_device {
    unsigned factories = 0, queries = 0;
    auto async_query(std::span<const std::byte>, std::span<std::byte> response) {
        ++factories;
        return gated_sender{ex::just() | ex::let_value([this, response]() noexcept {
                                ++queries;
                                for (auto& byte : response) {
                                    byte = std::byte{9};
                                }
                                return ex::just();
                            })};
    }
};
} // namespace

SCENARIO("Exact I/O operations propagate the receiver environment", "[io][environment]") {
    GIVEN("an endpoint that acknowledges one byte at a time and requires the I/O environment") {
        device object;
        std::array<std::byte, 3> bytes{};
        auto run_exact = [&](ex::sender auto sender, unsigned expected_reads,
                             unsigned expected_writes, std::byte expected_fill) {
            STATIC_REQUIRE(!ex::sender_in<decltype(sender)>);
            STATIC_REQUIRE(ex::sender_in<decltype(sender), environment>);
            expect_void(std::move(sender), environment{});
            CHECK(object.reads == expected_reads);
            CHECK(object.writes == expected_writes);
            CHECK(std::all_of(bytes.begin(), bytes.end(),
                              [expected_fill](auto byte) { return byte == expected_fill; }));
        };

        WHEN("an exact read is started directly") {
            run_exact(ex::ext::io::async_read(object, bytes), 3, 0, std::byte{7});
        }
        WHEN("an exact write is started directly") {
            run_exact(ex::ext::io::async_write(object, bytes), 0, 3, std::byte{0});
        }
        WHEN("an exact read follows a buffer sender") {
            run_exact(ex::just(std::span{bytes}) | ex::ext::io::async_read(object), 3, 0,
                      std::byte{7});
        }
        WHEN("a composed query is started directly") {
            run_exact(ex::ext::io::async_query(object, bytes, bytes), 3, 3, std::byte{7});
        }
        WHEN("a composed query follows a command and response sender") {
            run_exact(ex::just(std::span{bytes}, std::span{bytes}) |
                          ex::ext::io::async_query(object),
                      3, 3, std::byte{7});
        }
        WHEN("an exact write follows an exact read") {
            run_exact(ex::ext::io::async_read(object, bytes) | ex::let_value([&object, &bytes] {
                          return ex::ext::io::async_write(object, bytes);
                      }),
                      3, 3, std::byte{7});
        }
        WHEN("an exact read follows a predecessor requiring the same environment") {
            run_exact(gated_sender{ex::just(std::span{bytes})} | ex::ext::io::async_read(object), 3,
                      0, std::byte{7});
        }
        WHEN("an exact read uses a reference-valued receiver environment") {
            const environment env{};
            fwd_env_device fwd_object{};
            unsigned values = 0;
            auto sender = ex::ext::io::async_read(fwd_object, bytes);
            STATIC_REQUIRE(ex::sender_in<decltype(sender), const environment&>);
            STATIC_REQUIRE_FALSE(ex::sender_in<decltype(sender), void>);
            auto operation = ex::connect(std::move(sender), ref_env_receiver{&env, &values});
            ex::start(operation);

            THEN("FWD-ENV forwards io_key, filters local_key, and completes once") {
                CHECK(values == 1);
                CHECK(fwd_object.reads == 3);
            }
        }
    }
}

SCENARIO("Native queries propagate the receiver environment", "[io][environment]") {
    GIVEN("a native query endpoint whose sender requires the receiver's I/O environment") {
        native_device object;
        std::array<std::byte, 3> bytes{};
        auto run_native = [&](ex::sender auto sender) {
            CHECK(object.factories == 0);
            STATIC_REQUIRE(!ex::sender_in<decltype(sender)>);
            STATIC_REQUIRE(ex::sender_in<decltype(sender), environment>);
            expect_void(std::move(sender), environment{});
            CHECK(object.factories == 1);
            CHECK(object.queries == 1);
            CHECK(std::all_of(bytes.begin(), bytes.end(),
                              [](auto byte) { return byte == std::byte{9}; }));
        };

        WHEN("a native query is connected and started directly") {
            run_native(ex::ext::io::async_query(object, bytes, bytes));
        }
        WHEN("a native query follows an explicit command and response sender") {
            run_native(
                ex::ext::io::async_query(ex::just(std::span{bytes}, std::span{bytes}), object));
        }
        WHEN("a native query follows a command and response sender using the pipe form") {
            run_native(ex::just(std::span{bytes}, std::span{bytes}) |
                       ex::ext::io::async_query(object));
        }
        WHEN("a native query follows a predecessor requiring the same environment") {
            run_native(gated_sender{ex::just(std::span{bytes}, std::span{bytes})} |
                       ex::ext::io::async_query(object));
        }
    }
}
