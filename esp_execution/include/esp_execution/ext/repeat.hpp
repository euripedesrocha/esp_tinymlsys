// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <atomic>
#include <concepts>
#include <contracts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/completion_scheduler.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/connect.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/support/operation_state_storage.hpp"
#include "esp_execution/support/sender_adaptor.hpp"
#include "esp_execution/value_types.hpp"

namespace esp::execution::ext {
namespace detail::repeat {

template <class Sender, class Receiver>
concept lvalue_member_connectable = requires(Sender& source, Receiver&& receiver) {
    { source.connect(std::forward<Receiver>(receiver)) } -> operation_state;
};

// Borrows the predecessor owned by the parent operation; copying copies only its address.
template <execution::sender Sender> class sender_reference {
public:
    using sender_concept = sender_tag;

    template <class Self, class... Environment>
        requires(sizeof...(Environment) <= 1)
    static consteval auto get_completion_signatures() {
        return execution::get_completion_signatures<Sender, Environment...>();
    }

    constexpr explicit sender_reference(Sender& source) noexcept
        : source_(std::addressof(source)) {}

    sender_reference(Sender&&) = delete ("a sender reference must borrow an existing lvalue");

    constexpr decltype(auto) get_env() const noexcept {
        return execution::get_env(std::as_const(*source_));
    }

    constexpr auto connect(receiver auto&& receiver) const
        noexcept(noexcept(source_->connect(std::forward<decltype(receiver)>(receiver))))
        requires lvalue_member_connectable<Sender, decltype(receiver)>
    {
        return source_->connect(std::forward<decltype(receiver)>(receiver));
    }

private:
    Sender* source_;
};

template <class Sender, class Environment = empty_env>
concept lvalue_connectable =
    sender<Sender> &&
    execution::support::connectable_in<sender_reference<std::remove_cvref_t<Sender>>, Environment>;

template <class Sender, class Environment>
using iteration_signatures = execution::support::completion_signatures_cat_t<
    completion_signatures_of_t<Sender, Environment>,
    std::conditional_t<
        execution::support::nothrow_connectable_in<sender_reference<Sender>, Environment>,
        execution::completion_signatures<>,
        execution::completion_signatures<set_error_t(std::exception_ptr)>>>;

template <class Error>
concept storable_error =
    std::same_as<Error, std::decay_t<Error>> && std::is_nothrow_move_constructible_v<Error> &&
    std::is_nothrow_destructible_v<Error>;

template <class Sender, class Environment = empty_env>
concept compatible = sender_in<Sender, Environment> && lvalue_connectable<Sender, Environment> &&
                     execution::support::all_selected_completion_signatures_satisfy_v<
                         completion_signatures_of_t<Sender, Environment>, set_error_t,
                         []<class Error> { return storable_error<Error>; }> &&
                     execution::support::count_completion_signatures_v<
                         completion_signatures_of_t<Sender, Environment>, set_value_t> != 0;

template <class Control>
concept repetition_control =
    execution::support::movable_value<Control> && requires(const Control& control) {
        typename std::bool_constant<Control::can_complete>;
        { control.complete_before_start() } noexcept -> std::same_as<bool>;
    };

template <class Control, class Sender, class Environment = empty_env>
concept control_for =
    sender_in<Sender, Environment> && repetition_control<Control> &&
    execution::support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Sender, Environment>, set_value_t, []<class... Arguments> {
            return requires(Control& control) {
                {
                    control.complete_after_value(std::declval<Arguments>()...)
                } -> std::same_as<bool>;
            };
        }>;

template <class Control, class Sender, class Environment>
inline constexpr bool control_nothrow_for =
    execution::support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Sender, Environment>, set_value_t, []<class... Arguments> {
            return requires(Control& control) {
                {
                    control.complete_after_value(std::declval<Arguments>()...)
                } noexcept -> std::same_as<bool>;
            };
        }>;

template <class Sender, class Control, class Environment>
using control_iteration_signatures = execution::support::completion_signatures_cat_t<
    iteration_signatures<Sender, Environment>,
    std::conditional_t<control_nothrow_for<Control, Sender, Environment>,
                       execution::completion_signatures<>,
                       execution::completion_signatures<set_error_t(std::exception_ptr)>>>;

template <class Sender, class Control, class Environment = empty_env>
concept repeat_compatible =
    compatible<Sender, Environment> && control_for<Control, Sender, Environment>;

template <class Signature> struct error_alternative {
    using type = execution::support::type_list<>;
};

template <class Error> struct error_alternative<set_error_t(Error)> {
    using type = execution::support::type_list<std::decay_t<Error>>;
};

template <class... Signatures>
using error_variant_t =
    execution::support::concat_unique_into_t<std::variant,
                                             execution::support::type_list<std::monostate>,
                                             typename error_alternative<Signatures>::type...>;

template <class Error>
concept storable_error_argument = storable_error<std::decay_t<Error>> &&
                                  std::is_nothrow_constructible_v<std::decay_t<Error>, Error&&>;

template <class Error, class Storage>
concept error_storable_in = requires(Storage& storage, Error&& error) {
    { storage.emplace(std::forward<Error>(error)) } noexcept -> std::same_as<void>;
};

template <class Signatures> class pending_error {
public:
    template <class Error>
    void emplace(Error&&) noexcept = delete ("the sender advertises no error completions");

    void complete(auto&) noexcept { std::unreachable(); }
};

template <class... Signatures>
    requires(execution::support::count_completion_signatures_v<completion_signatures<Signatures...>,
                                                               set_error_t> != 0)
class pending_error<completion_signatures<Signatures...>> {
public:
    template <storable_error_argument Error>
        requires(std::same_as<set_error_t(std::decay_t<Error>), Signatures> || ...)
    void emplace(Error&& error) noexcept {
        storage_.template emplace<std::decay_t<Error>>(std::forward<Error>(error));
    }

