// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <atomic>
#include <chrono>
#include <concepts>
#include <contracts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/completion.hpp"
#include "esp_execution/completion_signatures.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/continues_on.hpp"
#include "esp_execution/ext/callback_sender.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_execution/support/basic_sender.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_freertos_cpp/critical_section.hpp"
#include "esp_platform_cpp/i2c.hpp"

#if defined(CONFIG_I2C_ISR_IRAM_SAFE) && CONFIG_I2C_ISR_IRAM_SAFE
#error "i2c_endpoint requires CONFIG_I2C_ISR_IRAM_SAFE=n"
#endif

namespace esp::execution::idf {

namespace detail {

struct i2c_read {
    std::span<std::byte> response;
};

struct i2c_write {
    std::span<const std::byte> command;
};

struct i2c_query {
    std::span<const std::byte> command;
    std::span<std::byte> response;
};

using i2c_operation = std::variant<i2c_read, i2c_write, i2c_query>;

struct i2c_request {
    i2c_operation operation;
    std::chrono::milliseconds timeout;
};

class i2c_source {
    using rendezvous_type = ext::callback_rendezvous<esp::freertos::spinlock, void,
                                                     ext::callback_idle_policy::ignore, esp_err_t>;
    using activation_type = ext::callback_activation<void, esp_err_t>;

    // Declared before rendezvous_ and device_ so teardown waits for any active
    // cross-core ISR invocation to exit before destroying rendezvous_ or device_.
    std::atomic<std::uint32_t> active_callbacks_{0};
    // Declared before device_ so native callback teardown precedes rendezvous destruction.
    rendezvous_type rendezvous_;
    esp::platform::i2c::device device_;

    static bool on_done(i2c_master_dev_handle_t, const i2c_master_event_data_t* event,
                        void* context) noexcept;
    auto process_request(i2c_request request) noexcept -> activation_type;

public:
    explicit i2c_source(esp::platform::i2c::device&& device);
    ~i2c_source();
    i2c_source(const i2c_source&) = delete ("one source owns the device's callback registration");
    i2c_source(i2c_source&&) = delete ("the I2C ISR retains the source's address");
    i2c_source& operator=(const i2c_source&) = delete;
    i2c_source& operator=(i2c_source&&) = delete;

    auto submit(i2c_request request) noexcept {
        return rendezvous_.async_wait(
            [this, request]() noexcept { return process_request(request); });
    }
};

struct i2c_byte_count_tag {};

} // namespace detail
} // namespace esp::execution::idf

namespace esp::execution {

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<idf::detail::i2c_byte_count_tag, Sndr, Env...> {
    static consteval auto get() {
        using child_t = support::child_type<Sndr>;
        if constexpr (sizeof...(Env) == 0 && dependent_sender<child_t>) {
            throw dependent_sender_error{};
        } else if constexpr (sender_in<child_t, support::fwd_env_of_t<Env>...>) {
            return support::map_completion_signatures_t<
                completion_signatures_of_t<child_t, support::fwd_env_of_t<Env>...>,
                []<class Tag, class... Args> {
                    if constexpr (std::same_as<Tag, set_value_t>) {
                        return std::type_identity<completion_signatures<set_value_t(
                            std::optional<esp_err_t>, std::size_t)>>{};
                    } else {
                        return std::type_identity<completion_signatures<Tag(Args...)>>{};
                    }
                }>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }
};

template <> struct support::impls_for<idf::detail::i2c_byte_count_tag> : support::default_impls {
    static constexpr auto complete =
        []<class Index, class Rcvr, class Tag, class... Args>(Index, std::size_t& count, Rcvr& rcvr,
                                                              Tag, Args&&... args) noexcept -> void
        requires((std::same_as<Tag, set_value_t> && sizeof...(Args) == 0 &&
                  std::invocable<set_value_t, Rcvr, std::optional<esp_err_t>, std::size_t>) ||
                 (!std::same_as<Tag, set_value_t> &&
                  std::invocable<decltype(support::default_impls::complete), Index, std::size_t&,
                                 Rcvr&, Tag, Args...>))
    {
        if constexpr (std::same_as<Tag, set_value_t>) {
            execution::set_value(std::move(rcvr), std::optional<esp_err_t>{}, count);
        } else {
            support::default_impls::complete(Index{}, count, rcvr, Tag{},
                                             std::forward<Args>(args)...);
        }
    };
};

} // namespace esp::execution

namespace esp::execution::idf {

/** Owns the device and its callback registration. The bus and destination
 * resource must outlive the endpoint; ensure bus-level ISR quiescence before
 * destroying the owning master_bus. Use one asynchronous device per bus.
 * Start operations and destroy the endpoint from task context. Keep the buffers
 * and endpoint alive through completion.
 * One transfer is admitted at a time; overlapping starts report
 * ext::callback_error::busy. The destination must support starting a schedule
 * operation from an ISR, issuing any required ISR yield (on_done returns false),
 * and delivering completion in task context.
 * Native timeout bounds driver submission, not the complete sender pipeline.
 */
template <execution::scheduler Destination>
    requires std::same_as<Destination, std::remove_cvref_t<Destination>>
class i2c_endpoint {
    using transfer_sender =
        decltype(std::declval<detail::i2c_source&>().submit(std::declval<detail::i2c_request>()) |
                 execution::continues_on(std::declval<const Destination&>()));

