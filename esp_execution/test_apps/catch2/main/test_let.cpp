// SPDX-License-Identifier: Apache-2.0
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution/let.hpp"
#include "esp_execution/then.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {

namespace execution = esp::execution;
using namespace esp_execution_test;

template <auto Adaptor, class Source, class Callable>
concept can_let = requires(Source&& source, Callable&& callable) {
    requires execution::sender_in<decltype(Adaptor(std::forward<Source>(source),
                                                   std::forward<Callable>(callable)))>;
};

struct dual_value_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int),
                                         execution::set_value_t(int, int),
                                         execution::set_error_t(int), execution::set_stopped_t()>;
    int* starts = nullptr;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        Receiver receiver;
        int* starts;
        void start() & noexcept {
            if (++*starts % 2 == 1) {
                execution::set_value(std::move(receiver), 1);
            } else {
                execution::set_value(std::move(receiver), 1, 2);
            }
        }
    };
    auto connect(execution::receiver auto&& receiver) const& noexcept {
        return operation<std::decay_t<decltype(receiver)>>{
            std::forward<decltype(receiver)>(receiver), starts};
    }
};

struct counting_value_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int), execution::set_error_t(int)>;
    int* starts;
    int limit;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        int* starts;
        int limit;
        Receiver receiver;
        void start() & noexcept {
            const int n = ++*starts;
            if (n <= limit) {
                execution::set_value(std::move(receiver), n);
            } else {
                execution::set_error(std::move(receiver), n);
            }
        }
    };
    auto connect(execution::receiver auto&& receiver) const& noexcept {
        return operation<std::decay_t<decltype(receiver)>>{
            starts, limit, std::forward<decltype(receiver)>(receiver)};
    }
};

struct lifetime_tracked_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures = execution::completion_signatures<execution::set_value_t()>;
    object_counts* counts;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        object_counts* counts;
        Receiver receiver;
        operation(object_counts* c, Receiver r) noexcept : counts(c), receiver(std::move(r)) {
            ++counts->constructed;
            ++counts->live;
        }
        operation(const operation&) = delete;
        operation(operation&&) = delete;
        ~operation() {
            ++counts->destroyed;
            --counts->live;
        }
        void start() & noexcept { execution::set_value(std::move(receiver)); }
    };
    auto connect(execution::receiver auto&& receiver) const& noexcept {
        return operation<std::decay_t<decltype(receiver)>>{
            counts, std::forward<decltype(receiver)>(receiver)};
    }
};

struct multi_error_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int), execution::set_error_t(int),
                                         execution::set_error_t(const char*)>;
    enum class outcome { value, int_error, text_error } mode;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        outcome mode;
        Receiver receiver;
        void start() & noexcept {
            if (mode == outcome::value) {
                execution::set_value(std::move(receiver), 42);
            } else if (mode == outcome::int_error) {
                execution::set_error(std::move(receiver), 7);
            } else {
                execution::set_error(std::move(receiver), "failed");
            }
        }
    };
    auto connect(execution::receiver auto receiver) const noexcept {
        return operation<decltype(receiver)>{mode, std::move(receiver)};
    }
};

struct copy_only_callable {
    copy_only_callable() = default;
    copy_only_callable(const copy_only_callable&) = default;
    copy_only_callable(copy_only_callable&&) = delete;
    auto operator()(int&) const noexcept { return execution::just(); }
};

struct throwing_copy {
    throwing_copy(const throwing_copy&) noexcept(false);
    throwing_copy(throwing_copy&&) noexcept = default;
};

struct env_identity_query : execution::forwarding_query_t {};
struct local_env_query {};

struct alternate_env {
    const alternate_env* query(env_identity_query) const noexcept { return this; }
    int query(local_env_query) const noexcept { return 1; }
};
struct unsupported_source_env {};
struct unsupported_child_env {};

