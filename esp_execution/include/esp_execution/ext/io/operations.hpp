// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <optional>
#include <span>
#include <system_error>
#include <type_traits>
#include <utility>

#include "esp_execution/ext/io/primitives.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/connect.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/operation_state_storage.hpp"
#include "esp_execution/support/sender_adaptor.hpp"

namespace esp::execution::ext::io {

namespace detail {

template <class IO>
concept member_queryable =
    requires(IO& object, std::span<const std::byte> command, std::span<std::byte> response) {
        { object.async_query(command, response) } -> sender;
    };

template <class IO>
concept query_endpoint = member_queryable<IO> || (member_readable<IO> && member_writable<IO>);

constexpr auto transfer_some(
    member_writable auto& object,
    std::span<const std::byte> buffer) noexcept(noexcept(auto(object.async_write_some(buffer)))) {
    return object.async_write_some(buffer);
}

constexpr auto transfer_some(member_readable auto& object, std::span<std::byte> buffer) noexcept(
    noexcept(auto(object.async_read_some(buffer)))) {
    return object.async_read_some(buffer);
}

template <class Signature> struct exact_completion {
    using type = execution::completion_signatures<Signature>;
};

template <class Error> struct exact_completion<set_value_t(std::optional<Error>, std::size_t)> {
    using type = execution::completion_signatures<set_error_t(Error)>;
};

template <class Error> struct exact_completion<set_error_t(Error)> {
    using type = execution::completion_signatures<set_error_t(std::decay_t<Error>)>;
};

template <class Source, class... Env>
concept exact_compatible =
    byte_count_sender_in<Source, Env...> &&
    execution::support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Source, Env...>, set_error_t, []<class Error> {
            return std::constructible_from<std::decay_t<Error>, Error> &&
                   std::is_nothrow_move_constructible_v<std::decay_t<Error>> &&
                   std::is_nothrow_destructible_v<std::decay_t<Error>>;
        }>;

template <class IO, class Buffer> class exact_sender {
    using chunk_sender_t = decltype(transfer_some(std::declval<IO&>(), std::declval<Buffer>()));

    template <class... Env>
    static constexpr bool may_throw_in =
        !noexcept(transfer_some(std::declval<IO&>(), std::declval<Buffer>())) ||
        !execution::support::nothrow_connectable_in<chunk_sender_t,
                                                    execution::support::env_or_empty_t<Env...>> ||
        !execution::support::all_selected_completion_signatures_satisfy_v<
            completion_signatures_of_t<chunk_sender_t, Env...>, set_error_t, []<class Error> {
                return std::is_nothrow_constructible_v<std::decay_t<Error>, Error>;
            }>;

    template <class... Env>
        requires exact_compatible<chunk_sender_t, Env...>
    using signatures = execution::support::completion_signatures_cat_t<
        execution::support::map_completion_signatures_t<
            completion_signatures_of_t<chunk_sender_t, Env...>,
            []<class Tag, class... Arguments> {
                return std::type_identity<typename exact_completion<Tag(Arguments...)>::type>{};
            }>,
        std::conditional_t<
            may_throw_in<Env...>,
            execution::completion_signatures<set_error_t(std::exception_ptr), set_value_t(),
                                             set_error_t(std::error_code)>,
            execution::completion_signatures<set_value_t(), set_error_t(std::error_code)>>>;

    template <class Receiver>
    class operation : public execution::support::immovable_operation<operation<Receiver>> {
        IO* object_;
        Buffer buffer_;
        [[no_unique_address]] Receiver receiver_;

        struct terminal_receiver {
            using receiver_concept = receiver_tag;
            operation* parent;

            decltype(auto) get_env() const noexcept {
                return execution::support::fwd_env_of(parent->receiver_);
            }
            void set_value() && noexcept { execution::set_value(std::move(parent->receiver_)); }
            void set_error(auto&& error) && noexcept {
                execution::set_error(std::move(parent->receiver_),
                                     std::forward<decltype(error)>(error));
            }
            void set_stopped() && noexcept { execution::set_stopped(std::move(parent->receiver_)); }
        };

        class step {
            template <class StepReceiver>
            class step_operation
                : public execution::support::immovable_operation<step_operation<StepReceiver>> {
                operation* parent_;
                [[no_unique_address]] StepReceiver receiver_;

                struct primitive_receiver {
                    using receiver_concept = receiver_tag;
                    step_operation* parent;

                    decltype(auto) get_env() const noexcept {
                        return execution::support::fwd_env_of(parent->receiver_);
                    }
                    template <class Error>
                    void set_value(std::optional<Error> error, std::size_t count) && noexcept {
                        auto& remaining = parent->parent_->buffer_;
                        if (count > remaining.size() || (!error && !count)) {
                            execution::set_error(std::move(parent->receiver_),
                                                 std::make_error_code(std::errc::io_error));
                            return;
                        }
                        remaining = remaining.subspan(count);
                        if (error) {
                            execution::set_error(std::move(parent->receiver_), std::move(*error));
                            return;
                        }
                        execution::set_value(std::move(parent->receiver_));
                    }
                    void set_error(auto&& error) && noexcept {
                        using owned_error = std::decay_t<decltype(error)>;
                        auto complete =
                            [this, &error]() noexcept(
                                std::is_nothrow_constructible_v<owned_error, decltype(error)>) {
                                owned_error owned(std::forward<decltype(error)>(error));
                                execution::set_error(std::move(parent->receiver_),
                                                     std::move(owned));
                            };
                        if constexpr (noexcept(complete())) {
                            complete();
                        } else {
                            try {
                                complete();
                            } catch (...) {
                                execution::set_error(std::move(parent->receiver_),
                                                     std::current_exception());
                            }
                        }
                    }
                    void set_stopped() && noexcept {
                        execution::set_stopped(std::move(parent->receiver_));
                    }
                };

                using child_type = decltype(execution::connect(std::declval<chunk_sender_t>(),
                                                               primitive_receiver{}));
                static constexpr bool connect_nothrow =
                    noexcept(transfer_some(std::declval<IO&>(), std::declval<Buffer>())) &&
                    noexcept(
                        execution::connect(std::declval<chunk_sender_t>(), primitive_receiver{}));
                execution::support::operation_state_storage<child_type> child_;

            public:
                step_operation(operation* parent, StepReceiver receiver) noexcept(
                    std::is_nothrow_move_constructible_v<StepReceiver>)
                    : parent_(parent), receiver_(std::move(receiver)) {}

                void start() & noexcept {
                    auto make_child = [this]() noexcept(connect_nothrow) {
                        return execution::connect(
                            transfer_some(*parent_->object_, parent_->buffer_),
                            primitive_receiver{this});
                    };
                    child_type* child;
                    if constexpr (connect_nothrow) {
                        child = &child_.emplace_from(make_child);
                    } else {
                        try {
                            child = &child_.emplace_from(make_child);
                        } catch (...) {
                            execution::set_error(std::move(receiver_), std::current_exception());
                            return;
                        }
                    }
                    execution::start(*child);
                }
            };

        public:
            using sender_concept = sender_tag;
            operation* parent;
            template <class Self, class... Env>
                requires(sizeof...(Env) <= 1) && (std::destructible<Env> && ...)
            static consteval auto get_completion_signatures() {
                return exact_sender::template get_completion_signatures<exact_sender, Env...>();
            }
            auto get_env() const noexcept { return empty_env{}; }
            auto connect(receiver auto&& receiver) const
                noexcept(noexcept(step_operation<std::decay_t<decltype(receiver)>>{
                    parent, std::forward<decltype(receiver)>(receiver)})) {
                return step_operation<std::decay_t<decltype(receiver)>>{
                    parent, std::forward<decltype(receiver)>(receiver)};
            }
        };

        struct finished {
            operation* parent;
            bool operator()() const noexcept { return parent->buffer_.empty(); }
        };
        using repeated_type = decltype(execution::ext::repeat_until(step{}, finished{}));
        using child_type =
            decltype(execution::connect(std::declval<repeated_type>(), terminal_receiver{}));
        execution::support::operation_state_storage<child_type> child_;

    public:
        operation(IO& object, Buffer buffer,
                  Receiver receiver) noexcept(std::is_nothrow_copy_constructible_v<Buffer> &&
                                              std::is_nothrow_move_constructible_v<Receiver>)
            : object_(&object), buffer_(buffer), receiver_(std::move(receiver)) {}

        void start() & noexcept {
            if (buffer_.empty()) {
                execution::set_value(std::move(receiver_));
                return;
            }
            auto make_child = [this]() noexcept {
                return execution::connect(execution::ext::repeat_until(step{this}, finished{this}),
                                          terminal_receiver{this});
            };
            auto& child = child_.emplace_from(make_child);
            execution::start(child);
        }
    };

public:
    using sender_concept = sender_tag;
    IO* object;
    Buffer buffer;

    template <class Self, class... Env>
        requires std::same_as<std::remove_cvref_t<Self>, exact_sender> && (sizeof...(Env) <= 1) &&
                 (std::destructible<Env> && ...)
    static consteval auto get_completion_signatures() {
        if constexpr (sizeof...(Env) == 0 && dependent_sender<chunk_sender_t>) {
            throw dependent_sender_error{};
        } else if constexpr (exact_compatible<chunk_sender_t,
                                              execution::support::fwd_env_of_t<Env>...>) {
            return signatures<execution::support::fwd_env_of_t<Env>...>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    auto get_env() const noexcept { return empty_env{}; }

    template <execution::receiver Rcvr>
        requires execution::sender_in<exact_sender, execution::env_of_t<Rcvr>> &&
                 execution::receiver_of<Rcvr, execution::completion_signatures_of_t<
                                                  exact_sender, execution::env_of_t<Rcvr>>> &&
                 execution::support::connectable_in<
                     chunk_sender_t, execution::support::fwd_env_of_t<execution::env_of_t<Rcvr>>> &&
                 std::constructible_from<std::decay_t<Rcvr>, Rcvr>
    auto connect(Rcvr&& receiver) const noexcept(noexcept(operation<std::decay_t<Rcvr>>{
        *object, buffer, std::forward<Rcvr>(receiver)})) {
        return operation<std::decay_t<Rcvr>>{*object, buffer, std::forward<Rcvr>(receiver)};
    }
};

} // namespace detail

struct async_read_t {
    auto operator()(detail::member_readable auto& object,
                    std::span<std::byte> buffer) const noexcept {
        return detail::exact_sender{&object, buffer};
    }

    auto operator()(sender auto&& source, detail::member_readable auto& object) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)>) {
        return execution::let_value(std::forward<decltype(source)>(source),
                                    [&object](std::span<std::byte> buffer) noexcept {
                                        return async_read_t{}(object, buffer);
                                    });
    }

