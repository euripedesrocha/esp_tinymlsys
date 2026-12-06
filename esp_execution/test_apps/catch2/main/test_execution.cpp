// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <concepts>
#include <functional>
#include <memory>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/completion_storage.hpp"
#include "esp_execution/support/sender_adaptor.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {

using namespace esp::execution;

using execution_context_id = std::thread::id;

execution_context_id current_execution_context() noexcept { return std::this_thread::get_id(); }

struct move_counted {
    explicit move_counted(int* moves) : moves(moves) {}

    move_counted(const move_counted&) = delete;
    move_counted(move_counted&& other) noexcept : moves(other.moves) { *moves += 1; }

    int* moves;
};

struct probe {
    int values = 0;
    int arity = -1;
    int first = 0;
    int second = 0;
    int errors = 0;
    int error = 0;
    int stopped = 0;

    [[nodiscard]] int completions() const noexcept { return values + errors + stopped; }
};

struct probe_receiver {
    using receiver_concept = receiver_tag;

    probe* result;

    empty_env get_env() const noexcept { return {}; }

    void set_value() && noexcept { record_value(0); }

    void set_value(int value) && noexcept {
        record_value(1);
        result->first = value;
    }

    void set_value(int first, int second) && noexcept {
        record_value(2);
        result->first = first;
        result->second = second;
    }

    void set_value(std::unique_ptr<int>&& value) && noexcept {
        record_value(1);
        result->first = *value;
    }

    void set_value(move_counted&&) && noexcept { record_value(1); }

    void set_error(int value) && noexcept {
        result->errors += 1;
        result->error = value;
    }

    void set_stopped() && noexcept { result->stopped += 1; }

private:
    void record_value(int arity) noexcept {
        result->values += 1;
        result->arity = arity;
    }
};

struct thread_recording_receiver {
    using receiver_concept = receiver_tag;

    execution_context_id* completion_context;

    empty_env get_env() const noexcept { return {}; }

    void set_value(int) && noexcept { *completion_context = current_execution_context(); }
};

struct memberless_receiver {
    using receiver_concept = receiver_tag;
};

struct immovable_receiver {
    using receiver_concept = receiver_tag;

    immovable_receiver() = default;
    immovable_receiver(immovable_receiver&&) = delete;
};

struct move_only_probe_receiver : probe_receiver {
    explicit move_only_probe_receiver(probe* state) : probe_receiver{state} {}
    move_only_probe_receiver(const move_only_probe_receiver&) = delete;
    move_only_probe_receiver(move_only_probe_receiver&&) = default;
};

struct throwing_move_receiver : probe_receiver {
    throwing_move_receiver(throwing_move_receiver&&) noexcept(false);
};

struct invalid_completion_receiver {
    using receiver_concept = receiver_tag;

    void set_value(int) && {}
    int set_error(int) && noexcept { return 0; }
    void set_stopped() && {}
};

struct custom_env_query : forwarding_query_t {};

struct custom_env {
    int value;

    constexpr auto query(custom_env_query) const noexcept -> int { return value; }
};

struct throwing_env_receiver {
    using receiver_concept = receiver_tag;

    custom_env get_env() const { return {0}; }
};

struct custom_env_receiver : probe_receiver {
    custom_env_receiver(probe* result, int environment_value)
        : probe_receiver{result}, environment_value(environment_value) {}

    custom_env get_env() const noexcept { return {environment_value}; }

    int environment_value;
};

struct throwing_start_operation {
    using operation_state_concept = operation_state_tag;
    void start() &;
};

struct nonvoid_start_operation {
    using operation_state_concept = operation_state_tag;
    int start() & noexcept { return 0; }
};

struct untagged_startable {
    void start() & noexcept {}
};

struct simple_operation {
    using operation_state_concept = operation_state_tag;
    void start() & noexcept {}
};

struct immovable_sender {
    using sender_concept = sender_tag;

    immovable_sender() = default;
    immovable_sender(immovable_sender&&) = delete;
};

struct sender_without_signatures {
    using sender_concept = sender_tag;
};

struct minimal_sender {
    using sender_concept = sender_tag;

    using completion_signatures = esp::execution::completion_signatures<set_value_t()>;
};

struct malformed_signatures_sender {
    using sender_concept = sender_tag;

    using completion_signatures = esp::execution::completion_signatures<int>;
};

struct multi_signature_sender {
    using sender_concept = sender_tag;

    using completion_signatures =
        esp::execution::completion_signatures<set_value_t(int), set_value_t(int, int),
                                              set_error_t(int), set_stopped_t()>;
};

template <bool IsNoexcept> struct connect_sender {
    using sender_concept = sender_tag;

    using completion_signatures = esp::execution::completion_signatures<set_value_t()>;

    constexpr auto connect(receiver auto&&) && noexcept(IsNoexcept) { return simple_operation{}; }
};

struct nonoperation_connect_sender : minimal_sender {
    constexpr int connect(receiver auto&&) && noexcept { return 0; }
};

class environment_observing_sender {
    template <class Receiver> class operation {
    public:
        using operation_state_concept = operation_state_tag;

        explicit operation(Receiver receiver) : receiver_(std::move(receiver)) {}

        operation(const operation&) = delete;
        operation(operation&&) = delete;
        operation& operator=(const operation&) = delete;
        operation& operator=(operation&&) = delete;

        void start() & noexcept {
            const auto environment = esp::execution::get_env(receiver_);
            esp::execution::set_value(std::move(receiver_), environment.query(custom_env_query{}));
        }

    private:
        Receiver receiver_;
    };

public:
    using sender_concept = sender_tag;

    explicit environment_observing_sender(int attribute) : attribute_(attribute) {}

    using completion_signatures = esp::execution::completion_signatures<set_value_t(int)>;

    custom_env get_env() const noexcept { return {attribute_}; }

    auto connect(receiver auto&& receiver) && {
        using receiver_type = std::decay_t<decltype(receiver)>;
        return operation<receiver_type>{std::forward<decltype(receiver)>(receiver)};
    }

private:
    int attribute_;
};

struct throwing_callable {
    int operator()(int value) const { return value; }
};

struct increment_callable {
    int operator()(int value) const noexcept { return value + 1; }
};

struct void_callable {
    void operator()(int) const noexcept {}
};

struct multi_signature_callable {
    long operator()(int value) const noexcept { return value; }
    int operator()(int first, int second) const noexcept { return first + second; }
};

