// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <exception>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/completion_scheduler.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/completion_storage.hpp"
#include "esp_execution/support/connect.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/operation_state_storage.hpp"
#include "esp_execution/support/sender_adaptor.hpp"

namespace esp::execution {
namespace detail::let {

template <class SelectedTag, class Sender, class Callable, class... Env>
concept compatible =
    sender_in<Sender, Env...> &&
    support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Sender, Env...>, SelectedTag, []<class... Arguments> {
            return (std::constructible_from<std::decay_t<Arguments>, Arguments> && ...) &&
                requires(Callable && callable, std::decay_t<Arguments> & ... arguments)
            {
                {std::invoke(std::forward<Callable>(callable), arguments...)}->sender_in<Env...>;
            };
        }>;

template <class SelectedTag, class Sender, class Callable>
concept has_dependent_child =
    sender_in<Sender> && !compatible<SelectedTag, Sender, Callable> &&
    support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Sender>, SelectedTag, []<class... Arguments> {
            if constexpr ((std::constructible_from<std::decay_t<Arguments>, Arguments> && ...) &&
                          requires(Callable&& callable, std::decay_t<Arguments>&... arguments) {
                              {
                                  std::invoke(std::forward<Callable>(callable), arguments...)
                              } -> execution::sender;
                          }) {
                using child = std::invoke_result_t<Callable&&, std::decay_t<Arguments>&...>;
                return sender_in<child> || dependent_sender<child>;
            } else {
                return false;
            }
        }>;

template <class Callable, class Receiver, class... Arguments>
inline constexpr bool binding_nothrow =
    (std::is_nothrow_constructible_v<std::decay_t<Arguments>, Arguments> && ...) &&
    std::is_nothrow_invocable_v<Callable&&, std::decay_t<Arguments>&...> && requires {
        {
            execution::connect(
                std::declval<std::invoke_result_t<Callable&&, std::decay_t<Arguments> & ...>>(),
                std::declval<Receiver>())
        } noexcept;
    };

template <class SelectedTag, execution::sender Sender, support::movable_value Callable>
class sender {
    template <class Receiver> struct operation_storage {
        [[no_unique_address]] Receiver receiver_;
        [[no_unique_address]] Callable callable_;

        operation_storage(Receiver receiver, Callable callable) noexcept(
            std::is_nothrow_move_constructible_v<Receiver> &&
            std::is_nothrow_move_constructible_v<Callable>)
            : receiver_(std::move(receiver)), callable_(std::move(callable)) {}
    };