struct environment_child {
    using sender_concept = execution::sender_tag;
    int value;
    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        if constexpr ((matches_required_env<Env, unsupported_child_env> || ...)) {
            throw execution::invalid_completion_signatures_error{};
        } else if constexpr ((matches_required_env<Env, alternate_env> || ...)) {
            return execution::completion_signatures<execution::set_value_t(int, int)>{};
        } else {
            return execution::completion_signatures<execution::set_value_t(int)>{};
        }
    }
    auto connect(execution::receiver auto receiver) const {
        if constexpr (matches_required_env<execution::env_of_t<decltype(receiver)>,
                                           alternate_env>) {
            return execution::connect(execution::just(value - 1, 1), std::move(receiver));
        } else {
            return execution::connect(execution::just(value), std::move(receiver));
        }
    }
};

struct environment_source {
    using sender_concept = execution::sender_tag;
    alternate_env* environment;
    const alternate_env& get_env() const noexcept { return *environment; }
    template <class Self, class... Env> static consteval auto get_completion_signatures() {
        if constexpr ((matches_required_env<Env, alternate_env> || ...)) {
            return execution::completion_signatures<execution::set_value_t(int, int)>{};
        } else if constexpr ((matches_required_env<Env, unsupported_source_env> || ...)) {
            return execution::completion_signatures<execution::set_value_t(const char*)>{};
        } else {
            return execution::completion_signatures<execution::set_value_t(int)>{};
        }
    }
    auto connect(execution::receiver auto receiver) const {
        using env = execution::env_of_t<decltype(receiver)>;
        if constexpr (matches_required_env<env, alternate_env>) {
            return execution::connect(execution::just(20, 22), std::move(receiver));
        } else if constexpr (matches_required_env<env, unsupported_source_env>) {
            const char* value = "unsupported";
            return execution::connect(execution::just(value), std::move(receiver));
        } else {
            return execution::connect(execution::just(42), std::move(receiver));
        }
    }
};

struct environment_callable {
    auto operator()(int& value) const noexcept { return environment_child{value}; }
    auto operator()(int& first, int& second) const noexcept {
        return environment_child{first + second};
    }
};

template <class Env> struct environment_receiver {
    using receiver_concept = execution::receiver_tag;
    int* value;
    Env get_env() const noexcept { return {}; }
    void set_value(int first, int second) && noexcept { *value = first + second; }
    void set_error(std::exception_ptr) && noexcept { std::abort(); }
};

void check_environment_only_composition(execution::sender auto work) {
    using sender = decltype(work);
    STATIC_REQUIRE_FALSE(execution::sender_in<sender>);
    STATIC_REQUIRE(execution::sender_in<sender, alternate_env>);
    STATIC_REQUIRE_FALSE(execution::sender_in<sender, unsupported_source_env>);
    STATIC_REQUIRE_FALSE(
        can_connect<sender, capture_receiver<int, std::exception_ptr, execution::empty_env>>);
    STATIC_REQUIRE_FALSE(can_connect<const sender&, environment_receiver<unsupported_source_env>>);

    int value = 0;
    SECTION("rvalue connection") {
        auto op = execution::connect(std::move(work), environment_receiver<alternate_env>{&value});
        execution::start(op);
    }
    SECTION("const lvalue connection") {
        auto op =
            execution::connect(std::as_const(work), environment_receiver<alternate_env>{&value});
        execution::start(op);
    }
    REQUIRE(value == 42);
}

enum class input_kind { value, const_reference };

struct same_decay_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures =
        execution::completion_signatures<execution::set_value_t(int),
                                         execution::set_value_t(const int&)>;
    const int* input;
    input_kind kind;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        const int* input;
        input_kind kind;
        Receiver receiver;
        void start() & noexcept {
            if (kind == input_kind::value) {
                execution::set_value(std::move(receiver), int{*input});
            } else {
                execution::set_value(std::move(receiver), *input);
            }
        }
    };
    auto connect(execution::receiver auto receiver) const {
        return operation<decltype(receiver)>{input, kind, std::move(receiver)};
    }
};

struct tracked_value {
    int value;
    int* destructions;
    ~tracked_value() { ++*destructions; }
};

