// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <contracts>
#include <cstdint>
#include <expected>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/support/operation_state.hpp"
#include "esp_execution/value_types.hpp"

namespace esp::execution::ext {

enum class callback_error : std::uint8_t { busy };
enum class callback_idle_policy : std::uint8_t { latch, ignore };

template <class Mutex>
concept nothrow_lockable = requires(Mutex& mutex) {
    { mutex.lock() } noexcept;
    { mutex.unlock() } noexcept;
};

template <class Event>
concept callback_event =
    std::is_void_v<Event> ||
    (std::same_as<Event, std::decay_t<Event>> && std::is_object_v<Event> &&
     std::is_nothrow_move_constructible_v<Event> && std::is_nothrow_destructible_v<Event>);

/** Single-function-pointer intrusive completion node embedded in an operation state. */
template <class Outcome = void> struct callback_node {
    void (*complete)(callback_node*, Outcome&&) noexcept = nullptr;

    void finish(Outcome outcome) noexcept { complete(this, std::move(outcome)); }
};

template <> struct callback_node<void> {
    void (*complete)(callback_node*) noexcept = nullptr;

    void finish() noexcept { complete(this); }
};

namespace detail::callback {

template <class Backend> struct outcome_type_of {
    using type = void;
};

template <class Backend>
    requires requires { typename Backend::outcome_type; }
struct outcome_type_of<Backend> {
    using type = typename Backend::outcome_type;
};

template <class Backend> using outcome_type_of_t = typename outcome_type_of<Backend>::type;

template <class Type>
using non_void_t = std::conditional_t<std::is_void_v<Type>, std::type_identity<void>, Type>;

template <class Event> struct value_signatures {
    using type = execution::completion_signatures<set_value_t(Event)>;
};

template <> struct value_signatures<void> {
    using type = execution::completion_signatures<set_value_t()>;
};

template <class Self, class Member>
using forward_member_t = decltype(std::forward_like<Self>(std::declval<Member&>()));

template <class State, class Receiver>
concept custom_deliverable = (std::is_void_v<outcome_type_of_t<State>> &&
                              requires(Receiver&& receiver) {
                                  {
                                      State::deliver(std::move(receiver))
                                  } noexcept -> std::same_as<void>;
                              }) ||
                             ((!std::is_void_v<outcome_type_of_t<State>>) &&
                              requires(Receiver&& receiver, outcome_type_of_t<State>&& outcome) {
                                  {
                                      State::deliver(std::move(receiver), std::move(outcome))
                                  } noexcept -> std::same_as<void>;
                              });

template <class State, class Receiver>
concept default_deliverable =
    (!custom_deliverable<State, Receiver>) &&
    ((std::is_void_v<outcome_type_of_t<State>> &&
      std::is_nothrow_invocable_v<set_value_t, Receiver>) ||
     ((!std::is_void_v<outcome_type_of_t<State>>) &&
      std::is_nothrow_invocable_v<set_value_t, Receiver, outcome_type_of_t<State>>));

template <class State, class Receiver>
concept deliverable_to =
    custom_deliverable<State, Receiver> || default_deliverable<State, Receiver>;

template <class State> struct state_holder {
    State inner;
};

// Guard [[no_unique_address]] with is_move_constructible_v for GCC 16
// guaranteed copy elision into empty immovable states.
template <class State>
    requires(std::is_empty_v<State> && std::is_move_constructible_v<State>)
struct state_holder<State> {
    [[no_unique_address]] State inner;
};

} // namespace detail::callback

/** A backend activates one request and completes via its intrusive callback_node. */
template <class Backend>
concept callback_source =
    execution::support::is_completion_signatures<typename Backend::completion_signatures> &&
    requires(Backend& backend, callback_node<detail::callback::outcome_type_of_t<Backend>>& node) {
        { backend.start(node) } noexcept -> std::same_as<void>;
    };

namespace detail::callback {

template <class Request>
concept callback_request =
    requires { typename Request::state_type; } && callback_source<typename Request::state_type> &&
    std::constructible_from<typename Request::state_type, Request>;

template <class State, class Receiver>
class callback_operation
    : public execution::support::immovable_operation<callback_operation<State, Receiver>>,
      private callback_node<outcome_type_of_t<State>> {
    using outcome_type = outcome_type_of_t<State>;
    using node_type = callback_node<outcome_type>;

    static void dispatch(node_type* node) noexcept
        requires std::is_void_v<outcome_type>
    {
        auto* self = static_cast<callback_operation*>(node);
        if constexpr (custom_deliverable<State, Receiver>) {
            State::deliver(std::move(self->receiver_));
        } else {
            execution::set_value(std::move(self->receiver_));
        }
    }

    static void dispatch(node_type* node, non_void_t<outcome_type>&& outcome) noexcept
        requires(!std::is_void_v<outcome_type>)
    {
        auto* self = static_cast<callback_operation*>(node);
        if constexpr (custom_deliverable<State, Receiver>) {
            State::deliver(std::move(self->receiver_), std::move(outcome));
        } else {
            execution::set_value(std::move(self->receiver_), std::move(outcome));
        }
    }

    [[no_unique_address]] Receiver receiver_;
    // Declared after receiver_ so inner destroys before the receiver and node it borrows.
    [[no_unique_address]] state_holder<State> state_;

public:
    template <class RequestArg, class ReceiverArg>
        requires std::constructible_from<State, RequestArg> &&
                     std::constructible_from<Receiver, ReceiverArg>
    explicit callback_operation(RequestArg&& request, ReceiverArg&& receiver) noexcept(
        std::is_nothrow_constructible_v<State, RequestArg> &&
        std::is_nothrow_constructible_v<Receiver, ReceiverArg>)
        : node_type{&dispatch}, receiver_(std::forward<ReceiverArg>(receiver)),
          state_{State(std::forward<RequestArg>(request))} {}

    void start() & noexcept { state_.inner.start(*static_cast<node_type*>(this)); }
};

template <class Request> class callback_sender {
    [[no_unique_address]] Request request_;

public:
    using sender_concept = execution::sender_tag;
    using state_type = typename Request::state_type;
    using completion_signatures = typename state_type::completion_signatures;

    template <class RequestArg>
        requires std::constructible_from<Request, RequestArg>
    constexpr explicit callback_sender(RequestArg&& request) noexcept(
        std::is_nothrow_constructible_v<Request, RequestArg>)
        : request_(std::forward<RequestArg>(request)) {}

    template <class Self, execution::receiver_of<completion_signatures> Receiver>
        requires std::constructible_from<state_type, forward_member_t<Self, Request>> &&
                 deliverable_to<state_type, std::decay_t<Receiver>>
    auto connect(this Self&& self, Receiver&& receiver) noexcept(
        std::is_nothrow_constructible_v<state_type, forward_member_t<Self, Request>> &&
        std::is_nothrow_constructible_v<std::decay_t<Receiver>, Receiver>)
        -> callback_operation<state_type, std::decay_t<Receiver>> {
        return callback_operation<state_type, std::decay_t<Receiver>>(
            std::forward_like<Self>(self.request_), std::forward<Receiver>(receiver));
    }
};

} // namespace detail::callback

struct from_callback_t {
    constexpr auto operator()(execution::support::movable_value auto&& request) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(request)>, decltype(request)>)
        requires detail::callback::callback_request<std::decay_t<decltype(request)>>
    {
        return detail::callback::callback_sender<std::decay_t<decltype(request)>>{
            std::forward<decltype(request)>(request)};
    }
};

