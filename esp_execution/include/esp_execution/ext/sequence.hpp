// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <new>
#include <tuple>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/connect.hpp"
#include "esp_execution/support/sender_adaptor.hpp"

namespace esp::execution::ext {
namespace detail::sequence {

template <class Sender, class Env = empty_env>
concept empty_value_sender_in =
    sender_in<Sender, Env> && execution::support::all_selected_completion_signatures_satisfy_v<
                                  completion_signatures_of_t<Sender, Env>, set_value_t,
                                  []<class... Values> { return sizeof...(Values) == 0; }>;

template <class Env, class... Senders>
    requires(sizeof...(Senders) >= 2U)
consteval bool check_compatible() {
    constexpr std::size_t last = sizeof...(Senders) - 1U;
    return sender_in<Senders...[last], Env> &&
           []<std::size_t... Prefix>(std::index_sequence<Prefix...>) {
               return (empty_value_sender_in<Senders...[Prefix], Env> && ...);
           }(std::make_index_sequence<last>{});
}

template <class Env, class... Senders>
concept compatible = (sizeof...(Senders) >= 2U) && check_compatible<Env, Senders...>();

template <class Env, class PrefixIndices, class... Senders> struct combined_signatures;

template <class Env, std::size_t... Prefix, class... Senders>
struct combined_signatures<Env, std::index_sequence<Prefix...>, Senders...> {
    using late_connect_error = std::conditional_t<
        (execution::support::nothrow_connectable_in<Senders...[Prefix + 1U], Env> && ...),
        execution::completion_signatures<>,
        execution::completion_signatures<set_error_t(std::exception_ptr)>>;
    using type = execution::support::completion_signatures_cat_t<
        execution::support::remove_completion_signatures_for_t<
            completion_signatures_of_t<Senders...[Prefix], Env>, set_value_t>...,
        completion_signatures_of_t<Senders...[sizeof...(Prefix)], Env>, late_connect_error>;
};

// Sequential action sender: runs stages 0..N-1 strictly in order, short-circuiting
// on error/stopped and forwarding the final stage's value completion. Because stage
// lifetimes are mutually exclusive, one inline buffer sized to max(sizeof(stage_i))
// holds the active stage; stage 0 is connected during connect() so its connect errors
// propagate normally, and stages 1..N-1 are connected only if prior stages succeed.
template <execution::sender First, execution::sender... Rest>
    requires(sizeof...(Rest) >= 1U)
class sender {
    static constexpr std::size_t count = 1U + sizeof...(Rest);
    using rest_tuple = std::tuple<Rest...>;

    template <std::size_t Index>
    using stage_sender_t = decltype([] {
        if constexpr (Index == 0U) {
            return std::type_identity<First>{};
        } else {
            return std::type_identity<Rest... [Index - 1U]> {};
        }
    }())::type;

    template <class Receiver>
    class operation : public execution::support::immovable_operation<operation<Receiver>> {
        template <std::size_t Index> struct step_receiver {
            using receiver_concept = receiver_tag;
            operation* parent;

            constexpr decltype(auto) get_env() const noexcept {
                return execution::get_env(parent->receiver_);
            }

            constexpr void set_value(auto&&... values) && noexcept
                requires(Index + 1U == count || sizeof...(values) == 0U)
            {
                if constexpr (Index + 1U < count) {
                    parent->template start_stage<Index + 1U>();
                } else {
                    execution::set_value(std::move(parent->receiver_),
                                         std::forward<decltype(values)>(values)...);
                }
            }

            constexpr void set_error(auto&& error) && noexcept {
                execution::set_error(std::move(parent->receiver_),
                                     std::forward<decltype(error)>(error));
            }

            constexpr void set_stopped() && noexcept {
                execution::set_stopped(std::move(parent->receiver_));
            }
        };

        template <std::size_t Index>
        using stage_operation_t = decltype(execution::connect(std::declval<stage_sender_t<Index>>(),
                                                              step_receiver<Index>{}));

        static constexpr std::size_t storage_size =
            []<std::size_t... Indices>(std::index_sequence<Indices...>) {
                return std::max({sizeof(stage_operation_t<Indices>)...});
            }(std::make_index_sequence<count>{});

        static constexpr std::size_t storage_alignment =
            []<std::size_t... Indices>(std::index_sequence<Indices...>) {
                return std::max({alignof(stage_operation_t<Indices>)...});
            }(std::make_index_sequence<count>{});

        [[no_unique_address]] Receiver receiver_;
        [[no_unique_address]] rest_tuple rest_;
        alignas(storage_alignment) std::byte storage_[storage_size];
        void (*destroy_)(void*) noexcept = nullptr;

        void reset() noexcept {
            if (destroy_ != nullptr) {
                auto destroy = std::exchange(destroy_, nullptr);
                destroy(storage_);
            }
        }

        template <std::size_t Index>
        auto emplace_stage(stage_sender_t<Index>&& stage_sender) noexcept(
            noexcept(execution::connect(std::move(stage_sender), step_receiver<Index>{this})))
            -> stage_operation_t<Index>& {
            using op_type = stage_operation_t<Index>;
            auto* op = ::new (static_cast<void*>(storage_))
                op_type(execution::connect(std::move(stage_sender), step_receiver<Index>{this}));
            destroy_ = [](void* ptr) noexcept {
                std::destroy_at(std::launder(static_cast<op_type*>(ptr)));
            };
            return *op;
        }

