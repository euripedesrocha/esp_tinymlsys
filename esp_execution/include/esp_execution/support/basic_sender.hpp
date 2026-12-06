// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <cstddef>
#include <functional>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/support/operation_state.hpp"

namespace esp::execution::support {

// P2300R10 [exec.snd.expos] + C++26 [exec.getcomplsigs] (P3557R3):
// basic-sender / basic-operation / basic-receiver / impls-for foundation,
// kept in support/ depending only on public P2300/C++26 CPOs and concepts so
// ext/ senders remain independent when standard adaptors migrate to GCC's
// <execution>. impls_for is strictly limited to the five standard hooks
// (get_attrs, get_env, get_state, start, complete).

struct empty_data {};

template <std::size_t Index, class Type> struct product_element {
    Type value;
};

// Guard [[no_unique_address]] with is_move_constructible_v: GCC 16 can reject
// guaranteed copy elision into [[no_unique_address]] immovable empty members.
template <std::size_t Index, class Type>
    requires(std::is_empty_v<Type> && std::is_move_constructible_v<Type>)
struct product_element<Index, Type> {
    [[no_unique_address]] Type value;
};

template <class Indices, class... Types> struct product_storage;

template <std::size_t... Indices, class... Types>
struct product_storage<std::index_sequence<Indices...>, Types...>
    : product_element<Indices, Types>... {
    template <std::size_t Index>
        requires(Index < sizeof...(Types))
    constexpr decltype(auto) get(this auto&& self) noexcept {
        return (std::forward<decltype(self)>(self).product_element<Index, Types...[Index]>::value);
    }

    template <class Self, class Fn>
        requires std::invocable<Fn, decltype(std::declval<Self>().template get<Indices>())...>
    constexpr decltype(auto) apply(this Self&& self, Fn&& fn) noexcept(
        std::is_nothrow_invocable_v<Fn,
                                    decltype(std::declval<Self>().template get<Indices>())...>) {
        return std::invoke(std::forward<Fn>(fn),
                           std::forward<Self>(self).template get<Indices>()...);
    }
};

template <class... Types>
using product_type = product_storage<std::index_sequence_for<Types...>, Types...>;

template <class Sndr>
using tag_of_t = std::remove_cvref_t<decltype(std::declval<Sndr>().template get<0>())>;

template <class Sndr> using data_of_t = decltype(std::declval<Sndr>().template get<1>());

template <class Sndr, std::size_t Index = 0>
using child_type = decltype(std::declval<Sndr>().template get<Index + 2>());

constexpr decltype(auto) get_data(auto&& sndr) noexcept {
    return std::forward<decltype(sndr)>(sndr).template get<1>();
}

template <std::size_t Index = 0> constexpr decltype(auto) get_child(auto&& sndr) noexcept {
    return std::forward<decltype(sndr)>(sndr).template get<Index + 2>();
}

template <class Sndr> using indices_for = typename std::remove_cvref_t<Sndr>::indices_for;

template <class Tag, class Sndr, class... Env> struct completion_signatures_for_impl;

template <class Sndr, class... Env>
    requires(sizeof...(Env) <= 1) && (std::destructible<Env> && ...) &&
            requires { completion_signatures_for_impl<tag_of_t<Sndr>, Sndr, Env...>::get(); }
consteval auto completion_signatures_for() {
    return completion_signatures_for_impl<tag_of_t<Sndr>, Sndr, Env...>::get();
}

struct default_impls {
    static constexpr auto get_attrs = [](const auto&,
                                         const auto&... child) noexcept -> decltype(auto) {
        if constexpr (sizeof...(child) == 1) {
            return (support::fwd_env_of(child), ...);
        } else {
            return empty_env{};
        }
    };

    static constexpr auto get_env = [](auto, auto&, const auto& rcvr) noexcept -> decltype(auto) {
        return support::fwd_env_of(rcvr);
    };

    static constexpr auto get_state = [](auto&& sndr, auto&) noexcept -> decltype(auto) {
        return support::get_data(std::forward<decltype(sndr)>(sndr));
    };

    static constexpr auto start = [](auto&, auto&, auto&... ops) noexcept -> void {
        (execution::start(ops), ...);
    };