inline constexpr from_callback_t from_callback{};

template <callback_event Event, callback_event Error>
    requires(!std::is_void_v<Error>)
class callback_activation {
    std::optional<std::expected<Event, Error>> outcome_{};

    constexpr explicit callback_activation(
        std::optional<std::expected<Event, Error>> outcome) noexcept
        : outcome_(std::move(outcome)) {}

public:
    using event_type = Event;
    using error_type = Error;

    [[nodiscard]] static constexpr auto pending() noexcept -> callback_activation {
        return callback_activation{std::nullopt};
    }

    [[nodiscard]] static constexpr auto completed() noexcept -> callback_activation
        requires std::is_void_v<Event>
    {
        return callback_activation{std::expected<Event, Error>{}};
    }

    template <class Value = Event>
        requires(!std::is_void_v<Event> && std::same_as<Value, Event>)
    [[nodiscard]] static constexpr auto completed(Value value) noexcept -> callback_activation {
        return callback_activation{std::expected<Event, Error>{std::in_place, std::move(value)}};
    }

    [[nodiscard]] static constexpr auto failed(Error error) noexcept -> callback_activation {
        return callback_activation{std::expected<Event, Error>{std::unexpect, std::move(error)}};
    }

    [[nodiscard]] constexpr auto is_pending() const noexcept -> bool {
        return !outcome_.has_value();
    }
    [[nodiscard]] constexpr auto is_completed() const noexcept -> bool {
        return outcome_.has_value() && outcome_->has_value();
    }
    [[nodiscard]] constexpr auto is_failed() const noexcept -> bool {
        return outcome_.has_value() && !outcome_->has_value();
    }

