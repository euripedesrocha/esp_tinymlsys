// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <exception>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/scheduler.hpp"
#include "esp_execution/support/completion_scheduler.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/connect.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/support/operation_state_storage.hpp"

namespace esp::execution {
namespace detail {
template <class Env, class Scheduler>
using scheduled_env = env<prop<get_scheduler_t, Scheduler>, prop<get_start_scheduler_t, Scheduler>,
                          support::fwd_env_of_t<Env>>;

template <execution::sender Source, execution::scheduler Scheduler> class starts_on_sender {
    template <class Receiver>
    class operation : public support::immovable_operation<operation<Receiver>> {
        [[no_unique_address]] Receiver receiver_;
        Scheduler scheduler_;
        Source source_;
        struct child_receiver {
            using receiver_concept = receiver_tag;
            operation* parent;
            auto get_env() const noexcept -> scheduled_env<env_of_t<Receiver>, Scheduler> {
                return {{{{get_scheduler, parent->scheduler_}},
                         {{get_start_scheduler, parent->scheduler_}},
                         {support::fwd_env_of(parent->receiver_)}}};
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
        using child_type = decltype(execution::connect(std::declval<Source>(), child_receiver{}));
        static constexpr bool child_connect_nothrow =
            noexcept(execution::connect(std::declval<Source>(), child_receiver{}));
        support::operation_state_storage<child_type> child_;
        void start_child() noexcept {
            auto connect_child = [this]() noexcept(child_connect_nothrow) {
                return execution::connect(std::move(source_), child_receiver{this});
            };
            child_type* child;
            if constexpr (child_connect_nothrow) {
                child = &child_.emplace_from(connect_child);
            } else {
                try {
                    child = &child_.emplace_from(connect_child);
                } catch (...) {
                    execution::set_error(std::move(receiver_), std::current_exception());
                    return;
                }
            }
            execution::start(*child);
        }
        struct schedule_receiver {
            using receiver_concept = receiver_tag;
            operation* parent;
            decltype(auto) get_env() const noexcept {
                return execution::get_env(parent->receiver_);
            }
            void set_value() && noexcept { parent->start_child(); }
            void set_error(auto&& error) && noexcept {
                execution::set_error(std::move(parent->receiver_),
                                     std::forward<decltype(error)>(error));
            }
            void set_stopped() && noexcept { execution::set_stopped(std::move(parent->receiver_)); }
        };
        using scheduled_type = decltype(execution::connect(
            execution::schedule(std::declval<Scheduler>()), schedule_receiver{}));
        scheduled_type scheduled_;

    public:
        operation(Source source, Scheduler scheduler, Receiver receiver) noexcept(
            std::is_nothrow_move_constructible_v<Receiver> &&
            std::is_nothrow_copy_constructible_v<Scheduler> &&
            std::is_nothrow_move_constructible_v<Source> &&
            noexcept(execution::connect(execution::schedule(std::move(scheduler)),
                                        schedule_receiver{this})))
            : receiver_(std::move(receiver)), scheduler_(scheduler), source_(std::move(source)),
              scheduled_(execution::connect(execution::schedule(std::move(scheduler)),
                                            schedule_receiver{this})) {}
        void start() & noexcept { execution::start(scheduled_); }
    };

public:
    using sender_concept = sender_tag;

    template <class Self, class... Env>
        requires(sizeof...(Env) <= 1)
    static consteval auto get_completion_signatures() {
        using outer_env = support::env_or_empty_t<Env...>;
        using inner_env = scheduled_env<outer_env, Scheduler>;
        if constexpr (sizeof...(Env) == 0 && dependent_sender<schedule_result_t<Scheduler>>) {
            throw dependent_sender_error{};
        } else if constexpr (sender_in<Source, inner_env> &&
                             sender_in<schedule_result_t<Scheduler>, outer_env>) {
            using connect_errors = std::conditional_t<
                support::nothrow_connectable_in<Source, inner_env>,
                execution::completion_signatures<>,
                execution::completion_signatures<set_error_t(std::exception_ptr)>>;
            return support::completion_signatures_cat_t<
                execution::completion_signatures_of_t<Source, inner_env>,
                support::remove_completion_signatures_for_t<
                    execution::completion_signatures_of_t<schedule_result_t<Scheduler>, outer_env>,
                    set_value_t>,
                connect_errors>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }

    starts_on_sender(Scheduler scheduler,
                     Source source) noexcept(std::is_nothrow_copy_constructible_v<Scheduler> &&
                                             std::is_nothrow_move_constructible_v<Source>)
        : scheduler_(scheduler), source_(std::move(source)) {}

    auto get_env() const noexcept {
        return support::hide_completion_scheduler_attributes<set_value_t, set_error_t,
                                                             set_stopped_t>(source_);
    }

    auto connect(this auto&& self, receiver_for_sender<starts_on_sender> auto receiver) noexcept(
        noexcept(operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                               self.scheduler_, std::move(receiver)}))
        requires std::constructible_from<Source,
                                         decltype(std::forward_like<decltype(self)>(self.source_))>
    {
        return operation<decltype(receiver)>{std::forward_like<decltype(self)>(self.source_),
                                             self.scheduler_, std::move(receiver)};
    }

private:
    Scheduler scheduler_;
    Source source_;
};
} // namespace detail
struct starts_on_t {
    auto operator()(scheduler auto scheduler, sender auto&& source) const noexcept(
        noexcept(detail::starts_on_sender<std::decay_t<decltype(source)>, decltype(scheduler)>{
            scheduler, std::forward<decltype(source)>(source)})) {
        return detail::starts_on_sender<std::decay_t<decltype(source)>, decltype(scheduler)>{
            scheduler, std::forward<decltype(source)>(source)};
    }
};
inline constexpr starts_on_t starts_on{};
} // namespace esp::execution