    static constexpr auto complete =
        []<class Index, class Rcvr, class Tag, class... Args>(Index, auto&, Rcvr& rcvr, Tag tag,
                                                              Args&&... args) noexcept -> void
        requires std::invocable<Tag, Rcvr, Args...>
    {
        static_assert(Index::value == 0,
                      "default_impls::complete only supports single-child senders");
        std::invoke(std::move(tag), std::move(rcvr), std::forward<Args>(args)...);
    };
};

template <class Tag> struct impls_for : default_impls {};

template <class Sndr, class Rcvr>
using state_type =
    std::decay_t<std::invoke_result_t<decltype(impls_for<tag_of_t<Sndr>>::get_state), Sndr, Rcvr&>>;

template <class Index, class Sndr, class Rcvr>
using env_type = std::invoke_result_t<decltype(impls_for<tag_of_t<Sndr>>::get_env), Index,
                                      state_type<Sndr, Rcvr>&, const Rcvr&>;

template <class State, class Init>
concept state_initializable_from =
    (std::same_as<State, std::remove_cv_t<Init>> && !std::is_reference_v<Init>) ||
    std::constructible_from<State, Init>;

template <class State, class Init>
inline constexpr bool nothrow_state_initializable_from = [] {
    if constexpr (std::same_as<State, std::remove_cv_t<Init>> && !std::is_reference_v<Init>) {
        return true;
    } else {
        return std::is_nothrow_constructible_v<State, Init>;
    }
}();

template <class Sndr, class Rcvr>
struct basic_state : immovable_operation<basic_state<Sndr, Rcvr>> {
    using state_init_t =
        std::invoke_result_t<decltype(impls_for<tag_of_t<Sndr>>::get_state), Sndr, Rcvr&>;

    [[no_unique_address]] Rcvr rcvr;
    state_type<Sndr, Rcvr> state;

    constexpr basic_state(Sndr&& sndr, auto&& receiver) noexcept(
        std::is_nothrow_constructible_v<Rcvr, decltype(receiver)> &&
        std::is_nothrow_invocable_v<decltype(impls_for<tag_of_t<Sndr>>::get_state), Sndr, Rcvr&> &&
        nothrow_state_initializable_from<state_type<Sndr, Rcvr>, state_init_t>)
        requires std::constructible_from<Rcvr, decltype(receiver)> &&
                     state_initializable_from<state_type<Sndr, Rcvr>, state_init_t>
        : rcvr(std::forward<decltype(receiver)>(receiver)),
          state(impls_for<tag_of_t<Sndr>>::get_state(std::forward<Sndr>(sndr), this->rcvr)) {}
};

// Guard [[no_unique_address]] with is_move_constructible_v for GCC 16
// guaranteed copy elision into empty immovable states.
template <class Sndr, class Rcvr>
    requires(std::is_empty_v<state_type<Sndr, Rcvr>> &&
             std::is_move_constructible_v<state_type<Sndr, Rcvr>>)
struct basic_state<Sndr, Rcvr> : immovable_operation<basic_state<Sndr, Rcvr>> {
    using state_init_t =
        std::invoke_result_t<decltype(impls_for<tag_of_t<Sndr>>::get_state), Sndr, Rcvr&>;

    [[no_unique_address]] Rcvr rcvr;
    [[no_unique_address]] state_type<Sndr, Rcvr> state;

    constexpr basic_state(Sndr&& sndr, auto&& receiver) noexcept(
        std::is_nothrow_constructible_v<Rcvr, decltype(receiver)> &&
        std::is_nothrow_invocable_v<decltype(impls_for<tag_of_t<Sndr>>::get_state), Sndr, Rcvr&> &&
        nothrow_state_initializable_from<state_type<Sndr, Rcvr>, state_init_t>)
        requires std::constructible_from<Rcvr, decltype(receiver)> &&
                     state_initializable_from<state_type<Sndr, Rcvr>, state_init_t>
        : rcvr(std::forward<decltype(receiver)>(receiver)),
          state(impls_for<tag_of_t<Sndr>>::get_state(std::forward<Sndr>(sndr), this->rcvr)) {}
};

template <class Sndr, class Rcvr, class Index>
    requires valid_template_application<env_type, Index, Sndr, Rcvr>
struct basic_receiver {
    using receiver_concept = receiver_tag;
    using tag_t = tag_of_t<Sndr>;
    using state_t = state_type<Sndr, Rcvr>;

    static constexpr const auto& complete = impls_for<tag_t>::complete;

    basic_state<Sndr, Rcvr>* op = nullptr;

    constexpr auto get_env() const noexcept -> env_type<Index, Sndr, Rcvr> {
        return impls_for<tag_t>::get_env(Index{}, op->state, std::as_const(op->rcvr));
    }