    template <class Receiver>
    class operation : public support::immovable_operation<operation<Receiver>>,
                      private operation_storage<Receiver> {
        using base = operation_storage<Receiver>;

        class child_receiver {
        public:
            using receiver_concept = receiver_tag;
            operation* parent;

            auto get_env() const noexcept -> support::fwd_env_of_t<env_of_t<Receiver>> {
                return support::fwd_env_of(parent->receiver_);
            }
            void set_value(auto&&... values) && noexcept {
                execution::set_value(std::move(parent->receiver_),
                                     std::forward<decltype(values)>(values)...);
            }
            void set_error(auto&& error) && noexcept {
                execution::set_error(std::move(parent->receiver_),
                                     std::forward<decltype(error)>(error));
            }
            void set_stopped() && noexcept { execution::set_stopped(std::move(parent->receiver_)); }
        };

        template <class... Arguments> struct branch_values {
            std::tuple<Arguments...> values;

            explicit branch_values(auto&&... incoming)
                : values(std::forward<decltype(incoming)>(incoming)...) {}
        };

        template <class Arguments> struct branch;

        template <class... Arguments>
        struct branch<std::tuple<Arguments...>> : branch_values<Arguments...> {
            using values_base = branch_values<Arguments...>;
            using child_sender = std::invoke_result_t<Callable&&, Arguments&...>;
            using child_operation = decltype(execution::connect(std::declval<child_sender>(),
                                                                std::declval<child_receiver>()));
            static constexpr bool start_nothrow =
                std::is_nothrow_invocable_v<Callable&&, Arguments&...> &&
                noexcept(execution::connect(std::declval<child_sender>(),
                                            std::declval<child_receiver>()));
            support::operation_state_storage<child_operation> child;

            explicit branch(auto&&... incoming)
                : values_base(std::forward<decltype(incoming)>(incoming)...) {}

            void start(operation& parent) noexcept(start_nothrow) {
                auto& child_state = child.emplace_from([&]() noexcept(start_nothrow) {
                    return std::apply(
                        [&](auto&... stored) noexcept(start_nothrow) {
                            return execution::connect(
                                std::invoke(std::move(parent.callable_), stored...),
                                child_receiver{&parent});
                        },
                        this->values);
                });
                execution::start(child_state);
                // Completion may have destroyed parent and this branch.
            }
        };

        class upstream_receiver {
            void bind_and_start(auto&&... arguments) noexcept {
                using selected = branch<std::tuple<std::decay_t<decltype(arguments)>...>>;
                constexpr bool nothrow =
                    binding_nothrow<Callable, child_receiver, decltype(arguments)...>;
                auto bind = [&]() noexcept(nothrow) {
                    auto& state = parent->branches_.template emplace<selected>(
                        std::forward<decltype(arguments)>(arguments)...);
                    state.start(*parent);
                };
                if constexpr (nothrow) {
                    bind();
                } else {
                    try {
                        bind();
                    } catch (...) {
                        execution::set_error(std::move(parent->receiver_),
                                             std::current_exception());
                    }
                }
            }

        public:
            using receiver_concept = receiver_tag;
            operation* parent;

            auto get_env() const noexcept -> support::fwd_env_of_t<env_of_t<Receiver>> {
                return support::fwd_env_of(parent->receiver_);
            }
            void set_value(auto&&... values) && noexcept {
                if constexpr (std::same_as<SelectedTag, set_value_t>) {
                    bind_and_start(std::forward<decltype(values)>(values)...);
                } else {
                    execution::set_value(std::move(parent->receiver_),
                                         std::forward<decltype(values)>(values)...);
                }
            }
            void set_error(auto&& error) && noexcept {
                if constexpr (std::same_as<SelectedTag, set_error_t>) {
                    bind_and_start(std::forward<decltype(error)>(error));
                } else {
                    execution::set_error(std::move(parent->receiver_),
                                         std::forward<decltype(error)>(error));
                }
            }
            void set_stopped() && noexcept {
                if constexpr (std::same_as<SelectedTag, set_stopped_t>) {
                    bind_and_start();
                } else {
                    execution::set_stopped(std::move(parent->receiver_));
                }
            }
        };

        using upstream_operation =
            decltype(execution::connect(std::declval<Sender>(), std::declval<upstream_receiver>()));
        upstream_operation upstream_;
        // Branches die before upstream, so both input and source state remain
        // alive for any child-operation destructor.
        support::completion_storage_t<
            completion_signatures_of_t<Sender, support::fwd_env_of_t<env_of_t<Receiver>>>,
            []<class Tag, class... Arguments> {
                if constexpr (std::same_as<Tag, SelectedTag>) {
                    return std::type_identity<branch<std::tuple<std::decay_t<Arguments>...>>>{};
                } else {
                    return std::type_identity<std::monostate>{};
                }
            }>
            branches_;

    public:
        operation(Sender source, Receiver receiver,
                  Callable callable) noexcept(std::is_nothrow_move_constructible_v<Receiver> &&
                                              std::is_nothrow_move_constructible_v<Callable> &&
                                              noexcept(execution::connect(std::declval<Sender>(),
                                                                          upstream_receiver{})))
            : base(std::move(receiver), std::move(callable)),
              upstream_(execution::connect(std::move(source), upstream_receiver{this})) {}

        void start() & noexcept { execution::start(upstream_); }
    };

public:
    using sender_concept = sender_tag;