struct uniform_signature_callable {
    int operator()(int value) const noexcept { return value; }
    int operator()(int first, int second) const noexcept { return first + second; }
};

using esp_execution_test::noninvocable_callable;

struct move_only_callable {
    explicit move_only_callable(std::unique_ptr<int> increment) : increment(std::move(increment)) {}

    int operator()(int value) const noexcept { return value + *increment; }

    std::unique_ptr<int> increment;
};

struct unmarked_adaptor {
    constexpr auto operator()(sender auto&& sender) const {
        return std::forward<decltype(sender)>(sender);
    }
};

struct nonsender_adaptor : sender_adaptor_closure<nonsender_adaptor> {
    constexpr int operator()(sender auto&&) const { return 0; }
};

struct copy_only_value {
    copy_only_value() = default;
    copy_only_value(const copy_only_value&) = default;
    copy_only_value(copy_only_value&&) = delete;
};

using one_sender = decltype(just(1));
using error_sender = decltype(just_error(17));
using stopped_sender = decltype(just_stopped());
using move_only_sender = decltype(just(std::make_unique<int>(1)));
using one_operation = decltype(connect(std::declval<one_sender>(), probe_receiver{nullptr}));
using copyable_then_closure = decltype(then(increment_callable{}));
using move_only_then_closure = decltype(then(std::declval<move_only_callable>()));
using move_only_then_sender =
    decltype(then(std::declval<one_sender>(), std::declval<move_only_callable>()));

template <class Sender, class Callable>
concept can_then = requires(Sender&& sender, Callable&& callable) {
    requires sender_in<decltype(then(std::forward<Sender>(sender),
                                     std::forward<Callable>(callable)))>;
};

template <class... Values>
concept can_just = requires(Values&&... values) { just(std::forward<Values>(values)...); };

template <class Operation>
concept can_start = requires(Operation& operation) { start(operation); };

template <class Sender, class Receiver>
concept can_connect = requires(Sender&& sender, Receiver&& receiver) {
    { connect(std::forward<Sender>(sender), std::forward<Receiver>(receiver)) } -> operation_state;
};

template <template <class...> class Type, class... Arguments>
concept can_form_type = requires { typename Type<Arguments...>; };

template <class Sender, class Closure>
concept can_pipe = requires(Sender&& sender, Closure&& closure) {
    std::forward<Sender>(sender) | std::forward<Closure>(closure);
};

template <class Object>
concept can_get_env = requires(const Object& object) { get_env(object); };

template <class Receiver>
concept can_set_value =
    requires(Receiver&& receiver) { set_value(std::forward<Receiver>(receiver), 1); };

template <class Receiver>
concept can_set_error =
    requires(Receiver&& receiver) { set_error(std::forward<Receiver>(receiver), 1); };

template <class Receiver>
concept can_set_stopped =
    requires(Receiver&& receiver) { set_stopped(std::forward<Receiver>(receiver)); };

template <class SelectedTag, class Replacement>
inline constexpr auto replace_selected_signature = []<class Tag, class... Arguments> {
    using result = std::conditional_t<std::same_as<Tag, SelectedTag>, Replacement,
                                      completion_signatures<Tag(Arguments...)>>;
    return std::type_identity<result>{};
};

inline constexpr auto undefined_signature_mapping = []<class... Arguments>
    requires false
{};

template <class SignatureList, auto Transform>
concept can_map_completion_signatures =
    requires { typename support::map_completion_signatures_t<SignatureList, Transform>; };

template <class SignatureList, auto Transform>
concept can_form_completion_storage =
    requires { typename support::completion_storage_t<SignatureList, Transform>; };

struct read_alpha_query : forwarding_query_t {
    constexpr auto operator()(const auto& e) const noexcept -> decltype(auto(e.query(*this))) {
        return e.query(*this);
    }
};

struct read_beta_query : forwarding_query_t {
    constexpr auto operator()(const auto& e) const noexcept -> decltype(auto(e.query(*this))) {
        return e.query(*this);
    }
};

struct read_local_query {
    constexpr auto operator()(const auto& e) const noexcept -> decltype(auto(e.query(*this))) {
        return e.query(*this);
    }
};

struct read_throwing_query : forwarding_query_t {
    auto operator()(const auto& e) const -> decltype(auto(e.query(*this))) {
        return e.query(*this);
    }
};

struct throwing_query_env {
    bool should_throw = false;
    auto query(read_throwing_query) const -> int {
        if (should_throw) {
            throw std::runtime_error("query failed");
        }
        return 99;
    }
};

} // namespace

TEST_CASE("public vocabulary concepts distinguish each role", "[concepts]") {
    STATIC_REQUIRE(sender<one_sender>);
    STATIC_REQUIRE(sender<error_sender>);
    STATIC_REQUIRE(sender<stopped_sender>);
    STATIC_REQUIRE(sender<sender_without_signatures>);
    STATIC_REQUIRE_FALSE(sender_in<sender_without_signatures>);
    STATIC_REQUIRE(sender_in<minimal_sender>);
    STATIC_REQUIRE_FALSE(sender_in<malformed_signatures_sender>);
    STATIC_REQUIRE_FALSE(sender<immovable_sender>);

    STATIC_REQUIRE(receiver<probe_receiver>);
    STATIC_REQUIRE(receiver<memberless_receiver>);
    STATIC_REQUIRE_FALSE(receiver<immovable_receiver>);
    STATIC_REQUIRE_FALSE(receiver<throwing_move_receiver>);
    STATIC_REQUIRE(receiver<move_only_probe_receiver>);
    STATIC_REQUIRE_FALSE(receiver<move_only_probe_receiver&>);
    STATIC_REQUIRE_FALSE(receiver<const move_only_probe_receiver&>);
    STATIC_REQUIRE_FALSE(receiver<throwing_env_receiver>);

    STATIC_REQUIRE(operation_state<one_operation>);
    STATIC_REQUIRE_FALSE(operation_state<throwing_start_operation>);
    STATIC_REQUIRE_FALSE(operation_state<nonvoid_start_operation>);
    STATIC_REQUIRE_FALSE(operation_state<untagged_startable>);
}