    constexpr void set_value(auto&&... args) && noexcept
        requires std::invocable<decltype(complete), Index, state_t&, Rcvr&, set_value_t,
                                decltype(args)...>
    {
        complete(Index{}, op->state, op->rcvr, set_value_t{},
                 std::forward<decltype(args)>(args)...);
    }

    constexpr void set_error(auto&& error) && noexcept
        requires std::invocable<decltype(complete), Index, state_t&, Rcvr&, set_error_t,
                                decltype(error)>
    {
        complete(Index{}, op->state, op->rcvr, set_error_t{}, std::forward<decltype(error)>(error));
    }

    constexpr void set_stopped() && noexcept
        requires std::invocable<decltype(complete), Index, state_t&, Rcvr&, set_stopped_t>
    {
        complete(Index{}, op->state, op->rcvr, set_stopped_t{});
    }
};

inline constexpr auto connect_all =
    []<class Sndr, class Rcvr, std::size_t... Is>(
        basic_state<Sndr, Rcvr>* op, std::type_identity_t<Sndr>&& sndr,
        std::index_sequence<
            Is...>) noexcept((noexcept(execution::
                                           connect(
                                               std::forward_like<Sndr>(sndr.template get<Is + 2>()),
                                               basic_receiver<
                                                   Sndr, Rcvr,
                                                   std::integral_constant<std::size_t, Is>>{
                                                   op})) &&...))
    requires(requires {
        execution::connect(std::forward_like<Sndr>(sndr.template get<Is + 2>()),
                           basic_receiver<Sndr, Rcvr, std::integral_constant<std::size_t, Is>>{op});
    } && ...)
{
    return product_type<decltype(execution::connect(
        std::forward_like<Sndr>(sndr.template get<Is + 2>()),
        basic_receiver<Sndr, Rcvr, std::integral_constant<std::size_t, Is>>{op}))...>{
        {execution::connect(
            std::forward_like<Sndr>(sndr.template get<Is + 2>()),
            basic_receiver<Sndr, Rcvr, std::integral_constant<std::size_t, Is>>{op})}...};
};

template <class Sndr, class Rcvr>
using connect_all_result =
    std::invoke_result_t<decltype(connect_all), basic_state<Sndr, Rcvr>*, Sndr, indices_for<Sndr>>;

template <class Sndr, class Rcvr>
    requires valid_template_application<state_type, Sndr, Rcvr> &&
             valid_template_application<connect_all_result, Sndr, Rcvr>
struct basic_operation : basic_state<Sndr, Rcvr> {
    using tag_t = tag_of_t<Sndr>;

    connect_all_result<Sndr, Rcvr> inner_ops;

    constexpr basic_operation(Sndr&& sndr, auto&& receiver) noexcept(
        std::is_nothrow_constructible_v<basic_state<Sndr, Rcvr>, Sndr, decltype(receiver)> &&
        noexcept(connect_all(static_cast<basic_state<Sndr, Rcvr>*>(nullptr),
                             std::forward<Sndr>(sndr), indices_for<Sndr>{})))
        requires std::constructible_from<basic_state<Sndr, Rcvr>, Sndr, decltype(receiver)>
        : basic_state<Sndr, Rcvr>(std::forward<Sndr>(sndr),
                                  std::forward<decltype(receiver)>(receiver)),
          inner_ops(connect_all(this, std::forward<Sndr>(sndr), indices_for<Sndr>{})) {}

    constexpr void start() & noexcept {
        inner_ops.apply([this](auto&... ops) noexcept {
            static_assert(
                std::is_nothrow_invocable_v<decltype(impls_for<tag_t>::start),
                                            state_type<Sndr, Rcvr>&, Rcvr&, decltype(ops)...>,
                "impls_for<Tag>::start must be noexcept");
            impls_for<tag_t>::start(this->state, this->rcvr, ops...);
        });
    }
};

template <class Sndr, class Rcvr>
    requires valid_template_application<state_type, Sndr, Rcvr> &&
             valid_template_application<connect_all_result, Sndr, Rcvr> &&
             std::same_as<indices_for<Sndr>, std::index_sequence<>>
struct basic_operation<Sndr, Rcvr> : basic_state<Sndr, Rcvr> {
    using tag_t = tag_of_t<Sndr>;

    constexpr basic_operation(Sndr&& sndr, auto&& receiver) noexcept(
        std::is_nothrow_constructible_v<basic_state<Sndr, Rcvr>, Sndr, decltype(receiver)>)
        requires std::constructible_from<basic_state<Sndr, Rcvr>, Sndr, decltype(receiver)>
        : basic_state<Sndr, Rcvr>(std::forward<Sndr>(sndr),
                                  std::forward<decltype(receiver)>(receiver)) {}

