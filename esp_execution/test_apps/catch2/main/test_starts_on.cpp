// SPDX-License-Identifier: Apache-2.0
#include <system_error>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "esp_execution/just.hpp"
#include "esp_execution/let.hpp"
#include "esp_execution/starts_on.hpp"
#include "esp_execution/then.hpp"
#include "esp_execution_test/archetypes.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {
namespace ex = esp::execution;
using namespace esp_execution_test;

struct test_scheduler {
    using scheduler_concept = ex::scheduler_tag;
    int* calls;
    bool* executing;
    completion_kind completion = completion_kind::value;

    struct source {
        using sender_concept = ex::sender_tag;
        using completion_signatures =
            ex::completion_signatures<ex::set_value_t(), ex::set_error_t(std::error_code),
                                      ex::set_stopped_t()>;
        int* calls;
        bool* executing;
        completion_kind completion;

        template <class Receiver> struct operation {
            using operation_state_concept = ex::operation_state_tag;
            Receiver receiver;
            int* calls;
            bool* executing;
            completion_kind completion;
            void start() & noexcept {
                ++*calls;
                if (completion == completion_kind::error) {
                    ex::set_error(std::move(receiver),
                                  std::make_error_code(std::errc::resource_unavailable_try_again));
                    return;
                }
                if (completion == completion_kind::stopped) {
                    ex::set_stopped(std::move(receiver));
                    return;
                }
                auto* agent = executing;
                *agent = true;
                ex::set_value(std::move(receiver));
                *agent = false;
            }
        };
        auto get_env() const noexcept {
            return ex::prop{ex::get_completion_scheduler<ex::set_value_t>,
                            test_scheduler{calls, executing, completion}};
        }
        auto connect(ex::receiver auto receiver) const noexcept {
            return operation<decltype(receiver)>{std::move(receiver), calls, executing, completion};
        }
    };
    auto schedule() const noexcept { return source{calls, executing, completion}; }
    bool operator==(const test_scheduler&) const = default;
};

struct context_key : ex::forwarding_query_t {};
struct local_key {};
struct receiver_environment {
    int query(context_key) const noexcept { return 42; }
    int query(local_key) const noexcept { return 99; }
};
struct child_state {
    int connections = 0, starts = 0;
    bool fail_connect = false;
    test_scheduler scheduler;
};
struct child_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t(int)>;
    child_state* state;
    auto get_env() const noexcept { return ex::empty_env{}; }
    auto connect(ex::receiver auto receiver) const {
        ++state->connections;
        CHECK(*state->scheduler.executing);
        auto env = ex::get_env(receiver);
        STATIC_REQUIRE(std::same_as<decltype(ex::get_start_scheduler(env)), test_scheduler>);
        CHECK(ex::get_scheduler(env) == state->scheduler);
        CHECK(ex::get_start_scheduler(env) == state->scheduler);
        CHECK(env.query(context_key{}) == 42);
        STATIC_REQUIRE_FALSE(has_query<decltype(env), local_key>);
        if (state->fail_connect) {
            throw 43;
        }
        return ex::connect(ex::just() | ex::then([state = state]() noexcept {
                               CHECK(*state->scheduler.executing);
                               ++state->starts;
                               return 7;
                           }),
                           std::move(receiver));
    }
};

struct attributed_child_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures =
        ex::completion_signatures<ex::set_value_t(int), ex::set_error_t(std::error_code),
                                  ex::set_stopped_t()>;
    child_state* state;
    struct environment {
        test_scheduler scheduler;
        template <class Tag> auto query(ex::get_completion_scheduler_t<Tag>) const noexcept {
            return scheduler;
        }
        int query(context_key) const noexcept { return 42; }
        int query(local_key) const noexcept { return 99; }
    };
    auto get_env() const noexcept { return environment{state->scheduler}; }
    auto connect(ex::receiver auto receiver) const {
        ++state->connections;
        return ex::connect(ex::schedule(state->scheduler) | ex::then([state = state]() noexcept {
                               ++state->starts;
                               return 7;
                           }),
                           std::move(receiver));
    }
};

struct result {
    int values = 0, errors = 0, exceptions = 0, stopped = 0;
    int value = 0, exception_value = 0;
    std::error_code error;
};
struct receiver {
    using receiver_concept = ex::receiver_tag;
    result* output;
    auto get_env() const noexcept { return receiver_environment{}; }
    void set_value(int value) && noexcept {
        ++output->values;
        output->value = value;
    }
    void set_error(std::error_code error) && noexcept {
        ++output->errors;
        output->error = error;
    }
    void set_error(std::exception_ptr error) && noexcept {
        ++output->exceptions;
        try {
            std::rethrow_exception(error);
        } catch (int value) {
            output->exception_value = value;
        } catch (...) {
            FAIL_CHECK("Unexpected exception in starts_on test");
        }
    }
    void set_stopped() && noexcept { ++output->stopped; }
};