TEST_CASE("public customization operations enforce their contracts", "[concepts][cpo]") {
    STATIC_REQUIRE(can_get_env<probe_receiver>);
    STATIC_REQUIRE(can_get_env<memberless_receiver>);
    STATIC_REQUIRE_FALSE(can_get_env<throwing_env_receiver>);
    STATIC_REQUIRE(
        std::same_as<decltype(get_env(std::declval<const memberless_receiver&>())), empty_env>);
    STATIC_REQUIRE(std::same_as<env_of_t<probe_receiver>, empty_env>);
    STATIC_REQUIRE(std::same_as<env_of_t<custom_env_receiver>, custom_env>);

    STATIC_REQUIRE(can_set_value<probe_receiver>);
    STATIC_REQUIRE(can_set_error<probe_receiver>);
    STATIC_REQUIRE(can_set_stopped<probe_receiver>);
    STATIC_REQUIRE_FALSE(can_set_value<memberless_receiver>);
    STATIC_REQUIRE_FALSE(can_set_error<memberless_receiver>);
    STATIC_REQUIRE_FALSE(can_set_stopped<memberless_receiver>);
    STATIC_REQUIRE_FALSE(can_set_value<invalid_completion_receiver>);
    STATIC_REQUIRE_FALSE(can_set_error<invalid_completion_receiver>);
    STATIC_REQUIRE_FALSE(can_set_stopped<invalid_completion_receiver>);

    STATIC_REQUIRE(can_start<one_operation>);
    STATIC_REQUIRE_FALSE(can_start<throwing_start_operation>);
    STATIC_REQUIRE_FALSE(can_start<nonvoid_start_operation>);
    STATIC_REQUIRE_FALSE(can_start<untagged_startable>);

    using nothrow_sender = connect_sender<true>;
    using potentially_throwing_sender = connect_sender<false>;
    STATIC_REQUIRE(can_connect<nothrow_sender, probe_receiver>);
    STATIC_REQUIRE(can_connect<potentially_throwing_sender, probe_receiver>);
    STATIC_REQUIRE(
        noexcept(connect(std::declval<nothrow_sender>(), std::declval<probe_receiver>())));
    STATIC_REQUIRE_FALSE(noexcept(
        connect(std::declval<potentially_throwing_sender>(), std::declval<probe_receiver>())));
}

TEST_CASE("connect rejects invalid member connections without substitution errors",
          "[connect][concepts]") {
    STATIC_REQUIRE_FALSE(can_connect<minimal_sender, probe_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<nonoperation_connect_sender, probe_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<connect_sender<true>&, probe_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<connect_sender<true>, int>);
    STATIC_REQUIRE_FALSE(detail::is_nothrow_member_connect_v<minimal_sender, probe_receiver>);
    STATIC_REQUIRE_FALSE(
        detail::is_nothrow_member_connect_v<nonoperation_connect_sender, probe_receiver>);
    STATIC_REQUIRE_FALSE(
        detail::is_nothrow_member_connect_v<connect_sender<true>&, probe_receiver>);
    STATIC_REQUIRE_FALSE(detail::is_nothrow_member_connect_v<connect_sender<true>, int>);
}

TEST_CASE("receiver compatibility validates the owned completion target", "[receiver][concepts]") {
    STATIC_REQUIRE(detail::receiver_for_sender<probe_receiver, one_sender>);
    STATIC_REQUIRE(detail::receiver_for_sender<probe_receiver&, one_sender>);
    STATIC_REQUIRE(detail::receiver_for_sender<const probe_receiver&, one_sender>);
    STATIC_REQUIRE(detail::receiver_for_sender<move_only_probe_receiver, one_sender>);
    STATIC_REQUIRE_FALSE(detail::receiver_for_sender<move_only_probe_receiver&, one_sender>);
    STATIC_REQUIRE_FALSE(detail::receiver_for_sender<memberless_receiver, one_sender>);
    STATIC_REQUIRE_FALSE(detail::receiver_for_sender<throwing_env_receiver, one_sender>);
    STATIC_REQUIRE_FALSE(detail::receiver_for_sender<invalid_completion_receiver, one_sender>);
    STATIC_REQUIRE_FALSE(detail::receiver_for_sender<int, one_sender>);

    STATIC_REQUIRE(can_connect<one_sender, probe_receiver&>);
    STATIC_REQUIRE(can_connect<one_sender, move_only_probe_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<one_sender, move_only_probe_receiver&>);
    STATIC_REQUIRE_FALSE(can_connect<one_sender, memberless_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<one_sender, invalid_completion_receiver>);
}

TEST_CASE("sender storage types establish their structural invariants", "[concepts][ownership]") {
    STATIC_REQUIRE(can_form_type<detail::just_sender, set_value_t, int>);
    STATIC_REQUIRE(can_form_type<detail::just_sender, set_stopped_t>);
    STATIC_REQUIRE_FALSE(can_form_type<detail::just_sender, set_error_t>);
    STATIC_REQUIRE_FALSE(can_form_type<detail::just_sender, set_stopped_t, int>);
    STATIC_REQUIRE_FALSE(can_form_type<detail::just_sender, set_value_t, copy_only_value>);
    STATIC_REQUIRE(can_form_type<support::sender_adaptor_binding, increment_callable>);
    STATIC_REQUIRE_FALSE(can_form_type<support::sender_adaptor_binding, copy_only_value>);
}

TEST_CASE("then checks receiver compatibility at connection", "[then][concepts]") {
    using work = decltype(then(std::declval<one_sender>(), increment_callable{}));
    STATIC_REQUIRE(can_connect<work, probe_receiver&>);
    STATIC_REQUIRE_FALSE(can_connect<work, memberless_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<const work&, memberless_receiver>);
}

TEST_CASE("connections copy lvalue receivers and complete the owned copy", "[connect][ownership]") {
    probe completion;
    probe replacement;
    probe_receiver receiver{&completion};
    auto first = connect(just(40), receiver);
    receiver.result = &replacement;
    start(first);
    REQUIRE(completion.first == 40);
    REQUIRE(completion.values == 1);
    REQUIRE(replacement.completions() == 0);

    receiver.result = &completion;
    auto second = connect(just(41) | then(increment_callable{}), std::as_const(receiver));
    receiver.result = &replacement;
    start(second);
    REQUIRE(completion.first == 42);
    REQUIRE(completion.values == 2);
    REQUIRE(replacement.completions() == 0);
}