    [[nodiscard]] constexpr auto take_value() && noexcept -> Event
        requires(!std::is_void_v<Event>)
    {
        return std::move(**outcome_);
    }

    [[nodiscard]] constexpr auto take_error() && noexcept -> Error {
        return std::move(outcome_->error());
    }
};

namespace detail::callback {

template <class Event, class Error> struct rendezvous_traits {
    using notify_outcome = std::expected<Event, Error>;
    using notify_signatures = execution::transform_completion_signatures<
        typename value_signatures<Event>::type,
        execution::completion_signatures<set_error_t(Error)>>;
    using wait_signatures = execution::transform_completion_signatures<
        notify_signatures, execution::completion_signatures<set_error_t(callback_error)>>;
    using pending_storage = std::optional<notify_outcome>;
};

template <class Event> struct rendezvous_traits<Event, void> {
    using notify_outcome = Event;
    using notify_signatures = typename value_signatures<Event>::type;
    using wait_signatures = execution::transform_completion_signatures<
        notify_signatures, execution::completion_signatures<set_error_t(callback_error)>>;
    using pending_storage = std::conditional_t<std::is_void_v<Event>, bool, std::optional<Event>>;
};

template <class Result, class Event> struct activation_traits {
    static constexpr bool valid = false;
};

template <class Event> struct activation_traits<void, Event> {
    static constexpr bool valid = true;
    using extra_error_signatures = execution::completion_signatures<>;
};

template <callback_event Error, class Event>
    requires(!std::is_void_v<Error>)
struct activation_traits<std::expected<void, Error>, Event> {
    static constexpr bool valid = true;
    using extra_error_signatures = execution::completion_signatures<set_error_t(Error)>;
};

template <class Event, class Error>
struct activation_traits<callback_activation<Event, Error>, Event> {
    static constexpr bool valid = true;
    using extra_error_signatures = execution::completion_signatures<set_error_t(Error)>;
};

template <class Activate, class Event>
concept supported_activator =
    execution::support::movable_value<Activate> && std::is_nothrow_invocable_v<Activate> &&
    activation_traits<std::invoke_result_t<Activate>, Event>::valid;

} // namespace detail::callback

/** Lock-parameterized single-waiter rendezvous built on an intrusive callback_node.
 *
 * Supports both unsolicited callbacks (IdlePolicy == latch, coalescing one
 * event while idle) and lazy-activated request/response callbacks
 * (async_wait(activate), running activate() outside the lock on
 * execution::start(op) and deferring any early callback until activate()
 * returns).
 */
template <nothrow_lockable Mutex, callback_event Event = void,
          callback_idle_policy IdlePolicy = callback_idle_policy::latch,
          callback_event Error = void>
class callback_rendezvous {
    using traits = detail::callback::rendezvous_traits<Event, Error>;
    using notify_outcome = typename traits::notify_outcome;
    using pending_storage = typename traits::pending_storage;
    using notify_node = callback_node<notify_outcome>;

public:
    using wait_signatures = typename traits::wait_signatures;

private:
    static void deliver_notify(auto&& receiver) noexcept
        requires std::is_void_v<notify_outcome>
    {
        execution::set_value(std::move(receiver));
    }