struct reference_environment {
    reference_environment() = default;
    reference_environment(const reference_environment&) = delete;
    int query(context_key) const noexcept { return 42; }
};

enum class selected_overload { none, lvalue, rvalue };
struct qualified_scheduler {
    using scheduler_concept = ex::scheduler_tag;
    selected_overload* selected;
    template <selected_overload Selection> struct source {
        using sender_concept = ex::sender_tag;
        using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
        selected_overload* selected;
        auto get_env() const noexcept {
            return ex::prop{ex::get_completion_scheduler<ex::set_value_t>,
                            qualified_scheduler{selected}};
        }
        template <class Receiver> struct operation {
            using operation_state_concept = ex::operation_state_tag;
            selected_overload* selected;
            Receiver receiver;
            void start() & noexcept {
                *selected = Selection;
                ex::set_value(std::move(receiver));
            }
        };
        auto connect(ex::receiver auto receiver) const noexcept {
            return operation<decltype(receiver)>{selected, std::move(receiver)};
        }
    };
    auto schedule() const& noexcept { return source<selected_overload::lvalue>{selected}; }
    auto schedule() && noexcept { return source<selected_overload::rvalue>{selected}; }
    bool operator==(const qualified_scheduler&) const = default;
};

struct receiver_dependent_sender {
    using sender_concept = ex::sender_tag;
    using completion_signatures = ex::completion_signatures<ex::set_value_t(int)>;
    auto get_env() const noexcept { return ex::empty_env{}; }
    auto connect(ex::receiver auto receiver) const noexcept(sizeof(decltype(receiver)) == 1) {
        if constexpr (sizeof(decltype(receiver)) != 1) {
            throw 47;
        }
        return ex::connect(ex::just(7), std::move(receiver));
    }
};

TEST_CASE("starts_on schedules before connecting child and propagates outcomes/exceptions",
          "[starts_on][exceptions]") {
    int scheduled = 0;
    bool executing = false;
    test_scheduler scheduler{&scheduled, &executing};
    child_state state{.scheduler = scheduler};
    result output;

    SECTION("scheduler outcomes (value, error, stopped)") {
        const auto kind =
            GENERATE(completion_kind::value, completion_kind::error, completion_kind::stopped);
        scheduler.completion = kind;
        auto op = ex::connect(ex::starts_on(scheduler, child_sender{&state}), receiver{&output});
        CHECK((scheduled == 0 && state.connections == 0 && state.starts == 0));
        ex::start(op);
        CHECK((scheduled == 1 && !executing && output.exceptions == 0));
        if (kind == completion_kind::value) {
            CHECK((state.connections == 1 && state.starts == 1 && output.values == 1 &&
                   output.value == 7));
        } else {
            CHECK((state.connections == 0 && state.starts == 0 && output.values == 0));
            CHECK(output.errors == (kind == completion_kind::error ? 1 : 0));
            CHECK(output.stopped == (kind == completion_kind::stopped ? 1 : 0));
            if (kind == completion_kind::error) {
                CHECK(output.error == std::errc::resource_unavailable_try_again);
            }
        }
    }

    SECTION("delayed child connection exception") {
        state.fail_connect = true;
        auto op = ex::connect(ex::starts_on(scheduler, child_sender{&state}), receiver{&output});
        CHECK(state.connections == 0);
        ex::start(op);
        CHECK((scheduled == 1 && state.connections == 1 && state.starts == 0 && !executing));
        CHECK((output.exceptions == 1 && output.exception_value == 43 && output.values == 0 &&
               output.errors == 0 && output.stopped == 0));
    }

    SECTION("forwards child value, error, and stopped completions") {
        const auto error = std::make_error_code(std::errc::io_error);
        auto v_op = ex::connect(ex::starts_on(scheduler, ex::just(7)), receiver{&output});
        ex::start(v_op);
        CHECK((output.values == 1 && output.value == 7 && scheduled == 1 && !executing));

        auto e_op = ex::connect(ex::starts_on(scheduler, ex::just_error(error)), receiver{&output});
        ex::start(e_op);
        CHECK((output.errors == 1 && output.error == error && scheduled == 2 && !executing));

        auto s_op = ex::connect(ex::starts_on(scheduler, ex::just_stopped()), receiver{&output});
        ex::start(s_op);
        CHECK((output.stopped == 1 && scheduled == 3 && !executing));
    }

    SECTION("schedules owned scheduler as rvalue and catches receiver-dependent connect throws") {
        selected_overload selected = selected_overload::none;
        qualified_scheduler qsched{&selected};

        auto ok_sndr = ex::starts_on(qsched, ex::just(7));
        STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<decltype(ok_sndr)>,
                                    ex::completion_signatures<ex::set_value_t(int)>>);
        STATIC_REQUIRE(noexcept(ex::connect(std::move(ok_sndr), receiver{})));
        auto ok_op = ex::connect(std::move(ok_sndr), receiver{&output});
        CHECK(selected == selected_overload::none);
        ex::start(ok_op);
        CHECK((selected == selected_overload::rvalue && output.values == 1 && output.value == 7));

        selected = selected_overload::none;
        auto err_sndr = ex::starts_on(qsched, receiver_dependent_sender{});
        STATIC_REQUIRE(
            std::same_as<ex::completion_signatures_of_t<decltype(err_sndr)>,
                         ex::completion_signatures<ex::set_value_t(int),
                                                   ex::set_error_t(std::exception_ptr)>>);
        auto err_op = ex::connect(std::move(err_sndr), receiver{&output});
        ex::start(err_op);
        CHECK((selected == selected_overload::rvalue && output.exceptions == 1 &&
               output.exception_value == 47));
    }
}