TEST_CASE("reflected type lists concatenate and deduplicate without reordering",
          "[signatures][meta]") {
    using alias = int;
    using function = void(int&);
    using first = support::type_list<alias, const int, int&, function>;
    using second = std::tuple<function, long, int&, int>;
    STATIC_REQUIRE(std::same_as<support::type_list_cat_t<>, support::type_list<>>);
    STATIC_REQUIRE(std::same_as<support::unique_types_t<>, support::type_list<>>);
    STATIC_REQUIRE(std::same_as<
                   support::type_list_cat_t<support::type_list<>, first, second>,
                   support::type_list<int, const int, int&, function, function, long, int&, int>>);
    STATIC_REQUIRE(
        std::same_as<
            support::unique_types_t<alias, const int, int&, function, function, long, int&, int>,
            support::type_list<int, const int, int&, function, long>>);
    using merged = support::completion_signatures_cat_t<
        completion_signatures<set_error_t(long), set_value_t(int&)>, completion_signatures<>,
        completion_signatures<set_value_t(int&), set_stopped_t(), set_error_t(long)>>;
    STATIC_REQUIRE(
        std::same_as<merged,
                     completion_signatures<set_error_t(long), set_value_t(int&), set_stopped_t()>>);
    STATIC_REQUIRE(std::same_as<support::completion_signatures_cat_t<>, completion_signatures<>>);
}

TEST_CASE("completion signatures describe sender outcomes", "[signatures]") {
    using one_signatures = completion_signatures_of_t<one_sender>;
    using error_signatures = completion_signatures_of_t<error_sender>;
    using stopped_signatures = completion_signatures_of_t<stopped_sender>;

    STATIC_REQUIRE(std::same_as<one_signatures, completion_signatures<set_value_t(int)>>);
    STATIC_REQUIRE(std::same_as<error_signatures, completion_signatures<set_error_t(int)>>);
    STATIC_REQUIRE(std::same_as<stopped_signatures, completion_signatures<set_stopped_t()>>);
}

TEST_CASE("completion signature mapping flattens and deduplicates its results", "[signatures]") {
    using input = completion_signatures<set_value_t(int), set_error_t(long), set_stopped_t()>;
    using replacement =
        completion_signatures<set_error_t(long), set_value_t(short), set_error_t(long)>;
    using mapped =
        support::map_completion_signatures_t<input,
                                             replace_selected_signature<set_value_t, replacement>>;
    STATIC_REQUIRE(
        std::same_as<
            mapped, completion_signatures<set_error_t(long), set_value_t(short), set_stopped_t()>>);
    STATIC_REQUIRE(
        std::same_as<support::map_completion_signatures_t<
                         input, replace_selected_signature<set_value_t, completion_signatures<>>>,
                     completion_signatures<set_error_t(long), set_stopped_t()>>);
    STATIC_REQUIRE(std::same_as<support::map_completion_signatures_t<
                                    completion_signatures<set_value_t(int), set_value_t(long)>,
                                    replace_selected_signature<set_value_t, replacement>>,
                                completion_signatures<set_error_t(long), set_value_t(short)>>);
    STATIC_REQUIRE(
        std::same_as<support::map_completion_signatures_t<
                         completion_signatures<set_value_t(int&), set_error_t(const long&)>,
                         replace_selected_signature<set_error_t, completion_signatures<>>>,
                     completion_signatures<set_value_t(int&)>>);
    // No input signatures means the mapping must not be instantiated.
    STATIC_REQUIRE(std::same_as<support::map_completion_signatures_t<completion_signatures<>,
                                                                     undefined_signature_mapping>,
                                completion_signatures<>>);
}

TEST_CASE("completion signature transformations receive the tag and original arguments",
          "[signatures]") {
    constexpr auto as_tuple = []<class Tag, class... Arguments> {
        return std::type_identity<std::tuple<Tag, Arguments...>>{};
    };
    STATIC_REQUIRE(std::same_as<support::apply_completion_signature_t<set_value_t(int&), as_tuple>,
                                std::tuple<set_value_t, int&>>);
    STATIC_REQUIRE(
        std::same_as<support::apply_completion_signature_t<set_error_t(const long&), as_tuple>,
                     std::tuple<set_error_t, const long&>>);
    STATIC_REQUIRE(std::same_as<support::apply_completion_signature_t<set_value_t(), as_tuple>,
                                std::tuple<set_value_t>>);
    STATIC_REQUIRE(std::same_as<support::apply_completion_signature_t<set_stopped_t(), as_tuple>,
                                std::tuple<set_stopped_t>>);
    STATIC_REQUIRE_FALSE(support::completion_signature_transformable<int, as_tuple>);
    STATIC_REQUIRE_FALSE(support::completion_signature_transformable<int(int), as_tuple>);
}

TEST_CASE("completion transformations reject unavailable calls and malformed results cleanly",
          "[signatures][constraints]") {
    constexpr auto value_only = []<class Tag, class... Arguments>
        requires std::same_as<Tag, set_value_t>
    { return std::type_identity<completion_signatures<Tag(Arguments...)>>{}; };
    constexpr auto not_a_type = []<class Tag, class... Arguments> { return 0; };
    constexpr auto not_signatures = []<class Tag, class... Arguments> {
        return std::type_identity<int>{};
    };
    using value = completion_signatures<set_value_t(int)>;
    using mixed = completion_signatures<set_value_t(int), set_error_t(long)>;
    STATIC_REQUIRE(can_map_completion_signatures<value, value_only>);
    STATIC_REQUIRE_FALSE(can_map_completion_signatures<mixed, value_only>);
    STATIC_REQUIRE_FALSE(can_form_completion_storage<mixed, value_only>);
    STATIC_REQUIRE_FALSE(support::completion_signature_transformable<set_value_t(int), not_a_type>);
    STATIC_REQUIRE_FALSE(can_map_completion_signatures<value, not_a_type>);
    STATIC_REQUIRE_FALSE(can_form_completion_storage<value, not_a_type>);
    STATIC_REQUIRE_FALSE(can_map_completion_signatures<value, not_signatures>);
    STATIC_REQUIRE_FALSE(can_map_completion_signatures<int, value_only>);
    STATIC_REQUIRE_FALSE(can_form_completion_storage<int, value_only>);
    STATIC_REQUIRE(std::same_as<support::completion_storage_t<value, not_signatures>,
                                std::variant<std::monostate, int>>);
}