template <class Observer> struct destruction_observed_sender {
    using sender_concept = execution::sender_tag;
    using completion_signatures = deferred_sender::completion_signatures;
    deferred_completion* pending;
    Observer observe_destruction;

    template <class Receiver> struct operation {
        using operation_state_concept = execution::operation_state_tag;
        Observer observe_destruction;
        decltype(execution::connect(std::declval<deferred_sender>(),
                                    std::declval<Receiver>())) child;
        ~operation() { observe_destruction(); }
        void start() & noexcept { execution::start(child); }
    };
    auto connect(execution::receiver auto receiver) const {
        return operation<decltype(receiver)>{
            observe_destruction,
            execution::connect(deferred_sender{.pending = pending}, std::move(receiver))};
    }
};

struct fwd_env_inspect_child {
    using sender_concept = execution::sender_tag;
    using completion_signatures = execution::completion_signatures<execution::set_value_t(int)>;
    const alternate_env* expected;

    auto connect(execution::receiver auto&& receiver) const noexcept {
        using env_t = execution::env_of_t<decltype(receiver)>;
        STATIC_REQUIRE(has_query<env_t, env_identity_query>);
        STATIC_REQUIRE_FALSE(has_query<env_t, local_env_query>);
        const bool matched = execution::get_env(receiver).query(env_identity_query{}) == expected;
        return execution::connect(execution::just(matched ? 42 : 0),
                                  std::forward<decltype(receiver)>(receiver));
    }
};

} // namespace

TEST_CASE("let_value, let_error, and let_stopped bind their channel and forward others",
          "[let_value][let_error][let_stopped]") {
    SECTION("let_value retains values and forwards errors/stopped") {
        int observed = 0, skipped = 0;
        expect_value(execution::just(40) | execution::let_value([&observed](int& v) noexcept {
                         observed = v;
                         return execution::just(v + 2);
                     }),
                     42);
        REQUIRE(observed == 40);
        expect_error(error_sender<int>{1} | execution::let_value([&skipped]() noexcept {
                         ++skipped;
                         return execution::just();
                     }),
                     1);
        expect_error(execution::just() |
                         execution::let_value([]() noexcept { return execution::just_error(23); }),
                     23);
        expect_stopped(execution::just() |
                       execution::let_value([]() noexcept { return execution::just_stopped(); }));
        REQUIRE(skipped == 0);
    }

    SECTION("let_error recovers from error and passes through value/stopped") {
        int observed = 0, calls = 0;
        auto work = execution::just_error(7) | execution::let_error([&observed](int& c) noexcept {
                        observed = c;
                        return execution::just(c + 35);
                    });
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                    execution::completion_signatures<execution::set_value_t(int)>>);
        expect_value(std::move(work), 42);
        REQUIRE(observed == 7);

        const auto pass_kind = GENERATE(completion_kind::value, completion_kind::stopped);
        deferred_completion pending;
        auto op = connect_capture<void, int>(deferred_sender{.pending = &pending} |
                                             execution::let_error([&calls](int&) noexcept {
                                                 ++calls;
                                                 return execution::just();
                                             }));
        op.start();
        pending.deliver(pass_kind);
        REQUIRE(calls == 0);
        REQUIRE(op.valued() == (pass_kind == completion_kind::value));
        REQUIRE(op.stopped() == (pass_kind == completion_kind::stopped));
    }

    SECTION("let_stopped recovers from stopped and passes through value/error") {
        int calls = 0;
        auto work = execution::just_stopped() | execution::let_stopped([&calls]() noexcept {
                        ++calls;
                        return execution::just(42);
                    });
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                    execution::completion_signatures<execution::set_value_t(int)>>);
        expect_value(std::move(work), 42);
        REQUIRE(calls == 1);

        int skipped = 0;
        const auto pass_kind = GENERATE(completion_kind::value, completion_kind::error);
        deferred_completion pending;
        auto op = connect_capture<void, int>(deferred_sender{.pending = &pending} |
                                             execution::let_stopped([&skipped]() noexcept {
                                                 ++skipped;
                                                 return execution::just();
                                             }));
        op.start();
        pending.deliver(pass_kind);
        REQUIRE(skipped == 0);
        REQUIRE(op.valued() == (pass_kind == completion_kind::value));
        REQUIRE(op.errored() == (pass_kind == completion_kind::error));
    }

    SECTION("noninvocable callables are bypassed when the bound channel is absent") {
        auto lv_err = execution::just_error(17) | execution::let_value(noninvocable_callable{});
        auto lv_stop = execution::just_stopped() | execution::let_value(noninvocable_callable{});
        auto le_val = execution::just(42) | execution::let_error(noninvocable_callable{});
        auto le_stop = execution::just_stopped() | execution::let_error(noninvocable_callable{});
        auto ls_val = execution::just(42) | execution::let_stopped(noninvocable_callable{});
        auto ls_err = execution::just_error(9) | execution::let_stopped(noninvocable_callable{});
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(lv_err)>,
                                    execution::completion_signatures<execution::set_error_t(int)>>);
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(le_val)>,
                                    execution::completion_signatures<execution::set_value_t(int)>>);
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(ls_err)>,
                                    execution::completion_signatures<execution::set_error_t(int)>>);
        expect_error(std::move(lv_err), 17);
        expect_stopped(std::move(lv_stop));
        expect_value(std::move(le_val), 42);
        expect_stopped(std::move(le_stop));
        expect_value(std::move(ls_val), 42);
        expect_error(std::move(ls_err), 9);
    }
}