TEST_CASE("starts_on hides child completion schedulers and preserves reference environments",
          "[starts_on][environment]") {
    int scheduled = 0, child_scheduled = 0;
    bool executing = false, child_executing = false;
    test_scheduler scheduler{&scheduled, &executing};
    result output;

    SECTION("hides child completion schedulers and forwards only forwarding attributes") {
        using child_env = ex::env_of_t<attributed_child_sender>;
        STATIC_REQUIRE(ex::detail::completion_scheduler_provider<child_env, ex::set_value_t>);
        STATIC_REQUIRE(ex::detail::completion_scheduler_provider<child_env, ex::set_error_t>);
        STATIC_REQUIRE(ex::detail::completion_scheduler_provider<child_env, ex::set_stopped_t>);

        child_state state{.scheduler = {&child_scheduled, &child_executing}};
        const auto failure = GENERATE(completion_kind::error, completion_kind::stopped);
        scheduler.completion = failure;
        auto sender = ex::starts_on(scheduler, attributed_child_sender{&state});
        using env = ex::env_of_t<decltype(sender)>;
        STATIC_REQUIRE_FALSE(ex::detail::completion_scheduler_provider<env, ex::set_value_t>);
        STATIC_REQUIRE_FALSE(ex::detail::completion_scheduler_provider<env, ex::set_error_t>);
        STATIC_REQUIRE_FALSE(ex::detail::completion_scheduler_provider<env, ex::set_stopped_t>);
        CHECK(ex::get_env(sender).query(context_key{}) == 42);
        STATIC_REQUIRE_FALSE(has_query<env, local_key>);

        auto op = ex::connect(std::move(sender), receiver{&output});
        ex::start(op);
        CHECK((scheduled == 1 && child_scheduled == 0 && state.connections == 0 &&
               state.starts == 0));
        CHECK(output.errors == (failure == completion_kind::error ? 1 : 0));
        CHECK(output.stopped == (failure == completion_kind::stopped ? 1 : 0));
    }

    SECTION("preserves noncopyable const-lvalue and rvalue-reference environments") {
        child_state state{.scheduler = scheduler};
        reference_environment environment;
        struct ref_receiver : receiver {
            const reference_environment* env;
            const reference_environment& get_env() const noexcept { return *env; }
        };
        auto op1 = ex::connect(ex::starts_on(scheduler, child_sender{&state}),
                               ref_receiver{{&output}, &environment});
        ex::start(op1);
        CHECK(
            (scheduled == 1 && state.connections == 1 && state.starts == 1 && output.values == 1));

        struct rvalue_source : child_sender {
            reference_environment* env;
            reference_environment&& get_env() const noexcept { return std::move(*env); }
        };
        struct rvalue_receiver : receiver {
            reference_environment* env;
            reference_environment&& get_env() const noexcept { return std::move(*env); }
        };
        auto sndr2 = ex::starts_on(scheduler, rvalue_source{{&state}, &environment});
        CHECK(ex::get_env(sndr2).query(context_key{}) == 42);
        STATIC_REQUIRE_FALSE(has_query<ex::env_of_t<decltype(sndr2)>, local_key>);
        auto op2 = ex::connect(std::move(sndr2), rvalue_receiver{{&output}, &environment});
        ex::start(op2);
        CHECK(
            (scheduled == 2 && state.connections == 2 && state.starts == 2 && output.values == 2));
    }
}