TEST_CASE("completion storage keeps the first occurrence of each transformed alternative",
          "[signatures][storage]") {
    constexpr auto decayed_tuple = []<class Tag, class... Arguments> {
        return std::type_identity<std::tuple<Tag, std::decay_t<Arguments>...>>{};
    };
    using input =
        completion_signatures<set_value_t(int&), set_error_t(const long&), set_value_t(const int&),
                              set_stopped_t(), set_error_t(long)>;
    STATIC_REQUIRE(
        std::same_as<support::completion_storage_t<input, decayed_tuple>,
                     std::variant<std::monostate, std::tuple<set_value_t, int>,
                                  std::tuple<set_error_t, long>, std::tuple<set_stopped_t>>>);
    constexpr auto value_storage = []<class Tag, class... Arguments> {
        if constexpr (std::same_as<Tag, set_value_t>) {
            return std::type_identity<std::tuple<std::decay_t<Arguments>...>>{};
        } else {
            return std::type_identity<std::monostate>{};
        }
    };
    STATIC_REQUIRE(std::same_as<support::completion_storage_t<input, value_storage>,
                                std::variant<std::monostate, std::tuple<int>>>);
    STATIC_REQUIRE(
        std::same_as<
            support::completion_storage_t<completion_signatures<>, undefined_signature_mapping>,
            std::variant<std::monostate>>);
}

TEST_CASE("completion signature predicates check every signature", "[signatures][concepts]") {
    constexpr auto is_value = []<class Signature> {
        return support::completion_signature_matches_tag_v<Signature, set_value_t>;
    };

    STATIC_REQUIRE(support::all_completion_signatures_satisfy_v<completion_signatures<>, is_value>);
    STATIC_REQUIRE(
        support::all_completion_signatures_satisfy_v<completion_signatures<set_value_t()>,
                                                     is_value>);
    STATIC_REQUIRE(support::all_completion_signatures_satisfy_v<
                   completion_signatures<set_value_t(), set_value_t(int)>, is_value>);
    STATIC_REQUIRE_FALSE(support::all_completion_signatures_satisfy_v<
                         completion_signatures<set_error_t(int), set_value_t()>, is_value>);
    STATIC_REQUIRE_FALSE(support::all_completion_signatures_satisfy_v<
                         completion_signatures<set_value_t(), set_stopped_t()>, is_value>);
    STATIC_REQUIRE_FALSE(support::all_completion_signatures_satisfy_v<int, is_value>);
}

TEST_CASE("selected completion predicates inspect only their channel's arguments",
          "[signatures][concepts]") {
    constexpr auto is_int = []<class Argument> { return std::same_as<Argument, int>; };
    using value_and_terminals =
        completion_signatures<set_value_t(int), set_error_t(long), set_stopped_t()>;

    STATIC_REQUIRE(support::all_selected_completion_signatures_satisfy_v<value_and_terminals,
                                                                         set_value_t, is_int>);
    STATIC_REQUIRE_FALSE(
        support::all_selected_completion_signatures_satisfy_v<value_and_terminals, set_error_t,
                                                              is_int>);
    STATIC_REQUIRE_FALSE(
        support::all_selected_completion_signatures_satisfy_v<
            completion_signatures<set_value_t(int), set_value_t(long)>, set_value_t, is_int>);
    STATIC_REQUIRE(support::all_selected_completion_signatures_satisfy_v<
                   completion_signatures<set_error_t(int), set_value_t(), set_stopped_t()>,
                   set_error_t, is_int>);

    // is_int cannot be called without a template argument. These channels must
    // be skipped, not merely have their predicate results discarded.
    STATIC_REQUIRE(support::all_selected_completion_signatures_satisfy_v<
                   completion_signatures<set_stopped_t()>, set_value_t, is_int>);
    STATIC_REQUIRE(support::all_selected_completion_signatures_satisfy_v<completion_signatures<>,
                                                                         set_value_t, is_int>);
    STATIC_REQUIRE_FALSE(
        support::all_selected_completion_signatures_satisfy_v<int, set_value_t, is_int>);

    constexpr auto no_arguments = []<class... Arguments> { return sizeof...(Arguments) == 0; };
    STATIC_REQUIRE(support::all_selected_completion_signatures_satisfy_v<
                   completion_signatures<set_stopped_t()>, set_stopped_t, no_arguments>);
    STATIC_REQUIRE(
        support::all_selected_completion_signatures_satisfy_v<completion_signatures<set_value_t()>,
                                                              set_value_t, no_arguments>);
    STATIC_REQUIRE_FALSE(
        support::all_selected_completion_signatures_satisfy_v<value_and_terminals, set_value_t,
                                                              no_arguments>);

    constexpr auto borrowed_arguments = []<class... Arguments> {
        return std::same_as<std::tuple<Arguments...>, std::tuple<int&, const long&>>;
    };
    STATIC_REQUIRE(support::all_selected_completion_signatures_satisfy_v<
                   completion_signatures<set_value_t(int&, const long&)>, set_value_t,
                   borrowed_arguments>);
    STATIC_REQUIRE_FALSE(support::all_selected_completion_signatures_satisfy_v<
                         completion_signatures<set_value_t(const long&, int&)>, set_value_t,
                         borrowed_arguments>);
}

TEST_CASE("then transforms every advertised value signature", "[then][signatures]") {
    STATIC_REQUIRE_FALSE(std::same_as<then_t, upon_error_t>);
    STATIC_REQUIRE_FALSE(std::same_as<then_t, upon_stopped_t>);
    STATIC_REQUIRE_FALSE(std::same_as<upon_error_t, upon_stopped_t>);

    using value_then_sender = decltype(then(std::declval<one_sender>(), increment_callable{}));
    using void_then_sender = decltype(then(std::declval<one_sender>(), void_callable{}));
    using multi_then_sender =
        decltype(then(std::declval<multi_signature_sender>(), multi_signature_callable{}));
    using deduplicated_then_sender =
        decltype(then(std::declval<multi_signature_sender>(), uniform_signature_callable{}));
    using error_then_sender = decltype(then(std::declval<error_sender>(), noninvocable_callable{}));
    using stopped_then_sender =
        decltype(then(std::declval<stopped_sender>(), noninvocable_callable{}));

    STATIC_REQUIRE(std::same_as<completion_signatures_of_t<value_then_sender>,
                                completion_signatures<set_value_t(int)>>);
    STATIC_REQUIRE(std::same_as<completion_signatures_of_t<void_then_sender>,
                                completion_signatures<set_value_t()>>);
    STATIC_REQUIRE(std::same_as<completion_signatures_of_t<multi_then_sender>,
                                completion_signatures<set_value_t(long), set_value_t(int),
                                                      set_error_t(int), set_stopped_t()>>);
    STATIC_REQUIRE(
        std::same_as<completion_signatures_of_t<deduplicated_then_sender>,
                     completion_signatures<set_value_t(int), set_error_t(int), set_stopped_t()>>);
    STATIC_REQUIRE(std::same_as<completion_signatures_of_t<error_then_sender>,
                                completion_signatures<set_error_t(int)>>);
    STATIC_REQUIRE(std::same_as<completion_signatures_of_t<stopped_then_sender>,
                                completion_signatures<set_stopped_t()>>);
    STATIC_REQUIRE(can_then<multi_signature_sender, multi_signature_callable>);
    STATIC_REQUIRE_FALSE(can_then<int, increment_callable>);
    STATIC_REQUIRE_FALSE(can_then<one_sender, noninvocable_callable>);
    STATIC_REQUIRE_FALSE(can_then<multi_signature_sender, increment_callable>);
    STATIC_REQUIRE(can_then<one_sender, throwing_callable>);
}