        template <std::size_t Index>
            requires(Index >= 1U)
        void start_stage() noexcept {
            reset();
            using op_type = stage_operation_t<Index>;
            static constexpr bool connect_nothrow = noexcept(execution::connect(
                std::get<Index - 1U>(std::move(rest_)), step_receiver<Index>{this}));
            op_type* op = nullptr;
            if constexpr (connect_nothrow) {
                op = std::addressof(emplace_stage<Index>(std::get<Index - 1U>(std::move(rest_))));
            } else {
                try {
                    op = std::addressof(
                        emplace_stage<Index>(std::get<Index - 1U>(std::move(rest_))));
                } catch (...) {
                    execution::set_error(std::move(receiver_), std::current_exception());
                    return;
                }
            }
            execution::start(*op);
        }

    public:
        operation(First first, auto&& rest, execution::receiver auto&& receiver) noexcept(
            std::is_nothrow_constructible_v<Receiver, decltype(receiver)> &&
            std::is_nothrow_constructible_v<rest_tuple, decltype(rest)> &&
            noexcept(execution::connect(std::move(first), step_receiver<0U>{})))
            : receiver_(std::forward<decltype(receiver)>(receiver)),
              rest_(std::forward<decltype(rest)>(rest)) {
            emplace_stage<0U>(std::move(first));
        }

        ~operation() { reset(); }

        void start() & noexcept {
            execution::start(*std::launder(reinterpret_cast<stage_operation_t<0U>*>(storage_)));
        }
    };

    [[no_unique_address]] First first_;
    [[no_unique_address]] rest_tuple rest_;

public:
    using sender_concept = sender_tag;

    template <class Self, class... Env>
        requires(sizeof...(Env) <= 1)
    static consteval auto get_completion_signatures() {
        using env = execution::support::env_or_empty_t<Env...>;
        if constexpr (sizeof...(Env) == 0 &&
                      (dependent_sender<First> || (dependent_sender<Rest> || ...))) {
            throw dependent_sender_error{};
        } else if constexpr (compatible<env, First, Rest...>) {
            return typename combined_signatures<env, std::make_index_sequence<count - 1U>, First,
                                                Rest...>::type{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    constexpr explicit sender(First first,
                              Rest... rest) noexcept(std::is_nothrow_move_constructible_v<First> &&
                                                     (std::is_nothrow_move_constructible_v<Rest> &&
                                                      ...))
        : first_(std::move(first)), rest_(std::move(rest)...) {}

    constexpr auto get_env() const noexcept -> empty_env { return {}; }

    auto connect(this auto&& self, execution::receiver auto&& receiver) noexcept(
        std::is_nothrow_constructible_v<First,
                                        decltype(std::forward_like<decltype(self)>(self.first_))> &&
        noexcept(operation<std::decay_t<decltype(receiver)>>{
            std::forward_like<decltype(self)>(self.first_),
            std::forward_like<decltype(self)>(self.rest_),
            std::forward<decltype(receiver)>(receiver)}))
        requires std::constructible_from<
                     First, decltype(std::forward_like<decltype(self)>(self.first_))> &&
                 std::constructible_from<rest_tuple,
                                         decltype(std::forward_like<decltype(self)>(self.rest_))> &&
                 execution::sender_in<decltype(self), execution::env_of_t<decltype(receiver)>> &&
                 execution::receiver_of<
                     decltype(receiver),
                     execution::completion_signatures_of_t<
                         decltype(self), execution::env_of_t<decltype(receiver)>>> &&
                 std::constructible_from<std::decay_t<decltype(receiver)>, decltype(receiver)>
    {
        return operation<std::decay_t<decltype(receiver)>>{
            std::forward_like<decltype(self)>(self.first_),
            std::forward_like<decltype(self)>(self.rest_),
            std::forward<decltype(receiver)>(receiver)};
    }
};

} // namespace detail::sequence

// Run senders sequentially in one flat operation state, requiring empty value
// completions from earlier steps and forwarding the final sender's value completion.
struct sequence_t {
    constexpr auto operator()(execution::sender auto&& first, execution::sender auto&& second,
                              execution::sender auto&&... rest) const
        noexcept(
            std::is_nothrow_constructible_v<std::decay_t<decltype(first)>, decltype(first)> &&
            std::is_nothrow_constructible_v<std::decay_t<decltype(second)>, decltype(second)> &&
            (std::is_nothrow_constructible_v<std::decay_t<decltype(rest)>, decltype(rest)> && ...))
            -> detail::sequence::sender<std::decay_t<decltype(first)>,
                                        std::decay_t<decltype(second)>,
                                        std::decay_t<decltype(rest)>...> {
        return detail::sequence::sender<std::decay_t<decltype(first)>,
                                        std::decay_t<decltype(second)>,
                                        std::decay_t<decltype(rest)>...>{
            std::forward<decltype(first)>(first), std::forward<decltype(second)>(second),
            std::forward<decltype(rest)>(rest)...};
    }

    constexpr auto operator()(execution::sender auto&& next) const
        noexcept(std::is_nothrow_constructible_v<std::decay_t<decltype(next)>, decltype(next)>) {
        return execution::support::sender_adaptor_binding{
            std::bind_back(*this, std::forward<decltype(next)>(next)),
        };
    }
};

inline constexpr sequence_t sequence{};

} // namespace esp::execution::ext