    template <class Self, class... Env>
        requires(sizeof...(Env) <= 1)
    static consteval auto get_completion_signatures() {
        if constexpr (sizeof...(Env) == 0 && (dependent_sender<Sender> ||
                                              has_dependent_child<SelectedTag, Sender, Callable>)) {
            throw dependent_sender_error{};
        } else if constexpr (compatible<SelectedTag, Sender, Callable,
                                        support::fwd_env_of_t<Env>...>) {
            using probe_env = support::fwd_env_of_t<support::env_or_empty_t<Env...>>;
            return support::map_completion_signatures_t<
                completion_signatures_of_t<Sender, support::fwd_env_of_t<Env>...>,
                []<class Tag, class... Arguments> {
                    if constexpr (std::same_as<Tag, SelectedTag>) {
                        using child_sender =
                            std::invoke_result_t<Callable&&, std::decay_t<Arguments>&...>;
                        using errors = std::conditional_t<
                            binding_nothrow<Callable, support::connect_probe_receiver<probe_env>,
                                            Arguments...>,
                            execution::completion_signatures<>,
                            execution::completion_signatures<set_error_t(std::exception_ptr)>>;
                        return std::type_identity<support::completion_signatures_cat_t<
                            completion_signatures_of_t<child_sender, support::fwd_env_of_t<Env>...>,
                            errors>>{};
                    } else {
                        return std::type_identity<
                            execution::completion_signatures<Tag(Arguments...)>>{};
                    }
                }>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    constexpr sender(Sender source,
                     Callable callable) noexcept(std::is_nothrow_move_constructible_v<Sender> &&
                                                 std::is_nothrow_move_constructible_v<Callable>)
        : source_(std::move(source)), callable_(std::move(callable)) {}

    decltype(auto) get_env() const noexcept {
        // The sender returned by the callable may deliver a value, error, or
        // stopped completion on a different execution resource. The source's
        // completion schedulers therefore cannot describe this sender's outcomes.
        return support::hide_completion_scheduler_attributes<set_value_t, set_error_t,
                                                             set_stopped_t>(source_);
    }

    auto connect(this auto&& self, receiver_for_sender<sender> auto receiver) noexcept(
        noexcept(operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                               std::move(receiver),
                                               std::forward_like<decltype(self)>(self.callable_)}))
        requires std::constructible_from<
                     Sender, decltype(std::forward_like<decltype(self)>(self.source_))> &&
                 std::constructible_from<
                     Callable, decltype(std::forward_like<decltype(self)>(self.callable_))>
    {
        return operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                             std::move(receiver),
                                             std::forward_like<decltype(self)>(self.callable_)};
    }

private:
    Sender source_;
    Callable callable_;
};

template <class SelectedTag> struct adaptor {
    constexpr auto operator()(execution::sender auto&& source,
                              support::movable_value auto&& callable) const
        noexcept(
            std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)> &&
            std::is_nothrow_constructible_v<std::decay_t<decltype(callable)>, decltype(callable)>)
            -> sender<SelectedTag, std::decay_t<decltype(source)>,
                      std::decay_t<decltype(callable)>> {
        return {std::forward<decltype(source)>(source), std::forward<decltype(callable)>(callable)};
    }

    constexpr auto operator()(support::movable_value auto&& callable) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(callable)>, decltype(callable)>) {
        return support::sender_adaptor_binding{
            std::bind_back(*this, std::forward<decltype(callable)>(callable))};
    }
};

} // namespace detail::let

// C++26 [exec.let]: dependent sender adaptors for the value, error, and stopped channels.
// The callable receives references to decayed completion arguments retained in the
// operation state, not transient arguments. Child state is destroyed before those
// retained inputs and before the upstream operation. Exceptions from retaining inputs,
// invoking the callable, or connecting its sender become exception_ptr errors.
using let_value_t = detail::let::adaptor<set_value_t>;
using let_error_t = detail::let::adaptor<set_error_t>;
using let_stopped_t = detail::let::adaptor<set_stopped_t>;

inline constexpr let_value_t let_value{};
inline constexpr let_error_t let_error{};
inline constexpr let_stopped_t let_stopped{};

} // namespace esp::execution