TEST_CASE("factory and adaptor constraints preserve ownership", "[concepts][adaptor]") {
    using int_array = int[2];

    STATIC_REQUIRE(can_just<int>);
    STATIC_REQUIRE(can_just<int&>);
    STATIC_REQUIRE(can_just<std::unique_ptr<int>>);
    STATIC_REQUIRE_FALSE(can_just<std::unique_ptr<int>&>);
    STATIC_REQUIRE_FALSE(can_just<copy_only_value&>);
    STATIC_REQUIRE_FALSE(can_just<int_array&>);

    STATIC_REQUIRE(
        std::derived_from<copyable_then_closure, sender_adaptor_closure<copyable_then_closure>>);
    STATIC_REQUIRE(can_pipe<one_sender, copyable_then_closure>);
    STATIC_REQUIRE(can_pipe<one_sender, copyable_then_closure&>);
    STATIC_REQUIRE(can_pipe<one_sender, move_only_then_closure>);
    STATIC_REQUIRE_FALSE(can_pipe<one_sender, move_only_then_closure&>);
    STATIC_REQUIRE_FALSE(std::copy_constructible<move_only_then_closure>);
    STATIC_REQUIRE_FALSE(can_pipe<one_sender, unmarked_adaptor>);
    STATIC_REQUIRE_FALSE(can_pipe<one_sender, nonsender_adaptor>);

    STATIC_REQUIRE(can_connect<const one_sender&, probe_receiver>);
    STATIC_REQUIRE(can_connect<move_only_sender, probe_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<move_only_sender&, probe_receiver>);
    STATIC_REQUIRE(can_connect<move_only_then_sender, probe_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<move_only_then_sender&, probe_receiver>);
}

TEST_CASE("library operation states cannot be copied or moved", "[operation_state]") {
    STATIC_REQUIRE_FALSE(std::copy_constructible<one_operation>);
    STATIC_REQUIRE_FALSE(std::move_constructible<one_operation>);
    STATIC_REQUIRE_FALSE(std::is_copy_assignable_v<one_operation>);
    STATIC_REQUIRE_FALSE(std::is_move_assignable_v<one_operation>);
}

TEST_CASE("just, just_error, and just_stopped deliver values/errors/stopped lazily",
          "[just][just_error][just_stopped][lifecycle]") {
    using namespace esp_execution_test;
    SECTION("connect does not start until start() is called") {
        auto op = connect_capture<int>(just(42));
        REQUIRE_FALSE(op.done());
        op.start();
        REQUIRE((op.valued() && op.value() == 42));
    }
    SECTION("just sends zero, one, and multiple values and move-only rvalues") {
        expect_void(just());
        expect_value(just(7), 7);
        expect_value(just(7, 9), 7, 9);
        auto op = connect_capture<std::unique_ptr<int>>(just(std::make_unique<int>(31)));
        op.start();
        REQUIRE((op.valued() && *op.value() == 31));
    }
    SECTION("just_error and just_stopped complete on start") {
        auto err_op = connect_capture<void, int>(just_error(17));
        REQUIRE_FALSE(err_op.done());
        err_op.start();
        REQUIRE((err_op.errored() && err_op.error() == 17));

        auto stop_op = connect_capture<void>(just_stopped());
        REQUIRE_FALSE(stop_op.done());
        stop_op.start();
        REQUIRE(stop_op.stopped());
    }
    SECTION("just moves storage once into sender and once into operation state") {
        probe result;
        int moves = 0;
        auto sender = just(move_counted{&moves});
        REQUIRE(moves == 1);
        auto op = connect(std::move(sender), probe_receiver{&result});
        REQUIRE(moves == 2);
        start(op);
        REQUIRE((moves == 2 && result.completions() == 1));
    }
    SECTION("copyable just sender creates independent operation states") {
        const auto sender = just(42);
        expect_value(sender, 42);
        expect_value(sender, 42);
    }
}