TEST_CASE("let adaptors dispatch across multiple value/error shapes and share same-decay branches",
          "[let_value][let_error][signatures][ownership]") {
    SECTION("let_value selects different child senders per value shape") {
        struct shape_fn {
            int* calls;
            auto operator()(int& v) const noexcept {
                ++*calls;
                return execution::just(v + 41);
            }
            auto operator()(int& a, int& b) const noexcept {
                ++*calls;
                return execution::just_error(a + b + 39);
            }
        };
        const auto iteration = GENERATE(1, 2);
        int starts = iteration - 1, calls = 0;
        auto work = dual_value_sender{.starts = &starts} | execution::let_value(shape_fn{&calls});
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                    execution::completion_signatures<execution::set_value_t(int),
                                                                     execution::set_error_t(int),
                                                                     execution::set_stopped_t()>>);
        auto op = connect_capture<int, int>(std::move(work));
        op.start();
        REQUIRE(calls == 1);
        REQUIRE(op.valued() == (iteration == 1));
        REQUIRE(op.errored() == (iteration == 2));
        REQUIRE((iteration == 1 ? op.value() : op.error()) == 42);
    }

    SECTION("let_error selects distinct branches across multiple error types") {
        struct error_fn {
            int* calls;
            auto operator()(int& c) const noexcept {
                ++*calls;
                return execution::just(c + 35);
            }
            auto operator()(const char*& s) const noexcept {
                ++*calls;
                return execution::just(static_cast<int>(s[0]));
            }
        };
        const auto mode =
            GENERATE(multi_error_sender::outcome::value, multi_error_sender::outcome::int_error,
                     multi_error_sender::outcome::text_error);
        int calls = 0;
        auto work = multi_error_sender{mode} | execution::let_error(error_fn{&calls});
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                    execution::completion_signatures<execution::set_value_t(int)>>);
        expect_value(std::move(work),
                     mode == multi_error_sender::outcome::text_error ? static_cast<int>('f') : 42);
        REQUIRE(calls == (mode == multi_error_sender::outcome::value ? 0 : 1));
    }

    SECTION("let_value shares same-decay branches and retains independent reference input") {
        const auto kind = GENERATE(input_kind::value, input_kind::const_reference);
        int original = 40;
        int* retained_address = nullptr;
        deferred_completion pending;
        auto work =
            same_decay_sender{&original, kind} | execution::let_value([&](int& retained) noexcept {
                retained_address = &retained;
                retained += 2;
                return deferred_sender{.pending = &pending} |
                       execution::then([&retained]() noexcept { return retained; });
            });
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(work)>,
                                    execution::completion_signatures<execution::set_value_t(int),
                                                                     execution::set_error_t(int),
                                                                     execution::set_stopped_t()>>);
        auto op = connect_capture<int, int>(std::move(work));
        op.start();
        REQUIRE((pending.starts == 1 && retained_address != &original && original == 40));
        REQUIRE_FALSE(op.done());
        original = 99;
        pending.deliver(completion_kind::value);
        REQUIRE((op.valued() && op.value() == 42 && original == 99));
    }
}