    static void deliver_notify(auto&& receiver,
                               detail::callback::non_void_t<notify_outcome>&& outcome) noexcept
        requires(!std::is_void_v<notify_outcome>)
    {
        if constexpr (!std::is_void_v<Error>) {
            if (!outcome.has_value()) {
                execution::set_error(std::move(receiver), std::move(outcome).error());
            } else if constexpr (std::is_void_v<Event>) {
                execution::set_value(std::move(receiver));
            } else {
                execution::set_value(std::move(receiver), std::move(*outcome));
            }
        } else {
            execution::set_value(std::move(receiver), std::move(outcome));
        }
    }

    static void deliver_pending(auto&& receiver,
                                [[maybe_unused]] pending_storage&& ready) noexcept {
        if constexpr (std::is_void_v<notify_outcome>) {
            execution::set_value(std::move(receiver));
        } else {
            deliver_notify(std::move(receiver), std::move(*ready));
        }
    }

    template <class ActivationError>
    [[nodiscard]] static constexpr auto
    is_pending_outcome(const std::expected<void, ActivationError>& outcome) noexcept -> bool {
        return outcome.has_value();
    }

    template <class ActivationError>
    [[nodiscard]] static constexpr auto
    is_pending_outcome(const callback_activation<Event, ActivationError>& outcome) noexcept
        -> bool {
        return outcome.is_pending();
    }

    template <class ActivationError>
    static void complete_outcome(auto&& receiver,
                                 std::expected<void, ActivationError>&& outcome) noexcept {
        execution::set_error(std::move(receiver), std::move(outcome).error());
    }

    template <class ActivationError>
    static void complete_outcome(auto&& receiver,
                                 callback_activation<Event, ActivationError>&& outcome) noexcept {
        if (outcome.is_failed()) {
            execution::set_error(std::move(receiver), std::move(outcome).take_error());
        } else if constexpr (std::is_void_v<Event>) {
            execution::set_value(std::move(receiver));
        } else {
            execution::set_value(std::move(receiver), std::move(outcome).take_value());
        }
    }

    template <class Receiver>
    class wait_operation : public execution::support::immovable_operation<wait_operation<Receiver>>,
                           private notify_node {
        static void dispatch(notify_node* node) noexcept
            requires std::is_void_v<notify_outcome>
        {
            deliver_notify(std::move(static_cast<wait_operation*>(node)->receiver_));
        }

        static void dispatch(notify_node* node,
                             detail::callback::non_void_t<notify_outcome>&& outcome) noexcept
            requires(!std::is_void_v<notify_outcome>)
        {
            deliver_notify(std::move(static_cast<wait_operation*>(node)->receiver_),
                           std::move(outcome));
        }

        callback_rendezvous* rendezvous_;
        [[no_unique_address]] Receiver receiver_;

    public:
        template <class ReceiverArg>
        explicit wait_operation(callback_rendezvous* rendezvous, ReceiverArg&& receiver) noexcept(
            std::is_nothrow_constructible_v<Receiver, ReceiverArg>)
            : notify_node{&dispatch}, rendezvous_(rendezvous),
              receiver_(std::forward<ReceiverArg>(receiver)) {}

        void start() & noexcept {
            rendezvous_->begin_wait(*static_cast<notify_node*>(this), receiver_);
        }
    };

    struct wait_sender {
        using sender_concept = execution::sender_tag;
        using completion_signatures = wait_signatures;

        callback_rendezvous* rendezvous;

        template <execution::receiver_of<completion_signatures> Receiver>
        auto connect(Receiver&& receiver) const
            noexcept(std::is_nothrow_constructible_v<std::decay_t<Receiver>, Receiver>)
                -> wait_operation<std::decay_t<Receiver>> {
            return wait_operation<std::decay_t<Receiver>>(rendezvous,
                                                          std::forward<Receiver>(receiver));
        }
    };

