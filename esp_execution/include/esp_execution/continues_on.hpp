// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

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
#include "esp_execution/scheduler.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/completion_scheduler.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/completion_storage.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/sender_adaptor.hpp"

namespace esp::execution {
namespace detail::continues_on {

template <class Sender, class Scheduler, class... Env>
concept compatible = sender_in<Sender, Env...> && scheduler<Scheduler> &&
                     sender_in<schedule_result_t<Scheduler>, Env...> &&
                     support::storable_completions<completion_signatures_of_t<Sender, Env...>>;

template <class Sender, class Scheduler>
    requires execution::sender<Sender> && scheduler<Scheduler>
class sender {
    template <class Receiver>
    class operation : public support::immovable_operation<operation<Receiver>> {
        [[no_unique_address]] Receiver receiver_;
        support::completion_storage_t<
            completion_signatures_of_t<Sender, support::fwd_env_of_t<env_of_t<Receiver>>>,
            support::store_completion>
            result_;

        class scheduled_receiver {
        public:
            using receiver_concept = receiver_tag;
            operation* parent;

            auto get_env() const noexcept -> support::fwd_env_of_t<env_of_t<Receiver>> {
                return support::fwd_env_of(parent->receiver_);
            }
            void set_value() && noexcept { parent->deliver(); }
            void set_error(auto&& error) && noexcept {
                execution::set_error(std::move(parent->receiver_),
                                     std::forward<decltype(error)>(error));
            }
            void set_stopped() && noexcept { execution::set_stopped(std::move(parent->receiver_)); }
        };

        class upstream_receiver {
        public:
            using receiver_concept = receiver_tag;
            operation* parent;

            auto get_env() const noexcept -> support::fwd_env_of_t<env_of_t<Receiver>> {
                return support::fwd_env_of(parent->receiver_);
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
            std::declval<schedule_result_t<Scheduler>>(), std::declval<scheduled_receiver>()));
        using upstream_operation =
            decltype(execution::connect(std::declval<Sender>(), std::declval<upstream_receiver>()));
        scheduled_operation scheduled_;
        upstream_operation upstream_;

        void transfer(auto tag, auto&&... values) noexcept {
            using result_type = std::tuple<decltype(tag), std::decay_t<decltype(values)>...>;
            result_.template emplace<result_type>(tag, std::forward<decltype(values)>(values)...);
            execution::start(scheduled_);
            // The destination may already have completed and destroyed this state.
        }

        void deliver() noexcept {
            std::visit(
                [this](auto& stored) noexcept {
                    if constexpr (!std::same_as<std::decay_t<decltype(stored)>, std::monostate>) {
                        // Detach the payload before invoking a receiver which may
                        // destroy this operation and its completion storage.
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
        operation(Sender source, Scheduler scheduler, Receiver receiver) noexcept(
            std::is_nothrow_move_constructible_v<Receiver> &&
            noexcept(execution::connect(execution::schedule(std::move(scheduler)),
                                        scheduled_receiver{this})) &&
            noexcept(execution::connect(std::move(source), upstream_receiver{this})))
            : receiver_(std::move(receiver)),
              scheduled_(execution::connect(execution::schedule(std::move(scheduler)),
                                            scheduled_receiver{this})),
              upstream_(execution::connect(std::move(source), upstream_receiver{this})) {}

        void start() & noexcept { execution::start(upstream_); }
    };

public:
    using sender_concept = sender_tag;

    template <class Self, class... Env>
        requires(sizeof...(Env) <= 1)
    static consteval auto get_completion_signatures() {
        if constexpr (sizeof...(Env) == 0 && (dependent_sender<Sender> ||
                                              dependent_sender<schedule_result_t<Scheduler>>)) {
            throw dependent_sender_error{};
        } else if constexpr (compatible<Sender, Scheduler, support::fwd_env_of_t<Env>...>) {
            return support::completion_signatures_cat_t<
                support::decayed_completion_signatures_t<
                    completion_signatures_of_t<Sender, support::fwd_env_of_t<Env>...>>,
                support::remove_completion_signatures_for_t<
                    completion_signatures_of_t<schedule_result_t<Scheduler>,
                                               support::fwd_env_of_t<Env>...>,
                    set_value_t>>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    sender(Sender source,
           Scheduler scheduler) noexcept(std::is_nothrow_move_constructible_v<Sender> &&
                                         std::is_nothrow_move_constructible_v<Scheduler>)
        : source_(std::move(source)), scheduler_(std::move(scheduler)) {}

    auto get_env() const noexcept {
        return env{
            prop{get_completion_scheduler<set_value_t>, scheduler_},
            support::hide_completion_scheduler_attributes<set_value_t, set_error_t, set_stopped_t>(
                source_)};
    }

    auto connect(this auto&& self, receiver_for_sender<sender> auto receiver) noexcept(
        noexcept(operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                               self.scheduler_, std::move(receiver)}))
        requires std::constructible_from<Sender,
                                         decltype(std::forward_like<decltype(self)>(self.source_))>
    {
        return operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                             self.scheduler_, std::move(receiver)};
    }

private:
    Sender source_;
    Scheduler scheduler_;
};

} // namespace detail::continues_on

struct continues_on_t {
    auto operator()(sender auto&& source, scheduler auto scheduler) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)> &&
        std::is_nothrow_move_constructible_v<decltype(scheduler)>)
        -> detail::continues_on::sender<std::decay_t<decltype(source)>, decltype(scheduler)> {
        return {std::forward<decltype(source)>(source), std::move(scheduler)};
    }

    auto operator()(scheduler auto scheduler) const
        noexcept(std::is_nothrow_move_constructible_v<decltype(scheduler)>) {
        return support::sender_adaptor_binding{std::bind_back(*this, std::move(scheduler))};
    }
};

inline constexpr continues_on_t continues_on{};
} // namespace esp::execution