TEST_CASE("let adaptors validate callables and receiver compatibility cleanly",
          "[let_value][let_error][let_stopped][constraints]") {
    using val_src = decltype(execution::just(42));
    using err_src = decltype(execution::just_error(42));
    using stop_src = decltype(execution::just_stopped());
    auto valid_int = [](int&) noexcept { return execution::just(); };
    auto valid_void = []() noexcept { return execution::just(); };
    auto throwing = [](int&) { return execution::just(); };
    auto not_sender_int = [](int&) noexcept { return 42; };
    auto not_sender_void = []() noexcept { return 42; };
    auto rvalue_arg = [](int&&) noexcept { return execution::just(); };
    auto bad_sigs = [](int&) noexcept { return signature_sender<int>{}; };
    auto accepts_any = [](auto&...) noexcept { return execution::just(); };

    STATIC_REQUIRE(can_let<execution::let_value, val_src, decltype(valid_int)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_value, int, decltype(valid_int)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_value, val_src, noninvocable_callable>);
    STATIC_REQUIRE(can_let<execution::let_value, val_src, decltype(throwing)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_value, val_src, decltype(not_sender_int)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_value, val_src, decltype(rvalue_arg)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_value, val_src, decltype(bad_sigs)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_value, val_src, copy_only_callable>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_value, dual_value_sender, decltype(valid_int)>);
    STATIC_REQUIRE(
        can_let<execution::let_value, signature_sender<execution::set_value_t(throwing_copy&)>,
                decltype(accepts_any)>);

    STATIC_REQUIRE(can_let<execution::let_error, err_src, decltype(valid_int)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_error, err_src, noninvocable_callable>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_error, err_src, decltype(not_sender_int)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_error, err_src, decltype(rvalue_arg)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_error, err_src, copy_only_callable>);

    STATIC_REQUIRE(can_let<execution::let_stopped, stop_src, decltype(valid_void)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_stopped, stop_src, noninvocable_callable>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_stopped, stop_src, decltype(valid_int)>);
    STATIC_REQUIRE_FALSE(can_let<execution::let_stopped, stop_src, decltype(not_sender_void)>);

    auto identity = [](int& v) noexcept { return execution::just(v); };
    using work = decltype(execution::let_value(std::declval<val_src>(), identity));
    using full_receiver = capture_receiver<int, std::exception_ptr, execution::empty_env>;
    using err_only = strict_error_receiver<execution::empty_env, int>;
    STATIC_REQUIRE(can_connect<work, full_receiver>);
    STATIC_REQUIRE(can_connect<const work&, full_receiver>);
    STATIC_REQUIRE_FALSE(can_connect<work, err_only>);
    STATIC_REQUIRE_FALSE(can_connect<const work&, err_only>);
}