    template <class Activate, class Receiver>
    class start_operation
        : public execution::support::immovable_operation<start_operation<Activate, Receiver>>,
          private notify_node {
        static void dispatch(notify_node* node) noexcept
            requires std::is_void_v<notify_outcome>
        {
            deliver_notify(std::move(static_cast<start_operation*>(node)->receiver_));
        }

        static void dispatch(notify_node* node,
                             detail::callback::non_void_t<notify_outcome>&& outcome) noexcept
            requires(!std::is_void_v<notify_outcome>)
        {
            deliver_notify(std::move(static_cast<start_operation*>(node)->receiver_),
                           std::move(outcome));
        }

        callback_rendezvous* rendezvous_;
        [[no_unique_address]] Activate activate_;
        [[no_unique_address]] Receiver receiver_;

    public:
        template <class ActivateArg, class ReceiverArg>
        explicit start_operation(
            callback_rendezvous* rendezvous, ActivateArg&& activate,
            ReceiverArg&&
                receiver) noexcept(std::is_nothrow_constructible_v<Activate, ActivateArg> &&
                                   std::is_nothrow_constructible_v<Receiver, ReceiverArg>)
            : notify_node{&dispatch}, rendezvous_(rendezvous),
              activate_(std::forward<ActivateArg>(activate)),
              receiver_(std::forward<ReceiverArg>(receiver)) {}

        void start() & noexcept {
            rendezvous_->begin_start(*static_cast<notify_node*>(this), std::move(activate_),
                                     receiver_);
        }
    };

    template <class Activate> struct start_sender {
        using sender_concept = execution::sender_tag;
        using activation_info =
            detail::callback::activation_traits<std::invoke_result_t<Activate>, Event>;
        using completion_signatures = execution::transform_completion_signatures<
            wait_signatures, typename activation_info::extra_error_signatures>;

        callback_rendezvous* rendezvous;
        [[no_unique_address]] Activate activate;

        template <class Self, execution::receiver_of<completion_signatures> Receiver>
            requires std::constructible_from<Activate,
                                             detail::callback::forward_member_t<Self, Activate>>
        auto connect(this Self&& self, Receiver&& receiver) noexcept(
            std::is_nothrow_constructible_v<Activate,
                                            detail::callback::forward_member_t<Self, Activate>> &&
            std::is_nothrow_constructible_v<std::decay_t<Receiver>, Receiver>)
            -> start_operation<Activate, std::decay_t<Receiver>> {
            return start_operation<Activate, std::decay_t<Receiver>>(
                self.rendezvous, std::forward_like<Self>(self.activate),
                std::forward<Receiver>(receiver));
        }
    };

    void clear_pending() noexcept {
        if constexpr (std::is_void_v<notify_outcome>) {
            pending_ = false;
        } else {
            pending_.reset();
        }
    }

    [[nodiscard]] auto take_pending(pending_storage& output) noexcept -> bool {
        if constexpr (std::is_void_v<notify_outcome>) {
            if (!pending_) {
                return false;
            }
            pending_ = false;
            output = true;
            return true;
        } else {
            if (!pending_) {
                return false;
            }
            output.emplace(std::move(*pending_));
            pending_.reset();
            return true;
        }
    }

    void begin_wait(notify_node& node, auto& receiver) noexcept {
        pending_storage ready{};
        bool busy = false;
        {
            std::lock_guard guard{mutex_};
            if (activating_ || waiter_ != nullptr) {
                busy = true;
            } else {
                const bool has_ready = take_pending(ready);
                if (!has_ready) {
                    waiter_ = &node;
                    return;
                }
            }
        }
        if (busy) {
            execution::set_error(std::move(receiver), callback_error::busy);
        } else {
            deliver_pending(std::move(receiver), std::move(ready));
        }
    }