    void complete(auto& receiver) noexcept {
        contract_assert(!std::holds_alternative<std::monostate>(storage_));
        std::visit(
            [this, &receiver](auto& active) noexcept {
                using active_type = std::decay_t<decltype(active)>;
                if constexpr (std::same_as<active_type, std::monostate>) {
                    std::unreachable();
                } else {
                    auto error = std::move(active);
                    storage_.template emplace<std::monostate>();
                    execution::set_error(std::move(receiver), std::move(error));
                }
            },
            storage_);
    }

private:
    error_variant_t<Signatures...> storage_{};
};

struct forever_control {
    static constexpr bool can_complete = false;

    constexpr bool complete_before_start() const noexcept { return false; }

    constexpr bool complete_after_value(auto&&...) noexcept { return false; }
};

class count_control {
public:
    static constexpr bool can_complete = true;

    constexpr explicit count_control(std::size_t remaining) noexcept : remaining_(remaining) {}

    constexpr bool complete_before_start() const noexcept { return remaining_ == 0; }

    constexpr bool complete_after_value(auto&&...) noexcept { return --remaining_ == 0; }

private:
    std::size_t remaining_;
};

template <execution::support::movable_value Predicate> class predicate_control {
public:
    static constexpr bool can_complete = true;

    constexpr explicit predicate_control(Predicate predicate) noexcept(
        std::is_nothrow_move_constructible_v<Predicate>)
        : predicate_(std::move(predicate)) {}

    constexpr bool complete_before_start() const noexcept { return false; }

    constexpr bool complete_after_value(auto&&... values) noexcept(
        std::is_nothrow_invocable_r_v<bool, Predicate&, decltype(values)...>)
        requires std::is_invocable_r_v<bool, Predicate&, decltype(values)...>
    {
        return std::invoke(predicate_, std::forward<decltype(values)>(values)...);
    }

private:
    Predicate predicate_;
};

template <class...> using no_value_signatures = execution::completion_signatures<>;

template <execution::sender Sender, repetition_control Control> class sender {
public:
    using sender_concept = sender_tag;

    template <class Self, class... Environment>
        requires(sizeof...(Environment) <= 1)
    static consteval auto get_completion_signatures() {
        using env = execution::support::env_or_empty_t<Environment...>;
        if constexpr (sizeof...(Environment) == 0 && dependent_sender<Sender>) {
            throw dependent_sender_error{};
        } else if constexpr (repeat_compatible<Sender, Control, env>) {
            return execution::transform_completion_signatures<
                control_iteration_signatures<Sender, Control, env>,
                std::conditional_t<Control::can_complete,
                                   execution::completion_signatures<set_value_t()>,
                                   execution::completion_signatures<>>,
                no_value_signatures>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    constexpr sender(Sender source,
                     Control control) noexcept(std::is_nothrow_move_constructible_v<Sender> &&
                                               std::is_nothrow_move_constructible_v<Control>)
        : source_(std::move(source)), control_(std::move(control)) {}

    constexpr decltype(auto) get_env() const noexcept(noexcept(execution::get_env(source_))) {
        // Control may finish before starting a child, and the processing loop
        // may deliver a terminal completion on a different execution agent.
        return execution::support::hide_completion_scheduler_attributes<set_value_t, set_error_t,
                                                                        set_stopped_t>(source_);
    }

private:
    template <class Receiver>
    class operation : public execution::support::immovable_operation<operation<Receiver>> {
        Sender source_;
        [[no_unique_address]] Receiver receiver_;
        Control control_;

        using child_signatures = control_iteration_signatures<Sender, Control, env_of_t<Receiver>>;
        using error_storage = pending_error<child_signatures>;

        class repeat_receiver {
        public:
            using receiver_concept = receiver_tag;

            constexpr explicit repeat_receiver(operation* parent) noexcept : parent_(parent) {}

            constexpr decltype(auto) get_env() const
                noexcept(noexcept(execution::get_env(std::declval<const Receiver&>()))) {
                return execution::get_env(parent_->receiver_);
            }

            constexpr void set_value(auto&&... values) && noexcept {
                parent_->complete_iteration(std::forward<decltype(values)>(values)...);
            }

            constexpr void set_error(auto&& error) && noexcept
                requires error_storable_in<decltype(error), error_storage>
            {
                parent_->complete_error(std::forward<decltype(error)>(error));
            }

            constexpr void set_stopped() && noexcept { parent_->complete_stopped(); }

        private:
            operation* parent_;
        };

        using child_operation = decltype(execution::connect(
            std::declval<sender_reference<Sender>>(), std::declval<repeat_receiver>()));

        using request_type = std::uint8_t;
        static constexpr request_type processing = 1U << 0;
        static constexpr request_type iteration_pending = 1U << 1;
        static constexpr request_type value_completed = 1U << 2;
        static constexpr request_type error_completed = 1U << 3;
        static constexpr request_type stopped_completed = 1U << 4;
        static constexpr request_type terminal_completion =
            value_completed | error_completed | stopped_completed;

    public:
        constexpr operation(Sender source, Receiver receiver, Control control) noexcept(
            std::is_nothrow_move_constructible_v<Sender> &&
            std::is_nothrow_move_constructible_v<Receiver> &&
            std::is_nothrow_move_constructible_v<Control>)
            : source_(std::move(source)), receiver_(std::move(receiver)),
              control_(std::move(control)) {}

        void start() & noexcept {
            if (control_.complete_before_start()) {
                request(value_completed);
                return;
            }
            request(iteration_pending);
        }

    private:
        void request(request_type event) noexcept {
            const auto previous =
                requested_.fetch_or(event | processing, std::memory_order_acq_rel);
            if ((previous & processing) == 0) {
                process_pending();
            }
        }

        void process_pending() noexcept {
            while (true) {
                const auto pending_requests = requested_.load(std::memory_order_acquire);
                if ((pending_requests & terminal_completion) != 0) {
                    deliver_terminal(pending_requests);
                    return;
                }

                if ((pending_requests & iteration_pending) != 0) {
                    requested_.fetch_and(static_cast<request_type>(~iteration_pending),
                                         std::memory_order_acq_rel);
                    auto connect_child = [this]() -> child_operation& {
                        return child_.emplace_from([this] {
                            return execution::connect(sender_reference{source_},
                                                      repeat_receiver{this});
                        });
                    };
                    if constexpr (noexcept(
                                      execution::connect(std::declval<sender_reference<Sender>>(),
                                                         repeat_receiver{this}))) {
                        execution::start(connect_child());
                    } else {
                        child_operation* child;
                        try {
                            child = &connect_child();
                        } catch (...) {
                            complete_error(std::current_exception());
                            continue;
                        }
                        execution::start(*child);
                    }
                    continue;
                }

                auto expected = processing;
                if (requested_.compare_exchange_weak(expected, 0, std::memory_order_release,
                                                     std::memory_order_acquire)) {
                    return;
                }
            }
        }

        void complete_iteration(auto&&... values) noexcept {
            if constexpr (noexcept(control_.complete_after_value(
                              std::forward<decltype(values)>(values)...))) {
                if (control_.complete_after_value(std::forward<decltype(values)>(values)...)) {
                    request(value_completed);
                } else {
                    request(iteration_pending);
                }
            } else {
                bool done = false;
                try {
                    done = control_.complete_after_value(std::forward<decltype(values)>(values)...);
                } catch (...) {
                    complete_error(std::current_exception());
                    return;
                }
                if (done) {
                    request(value_completed);
                } else {
                    request(iteration_pending);
                }
            }
        }

        void complete_error(auto&& error) noexcept {
            error_.emplace(std::forward<decltype(error)>(error));
            request(error_completed);
        }

        void complete_stopped() noexcept { request(stopped_completed); }

        void deliver_terminal(request_type state) noexcept {
            if constexpr (Control::can_complete) {
                if ((state & value_completed) != 0) {
                    execution::set_value(std::move(receiver_));
                    return;
                }
            }
            if constexpr (execution::support::count_completion_signatures_v<child_signatures,
                                                                            set_error_t> != 0) {
                if ((state & error_completed) != 0) {
                    error_.complete(receiver_);
                    return;
                }
            }
            if constexpr (execution::sends_stopped<Sender, env_of_t<Receiver>>) {
                if ((state & stopped_completed) != 0) {
                    execution::set_stopped(std::move(receiver_));
                    return;
                }
            }
            std::unreachable();
        }

        execution::support::operation_state_storage<child_operation> child_;
        [[no_unique_address]] error_storage error_;
        std::atomic<request_type> requested_{0};
    };

public:
    constexpr auto connect(this auto&& self, execution::receiver auto receiver) noexcept(
        noexcept(operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                               std::move(receiver),
                                               std::forward_like<decltype(self)>(self.control_)}))
        requires std::constructible_from<
                     Sender, decltype(std::forward_like<decltype(self)>(self.source_))> &&
                 std::constructible_from<
                     Control, decltype(std::forward_like<decltype(self)>(self.control_))> &&
                 execution::sender_in<decltype(self), execution::env_of_t<decltype(receiver)>> &&
                 execution::receiver_of<
                     decltype(receiver),
                     execution::completion_signatures_of_t<
                         decltype(self), execution::env_of_t<decltype(receiver)>>> &&
                 std::constructible_from<std::decay_t<decltype(receiver)>, decltype(receiver)>
    {
        return operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                             std::move(receiver),
                                             std::forward_like<decltype(self)>(self.control_)};
    }

private:
    Sender source_;
    Control control_;
};

template <class Sender, class Control>
constexpr auto make_sender(Sender&& source, Control&& control) noexcept(
    std::is_nothrow_constructible_v<std::decay_t<Sender>, Sender> &&
    std::is_nothrow_constructible_v<std::decay_t<Control>, Control>)
    -> sender<std::decay_t<Sender>, std::decay_t<Control>> {
    return {std::forward<Sender>(source), std::forward<Control>(control)};
}

} // namespace detail::repeat

struct repeat_t {
    constexpr auto operator()(sender auto&& source) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)>)
        -> detail::repeat::sender<std::decay_t<decltype(source)>, detail::repeat::forever_control> {
        return detail::repeat::make_sender(std::forward<decltype(source)>(source),
                                           detail::repeat::forever_control{});
    }

    constexpr auto operator()() const noexcept {
        return execution::support::sender_adaptor_binding{std::bind_back(*this)};
    }
};