TEST_CASE("then transforms values lazily, supports pipes/move-only/bypass, and runs inline",
          "[then][lifecycle][environment]") {
    using namespace esp_execution_test;
    SECTION("transforms value lazily and maps void to empty completion") {
        int calls = 0, observed = 0;
        auto sender = then(just(40), [&calls](int v) noexcept {
            ++calls;
            return v + 2;
        });
        REQUIRE(calls == 0);
        auto op = connect_capture<int>(std::move(sender));
        REQUIRE((calls == 0 && !op.done()));
        op.start();
        REQUIRE((calls == 1 && op.valued() && op.value() == 42));

        expect_void(then(just(5), [&observed](int v) noexcept { observed = v; }));
        REQUIRE(observed == 5);
    }
    SECTION("supports pipe syntax, multi-arg inputs, copyable and move-only closures") {
        expect_value(just(20, 22) | then([](int a, int b) noexcept { return a + b; }), 42);

        const auto increment = then(increment_callable{});
        expect_value(increment(just(40)), 41);
        expect_value(just(41) | increment, 42);

        auto add = then(move_only_callable{std::make_unique<int>(2)});
        expect_value(just(40) | std::move(add), 42);
    }
    SECTION("forwards move-only inputs and delivers move-only results") {
        auto out_op = connect_capture<std::unique_ptr<int>>(
            then(just(40), [](int v) noexcept { return std::make_unique<int>(v + 2); }));
        out_op.start();
        REQUIRE((out_op.valued() && *out_op.value() == 42));

        expect_value(just(std::make_unique<int>(40)) |
                         then([](std::unique_ptr<int> v) noexcept { return *v + 2; }),
                     42);

        int observed = 0;
        expect_void(just(std::make_unique<int>(42)) |
                    then([&observed](std::unique_ptr<int> v) noexcept { observed = *v; }));
        REQUIRE(observed == 42);
    }
    SECTION("copyable then sender creates independent operation states") {
        int calls = 0;
        const auto sender = then(just(40), [&calls](int v) noexcept {
            ++calls;
            return v + 1;
        });
        expect_value(sender, 41);
        expect_value(sender, 41);
        REQUIRE(calls == 2);
    }
    SECTION("errors and stopped bypass then without requiring a value callable") {
        expect_error(then(just_error(17), noninvocable_callable{}), 17);
        expect_stopped(then(just_stopped(), noninvocable_callable{}));
    }
    SECTION("forwards sender and receiver environments") {
        auto sender = then(environment_observing_sender{7}, increment_callable{});
        REQUIRE(get_env(sender).query(custom_env_query{}) == 7);
        probe result;
        auto op = connect(std::move(sender), custom_env_receiver{&result, 41});
        start(op);
        REQUIRE((result.completions() == 1 && result.first == 42));
    }
    SECTION("completes synchronously on the thread calling start") {
        execution_context_id starting_context, callable_context, completion_context;
        std::thread worker([&] {
            starting_context = current_execution_context();
            auto op = connect(just(3) | then([&callable_context](int v) noexcept {
                                  callable_context = current_execution_context();
                                  return v;
                              }),
                              thread_recording_receiver{&completion_context});
            start(op);
        });
        worker.join();
        REQUIRE((callable_context == starting_context && completion_context == starting_context));
    }
}

TEST_CASE("execution::prop and execution::env compose and override queries left-to-right",
          "[environment][nonthrowing]") {
    struct q_a {};
    struct q_b {};
    struct q_a_derived : q_a {};
    struct q_multi {};
    struct multi_env {
        constexpr auto query(q_multi, int x, int y) const noexcept -> int { return x + y; }
    };
    struct noncopyable_sub_env {
        int value;
        explicit noncopyable_sub_env(int v) noexcept : value(v) {}
        noncopyable_sub_env(const noncopyable_sub_env&) = delete;
        noncopyable_sub_env(noncopyable_sub_env&&) = delete;
        auto query(q_a) const noexcept -> int { return value; }
    };

    // prop answers its exact query tag, returns const ValueType&, and applies EBO to QueryTag.
    const prop p_a{q_a{}, 10};
    STATIC_REQUIRE(sizeof(decltype(p_a)) == sizeof(int));
    STATIC_REQUIRE(std::same_as<decltype(p_a.query(q_a{})), const int&>);
    STATIC_REQUIRE(noexcept(p_a.query(q_a{})));
    auto can_query = []<class E, class Q>(std::type_identity<E>, std::type_identity<Q>) {
        return requires(const E& e, const Q& q) { e.query(q); };
    };
    STATIC_REQUIRE_FALSE(can_query(std::type_identity<decltype(p_a)>{}, std::type_identity<q_b>{}));
    STATIC_REQUIRE_FALSE(
        can_query(std::type_identity<decltype(p_a)>{}, std::type_identity<q_a_derived>{}));
    REQUIRE(p_a.query(q_a{}) == 10);

    // prop unwraps std::reference_wrapper to a reference.
    int backing = 5;
    const prop p_ref{q_a{}, std::ref(backing)};
    STATIC_REQUIRE(std::same_as<decltype(p_ref.query(q_a{})), int&>);
    p_ref.query(q_a{}) = 12;
    REQUIRE(backing == 12);

    // env<> answers no queries.
    const env<> empty{};
    STATIC_REQUIRE_FALSE(
        can_query(std::type_identity<decltype(empty)>{}, std::type_identity<q_a>{}));

    // env composes multiple props and resolves duplicate queries left-to-right.
    const env layered{prop{q_a{}, 1}, prop{q_b{}, 2}, prop{q_a{}, 99}, multi_env{}};
    STATIC_REQUIRE(noexcept(layered.query(q_a{})));
    REQUIRE(layered.query(q_a{}) == 1);
    REQUIRE(layered.query(q_b{}) == 2);
    REQUIRE(layered.query(q_multi{}, 20, 22) == 42);
    STATIC_REQUIRE_FALSE(
        can_query(std::type_identity<decltype(layered)>{}, std::type_identity<q_a_derived>{}));

    // env unwraps std::ref for immovable sub-environments and allows earlier prop overrides.
    noncopyable_sub_env base{77};
    const env ref_only{std::ref(base)};
    REQUIRE(ref_only.query(q_a{}) == 77);
    const env overridden{prop{q_a{}, 33}, std::ref(base)};
    REQUIRE(overridden.query(q_a{}) == 33);

    // Scheduler/allocator CPOs return by value from temporary prop without dangling references.
    STATIC_REQUIRE(std::same_as<decltype(get_scheduler(prop{get_scheduler, inline_scheduler{}})),
                                inline_scheduler>);
    STATIC_REQUIRE(
        std::same_as<decltype(get_start_scheduler(prop{get_start_scheduler, inline_scheduler{}})),
                     inline_scheduler>);
    STATIC_REQUIRE(std::same_as<decltype(get_completion_scheduler<set_value_t>(prop{
                                    get_completion_scheduler<set_value_t>, inline_scheduler{}})),
                                inline_scheduler>);
    STATIC_REQUIRE(std::same_as<decltype(get_allocator(prop{get_allocator, std::allocator<int>{}})),
                                std::allocator<int>>);
}

