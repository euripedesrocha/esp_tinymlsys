// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/completion_scheduler.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/completion_storage.hpp"
#include "esp_execution/support/scheduler.hpp"

namespace esp::execution {
namespace detail::affine {

template <class Sender>
concept has_member_affine = requires(Sender&& source) {
    { std::forward<Sender>(source).affine() } -> execution::sender;
};

template <class Source, class Env>
concept member_affine_sender_in =
    has_member_affine<Source> && sender_in<decltype(std::declval<Source>().affine()), Env>;

template <class Source, class Env>
concept inline_affine_sender_in =
    (!has_member_affine<Source>) &&
    std::same_as<support::start_scheduler_of_t<Env>, inline_scheduler> && sender_in<Source, Env>;

template <class Source, class Env>
concept rescheduled_affine_sender_in =
    (!has_member_affine<Source>) &&
    (!std::same_as<support::start_scheduler_of_t<Env>, inline_scheduler>) &&
    sender_in<Source, Env> &&
    support::storable_completions<completion_signatures_of_t<Source, Env>>;

template <class Env, class Source>
concept compatible_env =
    support::has_infallible_start_scheduler<Env> &&
    (member_affine_sender_in<Source, Env> || inline_affine_sender_in<Source, Env> ||
     rescheduled_affine_sender_in<Source, Env>);

template <class Source, class Env> consteval auto adapted_completion_signatures_for() {
    if constexpr (has_member_affine<Source>) {
        using adapted = decltype(std::declval<Source>().affine());
        return std::type_identity<completion_signatures_of_t<adapted, Env>>{};
    } else if constexpr (std::same_as<support::start_scheduler_of_t<Env>, inline_scheduler>) {
        return std::type_identity<completion_signatures_of_t<Source, Env>>{};
    } else {
        return std::type_identity<
            support::decayed_completion_signatures_t<completion_signatures_of_t<Source, Env>>>{};
    }
}

template <class Source, class Scheduler, class Env>
concept same_value_scheduler_only =
    support::has_completion_scheduler<Source, set_value_t> &&
    std::same_as<support::completion_scheduler_of_t<Source, set_value_t>, Scheduler> &&
    support::all_completion_signatures_satisfy_v<
        completion_signatures_of_t<Source, Env>, []<class Signature> {
            return support::completion_signature_matches_tag_v<Signature, set_value_t>;
        }>;

template <execution::sender Source> class sender {
    template <class Receiver, class Scheduler>
    class reschedule_operation
        : public support::immovable_operation<reschedule_operation<Receiver, Scheduler>> {
        using env_type = env_of_t<Receiver>;

        static auto should_skip_reschedule(const Source& source, const Receiver& receiver) noexcept
            -> bool
            requires same_value_scheduler_only<Source, Scheduler, env_type>
        {
            return execution::get_completion_scheduler<set_value_t>(execution::get_env(source)) ==
                   execution::get_start_scheduler(execution::get_env(receiver));
        }

        static constexpr auto should_skip_reschedule(const Source&, const Receiver&) noexcept
            -> bool {
            return false;
        }

        [[no_unique_address]] Receiver receiver_;
        support::completion_storage_t<completion_signatures_of_t<Source, env_type>,
                                      support::store_completion>
            result_{};
        bool skip_reschedule_{false};

        struct scheduled_receiver {
            using receiver_concept = receiver_tag;
            reschedule_operation* parent;

            decltype(auto) get_env() const noexcept {
                return execution::get_env(parent->receiver_);
            }
            void set_value() && noexcept { parent->deliver(); }
        };

        struct upstream_receiver {
            using receiver_concept = receiver_tag;
            reschedule_operation* parent;

            decltype(auto) get_env() const noexcept {
                return execution::get_env(parent->receiver_);
            }
            void set_value(auto&&... values) && noexcept
                requires same_value_scheduler_only<Source, Scheduler, env_type>
            {
                if (parent->skip_reschedule_) {
                    execution::set_value(std::move(parent->receiver_),
                                         std::forward<decltype(values)>(values)...);
                    return;
                }
                parent->transfer(set_value_t{}, std::forward<decltype(values)>(values)...);
            }
            void set_value(auto&&... values) && noexcept {
                parent->transfer(set_value_t{}, std::forward<decltype(values)>(values)...);
            }
            void set_error(auto&& error) && noexcept {
                parent->transfer(set_error_t{}, std::forward<decltype(error)>(error));
            }
            void set_stopped() && noexcept { parent->transfer(set_stopped_t{}); }
        };

        using scheduled_operation = decltype(execution::connect(
            execution::schedule(std::declval<Scheduler>()), std::declval<scheduled_receiver>()));
        using upstream_operation =
            decltype(execution::connect(std::declval<Source>(), std::declval<upstream_receiver>()));

        scheduled_operation scheduled_;
        upstream_operation upstream_;

        void transfer(auto tag, auto&&... values) noexcept {
            using result_type = std::tuple<decltype(tag), std::decay_t<decltype(values)>...>;
            result_.template emplace<result_type>(tag, std::forward<decltype(values)>(values)...);
            execution::start(scheduled_);
        }

        void deliver() noexcept {
            std::visit(
                [this](auto& stored) noexcept {
                    if constexpr (!std::same_as<std::decay_t<decltype(stored)>, std::monostate>) {
                        auto result = std::move(stored);
                        std::apply(
                            [this](auto tag, auto&... values) noexcept {
                                tag(std::move(receiver_), std::move(values)...);
                            },
                            result);
                    }
                },
                result_);
        }

    public:
        reschedule_operation(Source source, Receiver receiver) noexcept(
            std::is_nothrow_move_constructible_v<Receiver> &&
            noexcept(execution::connect(execution::schedule(std::declval<Scheduler>()),
                                        scheduled_receiver{nullptr})) &&
            noexcept(execution::connect(std::move(source), upstream_receiver{nullptr})))
            : receiver_(std::move(receiver)),
              skip_reschedule_(should_skip_reschedule(source, receiver_)),
              scheduled_(execution::connect(execution::schedule(execution::get_start_scheduler(
                                                execution::get_env(receiver_))),
                                            scheduled_receiver{this})),
              upstream_(execution::connect(std::move(source), upstream_receiver{this})) {}

        void start() & noexcept { execution::start(upstream_); }
    };

    Source source_;

public:
    using sender_concept = sender_tag;

    template <class Self, class... Env>
        requires(sizeof...(Env) <= 1)
    static consteval auto get_completion_signatures() {
        if constexpr (sizeof...(Env) == 0) {
            throw dependent_sender_error{};
        } else if constexpr (compatible_env<Env...[0], Source>) {
            return
                typename decltype(adapted_completion_signatures_for<Source, Env...[0]>())::type{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    constexpr explicit sender(Source source) noexcept(std::is_nothrow_move_constructible_v<Source>)
        : source_(std::move(source)) {}

    constexpr auto get_env() const noexcept {
        return support::hide_completion_scheduler_attributes<set_value_t, set_error_t,
                                                             set_stopped_t>(source_);
    }

    // affine(affine(s)) is idempotent.
    constexpr auto
    affine(this auto&& self) noexcept(std::is_nothrow_constructible_v<sender, decltype(self)>)
        -> sender
        requires std::constructible_from<sender, decltype(self)>
    {
        return std::forward<decltype(self)>(self);
    }

    template <class SourceRef, class Rcvr>
    static consteval auto connect_is_nothrow() noexcept -> bool {
        using rcvr_type = std::decay_t<Rcvr>;
        using start_sched = support::start_scheduler_of_t<env_of_t<Rcvr>>;
        if constexpr (has_member_affine<SourceRef>) {
            return noexcept(
                execution::connect(std::declval<SourceRef>().affine(), std::declval<Rcvr>()));
        } else if constexpr (std::same_as<start_sched, inline_scheduler>) {
            return noexcept(execution::connect(std::declval<SourceRef>(), std::declval<Rcvr>()));
        } else {
            return noexcept(reschedule_operation<rcvr_type, start_sched>{std::declval<SourceRef>(),
                                                                         std::declval<Rcvr>()});
        }
    }

    auto connect(this auto&& self, detail::receiver_for_sender<sender> auto&& receiver) noexcept(
        connect_is_nothrow<decltype(std::forward_like<decltype(self)>(self.source_)),
                           decltype(receiver)>())
        requires std::constructible_from<
                     Source, decltype(std::forward_like<decltype(self)>(self.source_))> &&
                 (!has_member_affine<Source> ||
                  has_member_affine<decltype(std::forward_like<decltype(self)>(self.source_))>)
    {
        using rcvr_type = std::decay_t<decltype(receiver)>;
        using start_sched = support::start_scheduler_of_t<env_of_t<decltype(receiver)>>;
        auto&& source = std::forward_like<decltype(self)>(self.source_);
        if constexpr (has_member_affine<decltype(source)>) {
            return execution::connect(std::forward<decltype(source)>(source).affine(),
                                      std::forward<decltype(receiver)>(receiver));
        } else if constexpr (std::same_as<start_sched, inline_scheduler>) {
            return execution::connect(std::forward<decltype(source)>(source),
                                      std::forward<decltype(receiver)>(receiver));
        } else {
            return reschedule_operation<rcvr_type, start_sched>{
                std::forward<decltype(source)>(source), std::forward<decltype(receiver)>(receiver)};
        }
    }
};

} // namespace detail::affine

// C++26 [exec.affine] (P3941R4 + P4151R1): adapts a sender to complete on the
// receiver's infallible start scheduler. Uses a dedicated sender until
// transform_sender/default_domain is introduced per [exec.affine] p5.
struct affine_t : sender_adaptor_closure<affine_t> {
    constexpr auto operator()(sender auto&& source) const
        noexcept(std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)>)
            -> detail::affine::sender<std::decay_t<decltype(source)>> {
        return detail::affine::sender<std::decay_t<decltype(source)>>{
            std::forward<decltype(source)>(source)};
    }

    constexpr auto operator()() const noexcept -> affine_t { return {}; }
};

inline constexpr affine_t affine{};

} // namespace esp::execution
