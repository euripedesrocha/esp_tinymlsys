// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/connect.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/operation_state.hpp"
#include "esp_execution/support/environment.hpp"

namespace esp_execution_test {

// Tracks construction, destruction, move, and live-instance counts for leak/lifetime assertions.
struct object_counts {
    int constructed = 0;
    int destroyed = 0;
    int moves = 0;
    int live = 0;

    auto balanced() const noexcept -> bool { return live == 0 && constructed == destroyed; }
};

class counted_object {
    object_counts* counts_ = nullptr;
    int value_ = 0;

public:
    counted_object(object_counts* counts, int value) noexcept : counts_(counts), value_(value) {
        if (counts_ != nullptr) {
            ++counts_->constructed;
            ++counts_->live;
        }
    }

    counted_object(const counted_object&) = delete;
    counted_object& operator=(const counted_object&) = delete;

    counted_object(counted_object&& other) noexcept
        : counts_(other.counts_), value_(std::exchange(other.value_, -1)) {
        if (counts_ != nullptr) {
            ++counts_->constructed;
            ++counts_->moves;
            ++counts_->live;
        }
    }

    counted_object& operator=(counted_object&& other) noexcept {
        if (this != &other) {
            value_ = std::exchange(other.value_, -1);
            if (counts_ != nullptr) {
                ++counts_->moves;
            }
        }
        return *this;
    }

    ~counted_object() {
        if (counts_ != nullptr) {
            ++counts_->destroyed;
            --counts_->live;
        }
    }

    auto value() const noexcept -> int { return value_; }
    auto operator==(const counted_object& other) const noexcept -> bool {
        return value_ == other.value_;
    }
    auto operator==(int expected) const noexcept -> bool { return value_ == expected; }
};

template <class T> struct move_only {
    T value;

    explicit constexpr move_only(T v) noexcept(std::is_nothrow_move_constructible_v<T>)
        : value(std::move(v)) {}

    move_only(const move_only&) = delete;
    move_only& operator=(const move_only&) = delete;
    move_only(move_only&&) noexcept(std::is_nothrow_move_constructible_v<T>) = default;
    move_only& operator=(move_only&&) noexcept(std::is_nothrow_move_assignable_v<T>) = default;

    auto operator==(const move_only&) const noexcept -> bool = default;
    auto operator==(const T& expected) const noexcept -> bool { return value == expected; }
};

template <class T> struct non_default_constructible {
    T value;

    non_default_constructible() = delete;
    explicit constexpr non_default_constructible(T v) noexcept(
        std::is_nothrow_move_constructible_v<T>)
        : value(std::move(v)) {}

    auto operator==(const non_default_constructible&) const noexcept -> bool = default;
};

template <class T> struct throwing_move {
    T value;
    bool arm_throw = false;

    explicit throwing_move(T v, bool should_throw = false)
        : value(std::move(v)), arm_throw(should_throw) {}

    throwing_move(const throwing_move&) = default;
    throwing_move& operator=(const throwing_move&) = default;

    throwing_move(throwing_move&& other)
        : value(std::move(other.value)), arm_throw(other.arm_throw) {
        if (arm_throw) {
            throw std::runtime_error("throwing_move");
        }
    }

    throwing_move& operator=(throwing_move&& other) {
        if (other.arm_throw) {
            throw std::runtime_error("throwing_move");
        }
        value = std::move(other.value);
        arm_throw = other.arm_throw;
        return *this;
    }
};

// Minimal sender archetypes without .affine() or extra customizations.

template <class T> struct value_sender {
    using sender_concept = esp::execution::sender_tag;
    T value;

    using completion_signatures =
        esp::execution::completion_signatures<esp::execution::set_value_t(T)>;

    template <class Receiver> struct operation {
        using operation_state_concept = esp::execution::operation_state_tag;
        T value;
        [[no_unique_address]] Receiver receiver;

        void start() & noexcept {
            esp::execution::set_value(std::move(receiver), std::move(value));
        }
    };

    auto connect(esp::execution::receiver auto&& receiver) const& noexcept(
        std::is_nothrow_copy_constructible_v<T> &&
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)>)
        requires std::copy_constructible<T>
    {
        return operation<std::decay_t<decltype(receiver)>>{
            value, std::forward<decltype(receiver)>(receiver)};
    }

    auto connect(esp::execution::receiver auto&& receiver) && noexcept(
        std::is_nothrow_move_constructible_v<T> &&
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)>) {
        return operation<std::decay_t<decltype(receiver)>>{
            std::move(value), std::forward<decltype(receiver)>(receiver)};
    }
};

template <class T> value_sender(T) -> value_sender<T>;