TEST_CASE("sender adaptor closures compose with operator| per C++26",
          "[adaptor][closure][property]") {
    const auto add_one = then(increment_callable{});
    const auto double_it = then([](int v) noexcept { return v * 2; });
    const auto sub_three = then([](int v) noexcept { return v - 3; });

    const auto composed = add_one | double_it;
    STATIC_REQUIRE(
        std::derived_from<std::remove_cvref_t<decltype(composed)>,
                          sender_adaptor_closure<std::remove_cvref_t<decltype(composed)>>>);

    // Direct call and repeated pipe usage on copyable composed closure.
    esp_execution_test::expect_value(composed(just(20)), 42);
    esp_execution_test::expect_value(just(10) | composed, 22);

    // Three-way closure composition.
    const auto three_way = add_one | double_it | sub_three;
    esp_execution_test::expect_value(just(20) | three_way, 39);

    // Move-only closure composition transfers ownership on rvalue pipe.
    auto move_pipeline = then(move_only_callable{std::make_unique<int>(2)}) | double_it;
    STATIC_REQUIRE_FALSE(std::copy_constructible<decltype(move_pipeline)>);
    STATIC_REQUIRE(can_pipe<one_sender, decltype(move_pipeline)>);
    STATIC_REQUIRE_FALSE(can_pipe<one_sender, decltype(move_pipeline)&>);
    esp_execution_test::expect_value(just(19) | std::move(move_pipeline), 42);

    // Non-closure cannot be piped with a closure.
    STATIC_REQUIRE_FALSE(can_pipe<copyable_then_closure, unmarked_adaptor>);
    STATIC_REQUIRE_FALSE(can_pipe<unmarked_adaptor, copyable_then_closure>);

    esp_execution_test::check_property("composed closure equals sequential piping", [](auto& p) {
        const int x = p.template arbitrary<int>();
        const int a = p.template arbitrary<int>();
        const int b = p.template arbitrary<int>();
        auto c1 = then([a](int v) noexcept { return v + a; });
        auto c2 = then([b](int v) noexcept { return v ^ b; });
        auto composed_c = c1 | c2;

        auto lhs = esp_execution_test::connect_capture<int>(just(x) | composed_c);
        auto rhs = esp_execution_test::connect_capture<int>(just(x) | c1 | c2);
        lhs.start();
        rhs.start();
        p.assert_that(lhs.value() == rhs.value());
    });
}

TEST_CASE("read_env queries receiver environments and passes through affine()",
          "[environment][read_env]") {
    using read_alpha = decltype(read_env(read_alpha_query{}));
    STATIC_REQUIRE(dependent_sender<read_alpha>);
    STATIC_REQUIRE_FALSE(sender_in<read_alpha>);
    STATIC_REQUIRE_FALSE(sender_in<read_alpha, empty_env>);
    STATIC_REQUIRE(sender_in<read_alpha, prop<read_alpha_query, int>>);
    STATIC_REQUIRE(std::same_as<completion_signatures_of_t<read_alpha, prop<read_alpha_query, int>>,
                                completion_signatures<set_value_t(int)>>);

    {
        int active = 0;
        esp_execution_test::test_run_loop loop{.id = 3};
        const auto affine_env = env{prop{read_alpha_query{}, 42},
                                    prop{get_start_scheduler, loop.get_scheduler(active)}};
        using rcvr_t = esp_execution_test::capture_receiver<int, void, decltype(affine_env)>;
        STATIC_REQUIRE(
            std::same_as<decltype(connect(read_env(read_alpha_query{}) | affine(),
                                          std::declval<rcvr_t>())),
                         decltype(connect(read_env(read_alpha_query{}), std::declval<rcvr_t>()))>);
        auto op = esp_execution_test::connect_capture<int>(read_env(read_alpha_query{}) | affine(),
                                                           affine_env);
        op.start();
        REQUIRE((op.valued() && op.value() == 42 && loop.schedule_count == 0));
    }

    esp_execution_test::expect_value_with_env(read_env(read_alpha_query{}),
                                              prop{read_alpha_query{}, 42}, 42);

    using read_throwing = decltype(read_env(read_throwing_query{}));
    STATIC_REQUIRE(
        std::same_as<completion_signatures_of_t<read_throwing, throwing_query_env>,
                     completion_signatures<set_value_t(int), set_error_t(std::exception_ptr)>>);
    esp_execution_test::expect_value_with_env(read_env(read_throwing_query{}),
                                              throwing_query_env{false}, 99);
    esp_execution_test::expect_exception_with_env<std::runtime_error>(
        read_env(read_throwing_query{}), throwing_query_env{true});
}

TEST_CASE("write_env overrides and filters receiver environments",
          "[environment][write_env][property]") {
    auto bound = read_env(read_alpha_query{}) | write_env(prop{read_alpha_query{}, 42});
    STATIC_REQUIRE_FALSE(dependent_sender<decltype(bound)>);
    STATIC_REQUIRE(sender_in<decltype(bound)>);
    STATIC_REQUIRE(std::same_as<completion_signatures_of_t<decltype(bound)>,
                                completion_signatures<set_value_t(int)>>);
    esp_execution_test::expect_value(bound, 42);

    const auto outer =
        env{prop{read_alpha_query{}, 1}, prop{read_beta_query{}, 2}, prop{read_local_query{}, 3}};
    esp_execution_test::expect_value_with_env(
        write_env(read_env(read_alpha_query{}), prop{read_alpha_query{}, 100}), outer, 100);
    esp_execution_test::expect_value_with_env(
        read_env(read_beta_query{}) | write_env(prop{read_alpha_query{}, 100}), outer, 2);
    auto local_read = read_env(read_local_query{}) | write_env(prop{read_alpha_query{}, 100});
    STATIC_REQUIRE_FALSE(sender_in<decltype(local_read), decltype(outer)>);

    esp_execution_test::expect_value_with_env(
        read_env(read_local_query{}) | write_env(prop{read_local_query{}, 55}), outer, 55);

    esp_execution_test::allocation_counts counts{};
    esp_execution_test::counting_allocator<std::byte> alloc{counts};
    auto read_alloc = read_env(get_allocator) | write_env(prop{get_allocator, alloc});
    esp_execution_test::expect_value(std::move(read_alloc), alloc);

    esp_execution_test::check_property(
        "write_env overrides outer value while preserving unrelated forwarding queries",
        [](auto& p) {
            const int outer_a = p.template arbitrary<int>();
            const int inner_a = p.template arbitrary<int>();
            const int outer_b = p.template arbitrary<int>();
            const auto outer_env =
                env{prop{read_alpha_query{}, outer_a}, prop{read_beta_query{}, outer_b}};

            auto overridden = esp_execution_test::connect_capture<int>(
                read_env(read_alpha_query{}) | write_env(prop{read_alpha_query{}, inner_a}),
                outer_env);
            auto forwarded = esp_execution_test::connect_capture<int>(
                read_env(read_beta_query{}) | write_env(prop{read_alpha_query{}, inner_a}),
                outer_env);
            overridden.start();
            forwarded.start();
            p.assert_that(overridden.value() == inner_a && forwarded.value() == outer_b);
        });
}