struct repeat_until_t {
    constexpr auto operator()(sender auto&& source,
                              execution::support::movable_value auto&& predicate) const
        noexcept(
            std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)> &&
            std::is_nothrow_constructible_v<std::decay_t<decltype(predicate)>, decltype(predicate)>)
            -> detail::repeat::sender<
                std::decay_t<decltype(source)>,
                detail::repeat::predicate_control<std::decay_t<decltype(predicate)>>> {
        return detail::repeat::make_sender(
            std::forward<decltype(source)>(source),
            detail::repeat::predicate_control{std::forward<decltype(predicate)>(predicate)});
    }

    constexpr auto operator()(execution::support::movable_value auto&& predicate) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(predicate)>, decltype(predicate)>) {
        return execution::support::sender_adaptor_binding{
            std::bind_back(*this, std::forward<decltype(predicate)>(predicate))};
    }
};

struct repeat_n_t {
    constexpr auto operator()(sender auto&& source, std::size_t count) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)>)
        -> detail::repeat::sender<std::decay_t<decltype(source)>, detail::repeat::count_control> {
        return detail::repeat::make_sender(std::forward<decltype(source)>(source),
                                           detail::repeat::count_control{count});
    }

    constexpr auto operator()(std::size_t count) const noexcept {
        return execution::support::sender_adaptor_binding{std::bind_back(*this, count)};
    }
};

inline constexpr repeat_t repeat{};
inline constexpr repeat_until_t repeat_until{};
inline constexpr repeat_n_t repeat_n{};

} // namespace esp::execution::ext