TEST_CASE("starts_on permits receiver self-destruction and stays noexcept on nonthrowing paths",
          "[starts_on][lifetime][nonthrowing]") {
    SECTION("destruction during child or scheduler terminal completion") {
        int scheduled = 0;
        bool executing = false;
        test_scheduler scheduler{&scheduled, &executing};
        expect_value_and_destroy(ex::starts_on(scheduler, ex::just(7)), 7);
        expect_error_and_destroy(ex::starts_on(scheduler, ex::just_error(9)), 9);
        expect_stopped_and_destroy(ex::starts_on(scheduler, ex::just_stopped()));
        scheduler.completion = completion_kind::error;
        expect_error_and_destroy(ex::starts_on(scheduler, ex::just(7)),
                                 std::make_error_code(std::errc::resource_unavailable_try_again));
        scheduler.completion = completion_kind::stopped;
        expect_stopped_and_destroy(ex::starts_on(scheduler, ex::just(7)));
        CHECK((scheduled == 5 && !executing));
    }

    SECTION("nonthrowing inline path and noncopyable ref environment") {
        auto sender = ex::starts_on(ex::inline_scheduler{}, ex::just(42));
        STATIC_REQUIRE(std::same_as<ex::completion_signatures_of_t<decltype(sender)>,
                                    ex::completion_signatures<ex::set_value_t(int)>>);
        using val_rcvr = strict_value_receiver<ex::empty_env, int>;
        STATIC_REQUIRE(noexcept(ex::connect(std::move(sender), val_rcvr{})));
        std::tuple<int> out{0};
        int completions = 0;
        auto op = ex::connect(std::move(sender), val_rcvr{{}, &out, &completions});
        ex::start(op);
        CHECK((completions == 1 && std::get<0>(out) == 42));

        struct noncopy_env {
            noncopy_env() = default;
            noncopy_env(const noncopy_env&) = delete;
        };
        struct ref_rcvr {
            using receiver_concept = ex::receiver_tag;
            const noncopy_env* env;
            int* count;
            const noncopy_env& get_env() const noexcept { return *env; }
            void set_value() && noexcept { ++*count; }
        };
        noncopy_env env;
        int ref_done = 0;
        auto void_sndr = ex::starts_on(ex::inline_scheduler{}, ex::just());
        STATIC_REQUIRE(
            std::same_as<ex::completion_signatures_of_t<decltype(void_sndr), const noncopy_env&>,
                         ex::completion_signatures<ex::set_value_t()>>);
        STATIC_REQUIRE(noexcept(ex::connect(std::move(void_sndr), ref_rcvr{})));
        auto ref_op = ex::connect(std::move(void_sndr), ref_rcvr{&env, &ref_done});
        ex::start(ref_op);
        CHECK(ref_done == 1);
    }
}

TEST_CASE("starts_on executes child work on the target run_loop context", "[starts_on][property]") {
    check_property(
        "starts_on runs child in target context across outcomes and dispatch modes", [](auto& p) {
            const int payload = p.template arbitrary<int>();
            const auto kind =
                p.one_of(completion_kind::value, completion_kind::error, completion_kind::stopped);
            const auto mode = p.one_of(dispatch_mode::queued, dispatch_mode::immediate);

            int active_context = 0, child_context = -1;
            test_run_loop target{.id = 5};
            auto sched = target.get_scheduler(active_context, mode);

            if (kind == completion_kind::value) {
                auto op = connect_capture<int>(
                    ex::starts_on(sched, ex::just(payload) | ex::then([&](int v) noexcept {
                                             child_context = active_context;
                                             return v;
                                         })),
                    {}, &active_context);
                op.start();
                target.drain(active_context);
                p.assert_that(child_context == 5 && op.valued() && op.value() == payload);
            } else if (kind == completion_kind::error) {
                auto op = connect_capture<void, int>(
                    ex::starts_on(sched, ex::just() | ex::let_value([&]() noexcept {
                                             child_context = active_context;
                                             return ex::just_error(payload);
                                         })),
                    {}, &active_context);
                op.start();
                target.drain(active_context);
                p.assert_that(child_context == 5 && op.errored() && op.error() == payload);
            } else {
                auto op = connect_capture<void>(
                    ex::starts_on(sched, ex::just() | ex::let_value([&]() noexcept {
                                             child_context = active_context;
                                             return ex::just_stopped();
                                         })),
                    {}, &active_context);
                op.start();
                target.drain(active_context);
                p.assert_that(child_context == 5 && op.stopped());
            }
        });
}

} // namespace