TEST_CASE("let adaptors propagate dependent_sender, receiver environments, and FWD-ENV filtering",
          "[let_value][let_error][let_stopped][environment]") {
    SECTION("let_value dependent predecessor") {
        auto source = execution::just(20, 22);
        auto work = execution::let_value(
            environment_only_sender<decltype(source), alternate_env>{std::move(source)},
            environment_callable{});
        STATIC_REQUIRE(execution::dependent_sender<decltype(work)>);
        check_environment_only_composition(std::move(work));
    }
    SECTION("let_value dependent child") {
        auto work = execution::let_value(execution::just(42), [](int& value) noexcept {
            auto child = execution::just(value - 1, 1);
            return environment_only_sender<decltype(child), alternate_env>{std::move(child)};
        });
        STATIC_REQUIRE(execution::dependent_sender<decltype(work)>);
        check_environment_only_composition(std::move(work));
    }
    SECTION("let_value callable accepts only receiver-env value shape") {
        alternate_env environment;
        check_environment_only_composition(
            execution::let_value(environment_source{&environment},
                                 [](int& a, int& b) noexcept { return environment_child{a + b}; }));
    }
    SECTION("let_error dependent recovery child") {
        auto work =
            execution::just_error(42) | execution::let_error([](int& code) noexcept {
                auto child = execution::just(code - 1, 1);
                return environment_only_sender<decltype(child), alternate_env>{std::move(child)};
            });
        STATIC_REQUIRE(execution::dependent_sender<decltype(work)>);
        check_environment_only_composition(std::move(work));
    }
    SECTION("let_stopped dependent recovery child") {
        auto work =
            execution::just_stopped() | execution::let_stopped([]() noexcept {
                auto child = execution::just(41, 1);
                return environment_only_sender<decltype(child), alternate_env>{std::move(child)};
            });
        STATIC_REQUIRE(execution::dependent_sender<decltype(work)>);
        check_environment_only_composition(std::move(work));
    }
    SECTION(
        "validates every branch against receiver environment and filters non-forwarding attrs") {
        alternate_env environment;
        auto work = execution::let_value(environment_source{&environment}, environment_callable{});
        using sender = decltype(work);
        REQUIRE(execution::get_env(work).query(env_identity_query{}) ==
                std::addressof(environment));
        STATIC_REQUIRE_FALSE(has_query<execution::env_of_t<sender>, local_env_query>);
        STATIC_REQUIRE(
            std::same_as<
                execution::completion_signatures_of_t<sender>,
                execution::completion_signatures<execution::set_value_t(int),
                                                 execution::set_error_t(std::exception_ptr)>>);
        STATIC_REQUIRE(
            std::same_as<
                execution::completion_signatures_of_t<sender, alternate_env>,
                execution::completion_signatures<execution::set_value_t(int, int),
                                                 execution::set_error_t(std::exception_ptr)>>);
        STATIC_REQUIRE_FALSE(execution::sender_in<sender, unsupported_source_env>);
        STATIC_REQUIRE_FALSE(execution::sender_in<sender, unsupported_child_env>);
        STATIC_REQUIRE_FALSE(can_connect<sender, environment_receiver<unsupported_source_env>>);
        STATIC_REQUIRE_FALSE(can_connect<sender, environment_receiver<unsupported_child_env>>);
        int value = 0;
        auto op = execution::connect(work, environment_receiver<alternate_env>{&value});
        execution::start(op);
        REQUIRE(value == 42);
    }
    SECTION("filters non-forwarding queries from the receiver environment passed to child") {
        alternate_env env{};
        struct ref_env_receiver {
            using receiver_concept = execution::receiver_tag;
            const alternate_env* env;
            int* out;
            auto get_env() const noexcept -> const alternate_env& { return *env; }
            void set_value(int v) && noexcept { *out = v; }
        };
        int out = 0;
        auto op = execution::connect(execution::just() | execution::let_value([&env]() noexcept {
                                         return fwd_env_inspect_child{&env};
                                     }),
                                     ref_env_receiver{&env, &out});
        execution::start(op);
        REQUIRE(out == 42);
    }
}

