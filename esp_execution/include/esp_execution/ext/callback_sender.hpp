// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/meta.hpp"

namespace esp::execution::ext {

namespace detail::callback {

template <class Signatures>
concept supported_signatures =
    execution::support::is_completion_signatures<Signatures> &&
    execution::support::all_completion_signatures_satisfy_v<Signatures, []<class Signature> {
        return execution::support::completion_signature_matches_tag_v<Signature, set_value_t> ||
               execution::support::completion_signature_matches_tag_v<Signature, set_error_t> ||
               execution::support::completion_signature_matches_tag_v<Signature, set_stopped_t>;
    }>;

} // namespace detail::callback

template <detail::callback::supported_signatures Signatures> class callback_completion_ref {
    using unique_signatures = execution::support::completion_signatures_cat_t<Signatures>;

    template <class Signature> struct completion_entry;
    template <class Tag, class... Values> struct completion_entry<Tag(Values...)> {
        void (*invoke)(void*, Values&&...) noexcept;

        void operator()(void* receiver, Tag, Values... values) const noexcept {
            invoke(receiver, std::forward<Values>(values)...);
        }

        template <class Receiver>
        constexpr explicit completion_entry(std::type_identity<Receiver>) noexcept
            : invoke([](void* receiver, Values&&... values) noexcept {
                  Tag{}(std::move(*static_cast<Receiver*>(receiver)),
                        std::forward<Values>(values)...);
              }) {}
    };

    template <class SignatureSet> struct completion_overloads;
    template <class... Entries>
    struct completion_overloads<execution::completion_signatures<Entries...>>
        : completion_entry<Entries>... {
        using completion_entry<Entries>::operator()...;

        template <class Receiver>
        constexpr explicit completion_overloads(std::type_identity<Receiver> receiver_type) noexcept
            : completion_entry<Entries>(receiver_type)... {}
    };

    using overloads_type = completion_overloads<unique_signatures>;

    void* receiver_;
    overloads_type complete_;

public:
    template <execution::receiver_of<Signatures> Receiver>
        requires std::same_as<Receiver, std::remove_cv_t<Receiver>>
    explicit callback_completion_ref(Receiver& receiver) noexcept
        : receiver_(std::addressof(receiver)), complete_(std::type_identity<Receiver>{}) {}

    void set_value(auto&&... values) const noexcept
        requires requires(const overloads_type& overloads, void* receiver) {
            {
                overloads(receiver, set_value_t{}, std::forward<decltype(values)>(values)...)
            } noexcept;
        }
    {
        complete_(receiver_, set_value_t{}, std::forward<decltype(values)>(values)...);
    }

    void set_error(auto&& error) const noexcept
        requires requires(const overloads_type& overloads, void* receiver) {
            { overloads(receiver, set_error_t{}, std::forward<decltype(error)>(error)) } noexcept;
        }
    {
        complete_(receiver_, set_error_t{}, std::forward<decltype(error)>(error));
    }

    void set_stopped() const noexcept
        requires requires(const overloads_type& overloads, void* receiver) {
            { overloads(receiver, set_stopped_t{}) } noexcept;
        }
    {
        complete_(receiver_, set_stopped_t{});
    }
};

/** A backend activates one request and delivers one terminal completion. */
template <class Backend>
concept callback_source =
    requires(Backend& backend,
             const callback_completion_ref<typename Backend::completion_signatures>& completion) {
        { backend.start(completion) } noexcept -> std::same_as<void>;
    };

namespace detail::callback {

template <class Request>
concept callback_request =
    requires { typename Request::state_type; } && callback_source<typename Request::state_type> &&
    std::constructible_from<typename Request::state_type, Request>;

template <class Request> struct sender {
    using state_type = typename Request::state_type;

private:
    template <class Receiver> struct receiver_storage {
        using signatures = typename state_type::completion_signatures;

        Receiver receiver_;
        callback_completion_ref<signatures> endpoint_{receiver_};

        explicit receiver_storage(Receiver receiver) noexcept(
            std::is_nothrow_move_constructible_v<Receiver>)
            : receiver_(std::move(receiver)) {}
    };

    template <class Receiver> class operation : private receiver_storage<Receiver> {
        using base = receiver_storage<Receiver>;

        state_type state_;

    public:
        using operation_state_concept = operation_state_tag;

        operation(Receiver receiver, auto&& request) noexcept(
            std::is_nothrow_move_constructible_v<Receiver> &&
            std::is_nothrow_constructible_v<state_type, decltype(request)>)
            : base(std::move(receiver)), state_(std::forward<decltype(request)>(request)) {}
        operation(const operation&) = delete;
        operation(operation&&) = delete;

        void start() & noexcept { state_.start(std::as_const(this->endpoint_)); }
    };

public:
    using sender_concept = sender_tag;
    template <class Env> using completion_signatures = typename state_type::completion_signatures;

    Request request;

    auto connect(execution::receiver auto receiver) const& noexcept(
        std::is_nothrow_constructible_v<state_type, const Request&> &&
        std::is_nothrow_move_constructible_v<decltype(receiver)>)
        requires std::constructible_from<state_type, const Request&> &&
                 execution::receiver_of<decltype(receiver),
                                        completion_signatures<env_of_t<decltype(receiver)>>>
    {
        return operation<decltype(receiver)>{std::move(receiver), request};
    }

    auto connect(execution::receiver auto receiver) && noexcept(
        std::is_nothrow_constructible_v<state_type, Request> &&
        std::is_nothrow_move_constructible_v<decltype(receiver)>)
        requires execution::receiver_of<decltype(receiver),
                                        completion_signatures<env_of_t<decltype(receiver)>>>
    {
        return operation<decltype(receiver)>{std::move(receiver), std::move(request)};
    }
};

} // namespace detail::callback

struct from_callback_t {
    auto operator()(execution::support::movable_value auto&& request) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(request)>, decltype(request)>)
        requires detail::callback::callback_request<std::decay_t<decltype(request)>>
    {
        return detail::callback::sender<std::decay_t<decltype(request)>>{
            std::forward<decltype(request)>(request)};
    }
};

inline constexpr from_callback_t from_callback{};

} // namespace esp::execution::ext