    auto operator()(detail::member_readable auto& object) const noexcept {
        return execution::support::sender_adaptor_binding{
            [&object](sender auto&& source) noexcept(
                noexcept(async_read_t{}(std::forward<decltype(source)>(source), object))) {
                return async_read_t{}(std::forward<decltype(source)>(source), object);
            }};
    }
};
inline constexpr async_read_t async_read{};

struct async_write_t {
    auto operator()(detail::member_writable auto& object,
                    std::span<const std::byte> buffer) const noexcept {
        return detail::exact_sender{&object, buffer};
    }

    auto operator()(sender auto&& source, detail::member_writable auto& object) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)>) {
        return execution::let_value(std::forward<decltype(source)>(source),
                                    [&object](std::span<const std::byte> buffer) noexcept {
                                        return async_write_t{}(object, buffer);
                                    });
    }

    auto operator()(detail::member_writable auto& object) const noexcept {
        return execution::support::sender_adaptor_binding{
            [&object](sender auto&& source) noexcept(
                noexcept(async_write_t{}(std::forward<decltype(source)>(source), object))) {
                return async_write_t{}(std::forward<decltype(source)>(source), object);
            }};
    }
};
inline constexpr async_write_t async_write{};

// Prefer the endpoint's native query; otherwise compose exact write then read.
// Success acknowledges the whole command and response. Transaction guarantees
// come from the endpoint; the composed fallback does not preserve bus ownership
// or repeated START. Native queries are submitted once, without generic retries.
struct async_query_t {
    auto operator()(sender auto&& source, detail::query_endpoint auto& object) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)>) {
        if constexpr (detail::member_queryable<decltype(object)>) {
            return execution::let_value(
                std::forward<decltype(source)>(source),
                [&object](
                    std::span<const std::byte> command,
                    std::span<std::byte>
                        response) noexcept(noexcept(auto(object.async_query(command, response)))) {
                    return object.async_query(command, response);
                });
        } else {
            return execution::let_value(
                std::forward<decltype(source)>(source),
                [&object](std::span<const std::byte> command,
                          std::span<std::byte> response) noexcept {
                    return execution::let_value(
                        io::async_write(object, command),
                        [&object, response] noexcept { return io::async_read(object, response); });
                });
        }
    }

    auto operator()(detail::query_endpoint auto& object, std::span<const std::byte> command,
                    std::span<std::byte> response) const noexcept {
        return (*this)(execution::just(command, response), object);
    }

    auto operator()(detail::query_endpoint auto& object) const noexcept {
        return execution::support::sender_adaptor_binding{
            [&object](sender auto&& source) noexcept(
                noexcept(async_query_t{}(std::forward<decltype(source)>(source), object))) {
                return async_query_t{}(std::forward<decltype(source)>(source), object);
            }};
    }
};
inline constexpr async_query_t async_query{};

} // namespace esp::execution::ext::io