TEST_CASE("let adaptors retain move-only inputs and destroy children before upstream/parents",
          "[let_value][let_error][let_stopped][ownership][lifecycle]") {
    SECTION("retains move-only input until deferred child is destroyed (let_value & let_error)") {
        const bool complete_child = GENERATE(true, false);
        int destructions = 0, value_at_destruction = 0;
        deferred_completion pending;
        auto run_check = [&](auto work) {
            {
                auto op = connect_capture<void, int>(std::move(work));
                op.start();
                REQUIRE((pending.starts == 1 && destructions == 0 && !op.done()));
                if (complete_child) {
                    pending.deliver(completion_kind::value);
                    REQUIRE(op.valued());
                } else {
                    REQUIRE(pending.operation != nullptr);
                }
                REQUIRE((destructions == 0 && value_at_destruction == 0));
            }
            REQUIRE((value_at_destruction == 42 && destructions == 1));
        };
        auto make_child = [&](std::unique_ptr<tracked_value>& retained) noexcept {
            return destruction_observed_sender{&pending,
                                               [&retained, &value_at_destruction]() noexcept {
                                                   value_at_destruction = retained->value;
                                               }};
        };
        SECTION("let_value") {
            std::unique_ptr<tracked_value> in{new tracked_value{42, &destructions}};
            run_check(execution::just(std::move(in)) | execution::let_value(make_child));
        }
        SECTION("let_error") {
            std::unique_ptr<tracked_value> in{new tracked_value{42, &destructions}};
            run_check(execution::just_error(std::move(in)) | execution::let_error(make_child));
        }
    }

    SECTION("destroys child before upstream operation (scoped and self-destroying)") {
        object_counts upstream_counts{};
        int upstream_live_at_child_destruction = -1;
        deferred_completion pending;
        auto work =
            lifetime_tracked_sender{&upstream_counts} | execution::let_value([&]() noexcept {
                return destruction_observed_sender{&pending, [&]() noexcept {
                                                       upstream_live_at_child_destruction =
                                                           upstream_counts.live;
                                                   }};
            });
        SECTION("scoped") {
            auto op = connect_capture<void, int>(work);
            op.start();
            pending.deliver(completion_kind::value);
            REQUIRE((op.valued() && upstream_counts.live == 1 &&
                     upstream_live_at_child_destruction == -1));
        }
        SECTION("receiver self-destruction") {
            const auto observed = run_deferred_and_destroy(std::move(work), [&](auto& op) {
                execution::start(op);
                REQUIRE(upstream_counts.live == 1);
                pending.deliver(completion_kind::value);
            });
            REQUIRE(observed == completion_kind::value);
        }
        REQUIRE((upstream_live_at_child_destruction == 1 && upstream_counts.balanced() &&
                 upstream_counts.constructed == 1));
    }

    SECTION("receiver may destroy operation during synchronous or deferred completion") {
        expect_value_and_destroy(execution::just(40) | execution::let_value([](int& v) noexcept {
                                     return execution::just(v + 2);
                                 }),
                                 42);

        const auto child_kind =
            GENERATE(completion_kind::value, completion_kind::error, completion_kind::stopped);
        auto check_deferred = [&](auto&& work, completion_kind trigger, bool expect_child) {
            deferred_completion input, child;
            const auto observed = run_deferred_and_destroy(work(&input, &child), [&](auto& op) {
                execution::start(op);
                input.deliver(trigger);
                if (expect_child) {
                    REQUIRE(child.starts == 1);
                    child.deliver(child_kind);
                }
            });
            REQUIRE(child.starts == (expect_child ? 1 : 0));
            REQUIRE(observed == (expect_child ? child_kind : trigger));
        };
        check_deferred(
            [](deferred_completion* in, deferred_completion* ch) {
                return deferred_sender{in} |
                       execution::let_value([ch]() noexcept { return deferred_sender{ch}; });
            },
            completion_kind::value, true);
        check_deferred(
            [](deferred_completion* in, deferred_completion* ch) {
                return deferred_sender{in} |
                       execution::let_error([ch](int&) noexcept { return deferred_sender{ch}; });
            },
            completion_kind::error, true);
        check_deferred(
            [](deferred_completion* in, deferred_completion* ch) {
                return deferred_sender{in} |
                       execution::let_stopped([ch]() noexcept { return deferred_sender{ch}; });
            },
            completion_kind::stopped, true);
        if (child_kind != completion_kind::value) {
            check_deferred(
                [](deferred_completion* in, deferred_completion* ch) {
                    return deferred_sender{in} |
                           execution::let_value([ch]() noexcept { return deferred_sender{ch}; });
                },
                child_kind, false);
        }
    }

    SECTION("move-only callable and reusable repeat pipelines") {
        struct rvalue_callable {
            std::unique_ptr<int> offset;
            auto operator()(int& value) && noexcept {
                *offset += value;
                return rvalue_only_value_sender<int>{*offset};
            }
        };
        auto work =
            execution::just(40) | execution::let_value(rvalue_callable{std::make_unique<int>(2)});
        using full_receiver = capture_receiver<int, std::exception_ptr, execution::empty_env>;
        STATIC_REQUIRE_FALSE(std::copy_constructible<decltype(work)>);
        STATIC_REQUIRE(can_connect<decltype(work), full_receiver>);
        STATIC_REQUIRE_FALSE(can_connect<const decltype(work)&, full_receiver>);
        expect_value(std::move(work), 42);

        int starts = 0, calls = 0;
        auto loop = counting_value_sender{&starts, 3} |
                    execution::let_value([&calls](int& v) noexcept {
                        ++calls;
                        return execution::just(v);
                    }) |
                    execution::ext::repeat();
        expect_error(loop, 4);
        REQUIRE((starts == 4 && calls == 3));
    }
}