    // Maps void value completion to (std::optional<esp_err_t>{}, count) while
    // preserving get_completion_scheduler<set_value_t>() via default_impls::get_attrs.
    using byte_count_sender =
        execution::support::basic_sender<detail::i2c_byte_count_tag, std::size_t, transfer_sender>;

    static constexpr bool submit_nothrow = std::is_nothrow_copy_constructible_v<Destination> &&
                                           std::is_nothrow_move_constructible_v<Destination>;

    std::unique_ptr<detail::i2c_source> source_;
    [[no_unique_address]] Destination destination_;
    std::chrono::milliseconds timeout_;

    auto submit(detail::i2c_operation operation) const noexcept(submit_nothrow) -> transfer_sender
        pre(source_ != nullptr) {
        return execution::continues_on(source_->submit({operation, timeout_}), destination_);
    }

public:
    i2c_endpoint(esp::platform::i2c::device&& device, Destination destination,
                 std::chrono::milliseconds timeout = std::chrono::milliseconds{100})
        pre(timeout >= std::chrono::milliseconds::zero()) pre(std::in_range<int>(timeout.count()))
        : source_(std::make_unique<detail::i2c_source>(std::move(device))),
          destination_(std::move(destination)), timeout_(timeout) {}
    i2c_endpoint(i2c_endpoint&&) = default;
    i2c_endpoint& operator=(i2c_endpoint&&) = default;
    i2c_endpoint(const i2c_endpoint&) =
        delete ("one endpoint owns the device's callback registration");
    i2c_endpoint& operator=(const i2c_endpoint&) = delete;

    explicit operator bool() const noexcept { return source_ != nullptr; }

    auto async_read_some(std::span<std::byte> buffer) const noexcept(submit_nothrow)
        -> byte_count_sender pre(source_ != nullptr) {
        return execution::support::make_sender(detail::i2c_byte_count_tag{}, buffer.size(),
                                               submit(detail::i2c_read{buffer}));
    }

    auto async_write_some(std::span<const std::byte> buffer) const noexcept(submit_nothrow)
        -> byte_count_sender pre(source_ != nullptr) {
        return execution::support::make_sender(detail::i2c_byte_count_tag{}, buffer.size(),
                                               submit(detail::i2c_write{buffer}));
    }

    auto async_query(std::span<const std::byte> command, std::span<std::byte> response) const
        noexcept(submit_nothrow) -> transfer_sender pre(source_ != nullptr) {
        return submit(detail::i2c_query{command, response});
    }
};

} // namespace esp::execution::idf