template <class E> struct error_sender {
    using sender_concept = esp::execution::sender_tag;
    E error;

    using completion_signatures =
        esp::execution::completion_signatures<esp::execution::set_error_t(E)>;

    template <class Receiver> struct operation {
        using operation_state_concept = esp::execution::operation_state_tag;
        E error;
        [[no_unique_address]] Receiver receiver;

        void start() & noexcept {
            esp::execution::set_error(std::move(receiver), std::move(error));
        }
    };

    auto connect(esp::execution::receiver auto&& receiver) const& noexcept(
        std::is_nothrow_copy_constructible_v<E> &&
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)>)
        requires std::copy_constructible<E>
    {
        return operation<std::decay_t<decltype(receiver)>>{
            error, std::forward<decltype(receiver)>(receiver)};
    }

    auto connect(esp::execution::receiver auto&& receiver) && noexcept(
        std::is_nothrow_move_constructible_v<E> &&
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)>) {
        return operation<std::decay_t<decltype(receiver)>>{
            std::move(error), std::forward<decltype(receiver)>(receiver)};
    }
};

template <class E> error_sender(E) -> error_sender<E>;

struct stopped_sender {
    using sender_concept = esp::execution::sender_tag;

    using completion_signatures =
        esp::execution::completion_signatures<esp::execution::set_stopped_t()>;

    template <class Receiver> struct operation {
        using operation_state_concept = esp::execution::operation_state_tag;
        [[no_unique_address]] Receiver receiver;

        void start() & noexcept { esp::execution::set_stopped(std::move(receiver)); }
    };

    auto connect(esp::execution::receiver auto&& receiver) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)>) {
        return operation<std::decay_t<decltype(receiver)>>{
            std::forward<decltype(receiver)>(receiver)};
    }
};

// Move-only sender whose connect() is strictly rvalue-qualified.
template <class T> struct rvalue_only_value_sender {
    using sender_concept = esp::execution::sender_tag;
    T value;

    explicit rvalue_only_value_sender(T v) noexcept(std::is_nothrow_move_constructible_v<T>)
        : value(std::move(v)) {}

    rvalue_only_value_sender(const rvalue_only_value_sender&) = delete;
    rvalue_only_value_sender& operator=(const rvalue_only_value_sender&) = delete;
    rvalue_only_value_sender(rvalue_only_value_sender&&) noexcept(
        std::is_nothrow_move_constructible_v<T>) = default;
    rvalue_only_value_sender&
    operator=(rvalue_only_value_sender&&) noexcept(std::is_nothrow_move_assignable_v<T>) = default;

    using completion_signatures =
        esp::execution::completion_signatures<esp::execution::set_value_t(T)>;

    template <class Receiver> struct operation {
        using operation_state_concept = esp::execution::operation_state_tag;
        T value;
        [[no_unique_address]] Receiver receiver;

        void start() & noexcept {
            esp::execution::set_value(std::move(receiver), std::move(value));
        }
    };

    auto connect(esp::execution::receiver auto&& receiver) && noexcept(
        std::is_nothrow_move_constructible_v<T> &&
        std::is_nothrow_constructible_v<std::decay_t<decltype(receiver)>, decltype(receiver)>) {
        return operation<std::decay_t<decltype(receiver)>>{
            std::move(value), std::forward<decltype(receiver)>(receiver)};
    }
};

// Strict single-channel receiver archetypes: expose ONLY the single expected completion CPO.

template <class Env, class... Ts> struct strict_value_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env{};
    std::tuple<Ts...>* out = nullptr;
    int* completions = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_value(Ts... values) && noexcept {
        if (out != nullptr) {
            *out = std::tuple<Ts...>{std::move(values)...};
        }
        if (completions != nullptr) {
            ++(*completions);
        }
    }
};

template <class Env, class E> struct strict_error_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env{};
    E* out = nullptr;
    int* completions = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_error(E error) && noexcept {
        if (out != nullptr) {
            *out = std::move(error);
        }
        if (completions != nullptr) {
            ++(*completions);
        }
    }
};

template <class Env = esp::execution::empty_env> struct strict_stopped_receiver {
    using receiver_concept = esp::execution::receiver_tag;

    [[no_unique_address]] Env env{};
    int* completions = nullptr;

    auto get_env() const noexcept -> Env { return env; }

    void set_stopped() && noexcept {
        if (completions != nullptr) {
            ++(*completions);
        }
    }
};

// Allocator archetypes.

struct allocation_counts {
    std::size_t allocations = 0;
    std::size_t deallocations = 0;

    auto balanced() const noexcept -> bool { return allocations == deallocations; }
};