    template <class Activate>
    void begin_start(notify_node& node, Activate&& activate, auto& receiver) noexcept {
        bool busy = false;
        {
            std::lock_guard guard{mutex_};
            if (activating_ || waiter_ != nullptr) {
                busy = true;
            } else {
                activating_ = true;
                clear_pending();
            }
        }
        if (busy) {
            execution::set_error(std::move(receiver), callback_error::busy);
            return;
        }

        using result_type = std::invoke_result_t<Activate>;
        if constexpr (std::is_void_v<result_type>) {
            std::forward<Activate>(activate)();
            pending_storage ready{};
            {
                std::lock_guard guard{mutex_};
                activating_ = false;
                const bool has_ready = take_pending(ready);
                if (!has_ready) {
                    waiter_ = &node;
                    return;
                }
            }
            deliver_pending(std::move(receiver), std::move(ready));
        } else {
            auto outcome = std::forward<Activate>(activate)();
            pending_storage ready{};
            bool has_ready = false;
            {
                std::lock_guard guard{mutex_};
                activating_ = false;
                has_ready = take_pending(ready);
                if (!has_ready && is_pending_outcome(outcome)) {
                    waiter_ = &node;
                    return;
                }
            }
            if (has_ready) {
                deliver_pending(std::move(receiver), std::move(ready));
            } else {
                complete_outcome(std::move(receiver), std::move(outcome));
            }
        }
    }

    Mutex mutex_;
    notify_node* waiter_ = nullptr;
    pending_storage pending_{};
    bool activating_ = false;

public:
    callback_rendezvous() noexcept = default;
    callback_rendezvous(const callback_rendezvous&) =
        delete ("a callback rendezvous uniquely owns its pending state");
    callback_rendezvous(callback_rendezvous&&) =
        delete ("external callbacks retain the rendezvous address");
    callback_rendezvous& operator=(const callback_rendezvous&) =
        delete ("a callback rendezvous uniquely owns its pending state");
    callback_rendezvous&
    operator=(callback_rendezvous&&) = delete ("external callbacks retain the rendezvous address");
    ~callback_rendezvous() { contract_assert(!activating_ && waiter_ == nullptr); }

    void notify() noexcept
        requires std::is_void_v<Event>
    {
        notify_node* delivery = nullptr;
        {
            std::lock_guard guard{mutex_};
            if (waiter_ != nullptr) {
                delivery = std::exchange(waiter_, nullptr);
            } else if (activating_ || IdlePolicy == callback_idle_policy::latch) {
                if constexpr (!std::is_void_v<Error>) {
                    pending_.emplace();
                } else {
                    pending_ = true;
                }
                return;
            } else {
                return;
            }
        }
        if constexpr (!std::is_void_v<Error>) {
            delivery->finish(std::expected<void, Error>{});
        } else {
            delivery->finish();
        }
    }

    template <class Value = Event>
        requires(!std::is_void_v<Event> && std::same_as<Value, Event>)
    void notify(Value value) noexcept {
        notify_node* delivery = nullptr;
        {
            std::lock_guard guard{mutex_};
            if (waiter_ != nullptr) {
                delivery = std::exchange(waiter_, nullptr);
            } else if (activating_ || IdlePolicy == callback_idle_policy::latch) {
                if constexpr (!std::is_void_v<Error>) {
                    pending_.emplace(std::in_place, std::move(value));
                } else {
                    pending_.emplace(std::move(value));
                }
                return;
            } else {
                return;
            }
        }
        if constexpr (!std::is_void_v<Error>) {
            delivery->finish(std::expected<Event, Error>{std::in_place, std::move(value)});
        } else {
            delivery->finish(std::move(value));
        }
    }

    template <class ErrorType = Error>
        requires(!std::is_void_v<Error> && std::same_as<ErrorType, Error>)
    void notify_error(ErrorType error) noexcept {
        notify_node* delivery = nullptr;
        {
            std::lock_guard guard{mutex_};
            if (waiter_ != nullptr) {
                delivery = std::exchange(waiter_, nullptr);
            } else if (activating_ || IdlePolicy == callback_idle_policy::latch) {
                pending_.emplace(std::unexpect, std::move(error));
                return;
            } else {
                return;
            }
        }
        delivery->finish(std::expected<Event, Error>{std::unexpect, std::move(error)});
    }

    auto async_wait() noexcept -> wait_sender { return wait_sender{this}; }

    auto
    async_wait(auto activate) noexcept(std::is_nothrow_move_constructible_v<decltype(activate)>)
        requires detail::callback::supported_activator<std::decay_t<decltype(activate)>, Event>
    {
        return start_sender<std::decay_t<decltype(activate)>>{this, std::move(activate)};
    }
};

} // namespace esp::execution::ext