TEST_CASE("nonthrowing let adaptors omit std::exception_ptr and stay noexcept",
          "[let][nonthrowing]") {
    using Catch::Generators::table;
    static constexpr auto run = [](execution::sender auto source) noexcept {
        using value_receiver = strict_value_receiver<execution::empty_env, int>;
        STATIC_REQUIRE(std::same_as<execution::completion_signatures_of_t<decltype(source)>,
                                    execution::completion_signatures<execution::set_value_t(int)>>);
        STATIC_REQUIRE(noexcept(execution::connect(std::move(source), value_receiver{})));
        std::tuple<int> out{0};
        int completions = 0;
        auto op = execution::connect(std::move(source), value_receiver{{}, &out, &completions});
        execution::start(op);
        return std::get<0>(out);
    };
    const auto [name, run_case] = GENERATE(table<const char*, int (*)() noexcept>({
        {"then and let_value",
         []() noexcept {
             return run(
                 execution::just(40) | execution::then([](int n) noexcept { return n + 1; }) |
                 execution::let_value([](int& n) noexcept { return execution::just(n + 1); }));
         }},
        {"let_error",
         []() noexcept {
             return run(execution::just_error(7) | execution::let_error([](int& n) noexcept {
                            return execution::just(n + 35);
                        }));
         }},
        {"let_stopped",
         []() noexcept {
             return run(execution::just_stopped() |
                        execution::let_stopped([]() noexcept { return execution::just(42); }));
         }},
        {"let_value error recovery",
         []() noexcept {
             return run(execution::just() |
                        execution::let_value([]() noexcept { return execution::just_error(7); }) |
                        execution::upon_error([](int n) noexcept { return n + 35; }));
         }},
    }));
    CAPTURE(name);
    CHECK(run_case() == 42);
}

TEST_CASE("let_value satisfies monad identity and associativity laws", "[let_value][property]") {
    check_property("let_value monad left identity, right identity, and associativity", [](auto& p) {
        const int x = p.template arbitrary<int>();
        const int a = p.template arbitrary<int>();
        const int b = p.template arbitrary<int>();
        auto f = [a](int& v) noexcept { return execution::just(v + a); };
        auto g = [b](int& v) noexcept { return execution::just(v ^ b); };

        auto eval = [](execution::sender auto s) {
            auto op = connect_capture<int>(std::move(s));
            op.start();
            return op.value();
        };
        int x_copy = x;
        p.assert_that(eval(execution::just(x) | execution::let_value(f)) == eval(f(x_copy)));
        p.assert_that(eval(execution::just(x) | execution::let_value([](int& v) noexcept {
                               return execution::just(v);
                           })) == eval(execution::just(x)));
        p.assert_that(
            eval(execution::just(x) | execution::let_value(f) | execution::let_value(g)) ==
            eval(execution::just(x) | execution::let_value([&](int& v) noexcept {
                     return f(v) | execution::let_value(g);
                 })));
    });
}