template <class T> struct counting_allocator {
    using value_type = T;
    allocation_counts* counts = nullptr;

    counting_allocator() = default;
    explicit counting_allocator(allocation_counts* target) noexcept : counts(target) {}
    explicit counting_allocator(allocation_counts& target) noexcept : counts(&target) {}

    template <class U>
    counting_allocator(const counting_allocator<U>& other) noexcept : counts(other.counts) {}

    auto allocate(std::size_t n) -> T* {
        if (counts != nullptr) {
            ++counts->allocations;
        }
        return std::allocator<T>{}.allocate(n);
    }

    void deallocate(T* ptr, std::size_t n) noexcept {
        if (counts != nullptr) {
            ++counts->deallocations;
        }
        std::allocator<T>{}.deallocate(ptr, n);
    }

    auto operator==(const counting_allocator&) const noexcept -> bool = default;
};

// Negative archetype omitting operator== to verify simple_allocator rejection.
template <class T> struct non_equality_allocator {
    using value_type = T;
    auto allocate(std::size_t n) -> T* { return std::allocator<T>{}.allocate(n); }
    void deallocate(T* ptr, std::size_t n) noexcept { std::allocator<T>{}.deallocate(ptr, n); }
};

// Forwarding-env matching and environment-dependent sender archetypes.

template <class Env> struct unwrap_forwarding_env {
    using type = std::remove_cvref_t<Env>;
};

template <class Inner>
struct unwrap_forwarding_env<esp::execution::support::forwarding_env<Inner>> {
    using type = std::remove_cvref_t<Inner>;
};

template <class Env, class RequiredEnv>
concept matches_required_env =
    std::same_as<typename unwrap_forwarding_env<std::remove_cvref_t<Env>>::type, RequiredEnv>;

// A sender whose signatures and connections require a receiver environment.
// Its attributes deliberately do not supply that environment during assembly.
template <esp::execution::sender Source, class RequiredEnv> struct environment_only_sender {
    using sender_concept = esp::execution::sender_tag;
    Source source;

    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        if constexpr (sizeof...(Env) == 0) {
            throw esp::execution::dependent_sender_error{};
        } else if constexpr ((matches_required_env<Env, RequiredEnv> && ...) &&
                             esp::execution::sender_in<Source, Env...>) {
            return esp::execution::get_completion_signatures<Source, Env...>();
        } else {
            throw esp::execution::invalid_completion_signatures_error{};
        }
    }

    decltype(auto) get_env() const noexcept { return esp::execution::get_env(source); }

    auto connect(
        esp::execution::detail::receiver_for_sender<environment_only_sender> auto receiver) const&
        requires std::copy_constructible<Source>
    {
        return esp::execution::connect(source, std::move(receiver));
    }
    auto
    connect(esp::execution::detail::receiver_for_sender<environment_only_sender> auto receiver) && {
        return esp::execution::connect(std::move(source), std::move(receiver));
    }
};

struct probe_operation {
    using operation_state_concept = esp::execution::operation_state_tag;
    void start() & noexcept {}
};

template <class Sender, class Receiver>
concept can_connect = requires(Sender&& sender, Receiver&& receiver) {
    esp::execution::connect(std::forward<Sender>(sender), std::forward<Receiver>(receiver));
};

template <class Env, class Query>
concept has_query = requires(const Env& env, Query query) { env.query(query); };

template <class... Signatures> struct signature_sender {
    using sender_concept = esp::execution::sender_tag;
    using completion_signatures = esp::execution::completion_signatures<Signatures...>;
};

struct noninvocable_callable {};

struct rvalue_only_sender {
    using sender_concept = esp::execution::sender_tag;
    using completion_signatures =
        esp::execution::completion_signatures<esp::execution::set_value_t()>;
    auto connect(esp::execution::receiver auto&&) && { return probe_operation{}; }
};

template <class Source, class Receiver>
concept source_connectable_to = requires(Source& source, Receiver&& receiver) {
    { source.connect(std::forward<Receiver>(receiver)) } -> esp::execution::operation_state;
};

template <esp::execution::sender Source> class move_only_sender {
public:
    using sender_concept = esp::execution::sender_tag;

    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        return esp::execution::get_completion_signatures<Source, Env...>();
    }

    explicit move_only_sender(Source source)
        : source_(std::make_unique<Source>(std::move(source))) {}

    decltype(auto) get_env() const noexcept { return esp::execution::get_env(*source_); }

    auto connect(esp::execution::receiver auto&& receiver) const& noexcept(
        noexcept(source_->connect(std::forward<decltype(receiver)>(receiver))))
        requires source_connectable_to<Source, decltype(receiver)>
    {
        return source_->connect(std::forward<decltype(receiver)>(receiver));
    }

private:
    std::unique_ptr<Source> source_;
};

} // namespace esp_execution_test