    constexpr void start() & noexcept {
        static_assert(std::is_nothrow_invocable_v<decltype(impls_for<tag_t>::start),
                                                  state_type<Sndr, Rcvr>&, Rcvr&>,
                      "impls_for<Tag>::start must be noexcept");
        impls_for<tag_t>::start(this->state, this->rcvr);
    }
};

template <class Tag, class Data = empty_data, class... Children>
struct basic_sender : product_type<Tag, Data, Children...> {
    using sender_concept = sender_tag;
    using indices_for = std::index_sequence_for<Children...>;

    template <class Self, class... Env>
        requires std::same_as<std::remove_cvref_t<Self>, basic_sender> && (sizeof...(Env) <= 1) &&
                 (std::destructible<Env> && ...) &&
                 requires { completion_signatures_for<Self, Env...>(); }
    static consteval auto get_completion_signatures() {
        return completion_signatures_for<Self, Env...>();
    }

    constexpr decltype(auto) get_env() const
        noexcept(std::is_nothrow_invocable_v<decltype(impls_for<Tag>::get_attrs), const Data&,
                                             const Children&...>)
        requires std::invocable<decltype(impls_for<Tag>::get_attrs), const Data&,
                                const Children&...>
    {
        return [this]<std::size_t... Is>(std::index_sequence<Is...>) noexcept(
                   std::is_nothrow_invocable_v<decltype(impls_for<Tag>::get_attrs), const Data&,
                                               const Children&...>) -> decltype(auto) {
            return impls_for<Tag>::get_attrs(this->template get<1>(),
                                             this->template get<Is + 2>()...);
        }(indices_for{});
    }

    template <class Self, execution::receiver Rcvr>
        requires std::same_as<std::remove_cvref_t<Self>, basic_sender> &&
                 execution::sender_in<Self, execution::env_of_t<Rcvr>> &&
                 execution::receiver_of<Rcvr, execution::completion_signatures_of_t<
                                                  Self, execution::env_of_t<Rcvr>>> &&
                 std::constructible_from<basic_operation<Self, std::decay_t<Rcvr>>, Self, Rcvr>
    constexpr auto connect(this Self&& self, Rcvr&& rcvr) noexcept(
        std::is_nothrow_constructible_v<basic_operation<Self, std::decay_t<Rcvr>>, Self, Rcvr>)
        -> basic_operation<Self, std::decay_t<Rcvr>> {
        return basic_operation<Self, std::decay_t<Rcvr>>{std::forward<Self>(self),
                                                         std::forward<Rcvr>(rcvr)};
    }
};

template <std::semiregular Tag, movable_value Data = empty_data, execution::sender... Children>
constexpr auto make_sender(Tag tag, Data&& data = {}, Children&&... children) noexcept(
    std::is_nothrow_move_constructible_v<Tag> &&
    std::is_nothrow_constructible_v<std::decay_t<Data>, Data> &&
    (std::is_nothrow_constructible_v<std::decay_t<Children>, Children> && ...))
    -> basic_sender<Tag, std::decay_t<Data>, std::decay_t<Children>...> {
    return basic_sender<Tag, std::decay_t<Data>, std::decay_t<Children>...>{
        {{std::move(tag)},
         {std::decay_t<Data>(std::forward<Data>(data))},
         {std::decay_t<Children>(std::forward<Children>(children))}...}};
}

} // namespace esp::execution::support

namespace std {

template <std::size_t... Indices, class... Types>
struct tuple_size<
    esp::execution::support::product_storage<std::index_sequence<Indices...>, Types...>>
    : std::integral_constant<std::size_t, sizeof...(Types)> {};

template <std::size_t Index, std::size_t... Indices, class... Types>
    requires(Index < sizeof...(Types))
struct tuple_element<
    Index, esp::execution::support::product_storage<std::index_sequence<Indices...>, Types...>> {
    using type = Types...[Index];
};

template <class Tag, class Data, class... Children>
struct tuple_size<esp::execution::support::basic_sender<Tag, Data, Children...>>
    : std::integral_constant<std::size_t, 2U + sizeof...(Children)> {};

template <std::size_t Index, class Tag, class Data, class... Children>
    requires(Index < 2U + sizeof...(Children))
struct tuple_element<Index, esp::execution::support::basic_sender<Tag, Data, Children...>> {
    using type =
        typename tuple_element<Index,
                               esp::execution::support::product_type<Tag, Data, Children...>>::type;
};

} // namespace std
