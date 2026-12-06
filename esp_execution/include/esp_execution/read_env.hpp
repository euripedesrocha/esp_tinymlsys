// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <exception>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/support/operation_state.hpp"

namespace esp::execution {

namespace detail {

template <class Query, class Env>
concept env_readable_with =
    requires(const Query& query, const std::remove_reference_t<Env>& env) { auto(query(env)); };

template <support::movable_value Query> class read_env_sender {
    template <class Receiver>
    class operation : public support::immovable_operation<operation<Receiver>> {
        [[no_unique_address]] Query query_;
        [[no_unique_address]] Receiver receiver_;

    public:
        template <class QueryArg, class ReceiverArg>
            requires std::constructible_from<Query, QueryArg> &&
                         std::constructible_from<Receiver, ReceiverArg>
        constexpr operation(QueryArg&& query, ReceiverArg&& receiver) noexcept(
            std::is_nothrow_constructible_v<Query, QueryArg> &&
            std::is_nothrow_constructible_v<Receiver, ReceiverArg>)
            : query_(std::forward<QueryArg>(query)),
              receiver_(std::forward<ReceiverArg>(receiver)) {}

        constexpr void start() & noexcept {
            if constexpr (noexcept(auto(query_(execution::get_env(receiver_))))) {
                execution::set_value(std::move(receiver_),
                                     auto(query_(execution::get_env(receiver_))));
            } else {
                try {
                    execution::set_value(std::move(receiver_),
                                         auto(query_(execution::get_env(receiver_))));
                } catch (...) {
                    execution::set_error(std::move(receiver_), std::current_exception());
                }
            }
        }
    };

    [[no_unique_address]] Query query_;

public:
    using sender_concept = sender_tag;

    template <class Self, class... Env>
        requires(sizeof...(Env) <= 1)
    static consteval auto get_completion_signatures() {
        if constexpr (sizeof...(Env) == 0) {
            throw dependent_sender_error{};
        } else if constexpr ((env_readable_with<Query, Env> && ...)) {
            using result_type = decltype(auto(std::declval<const Query&>()(
                std::declval<const std::remove_reference_t<Env>&>()...)));
            if constexpr (noexcept(auto(std::declval<const Query&>()(
                              std::declval<const std::remove_reference_t<Env>&>()...)))) {
                return completion_signatures<set_value_t(result_type)>{};
            } else {
                return completion_signatures<set_value_t(result_type),
                                             set_error_t(std::exception_ptr)>{};
            }
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    template <class QueryArg>
        requires std::constructible_from<Query, QueryArg>
    constexpr explicit read_env_sender(QueryArg&& query) noexcept(
        std::is_nothrow_constructible_v<Query, QueryArg>)
        : query_(std::forward<QueryArg>(query)) {}

    // Completes synchronously where started without switching execution contexts.
    constexpr auto affine(this auto&& self) noexcept(
        std::is_nothrow_constructible_v<read_env_sender, decltype(self)>) -> read_env_sender
        requires std::constructible_from<read_env_sender, decltype(self)>
    {
        return std::forward<decltype(self)>(self);
    }

    template <class Self, receiver Receiver>
        requires sender_in<Self, env_of_t<Receiver>> &&
                 receiver_of<Receiver, completion_signatures_of_t<Self, env_of_t<Receiver>>> &&
                 std::constructible_from<
                     Query, decltype(std::forward_like<Self>(std::declval<Query&>()))> &&
                 std::constructible_from<std::decay_t<Receiver>, Receiver>
    constexpr auto connect(this Self&& self, Receiver&& receiver) noexcept(
        std::is_nothrow_constructible_v<Query, decltype(std::forward_like<Self>(self.query_))> &&
        std::is_nothrow_constructible_v<std::decay_t<Receiver>, Receiver>)
        -> operation<std::decay_t<Receiver>> {
        return {std::forward_like<Self>(self.query_), std::forward<Receiver>(receiver)};
    }
};

} // namespace detail

// C++26 [exec.read.env]: queries the connected receiver's environment and completes with its value.
struct read_env_t {
    constexpr auto operator()(support::movable_value auto&& query) const
        noexcept(std::is_nothrow_constructible_v<std::decay_t<decltype(query)>, decltype(query)>)
            -> detail::read_env_sender<std::decay_t<decltype(query)>> {
        return detail::read_env_sender<std::decay_t<decltype(query)>>{
            std::forward<decltype(query)>(query)};
    }
};

inline constexpr read_env_t read_env{};

} // namespace esp::execution
