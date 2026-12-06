// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <expected>
#include <memory>
#include <new>
#include <optional>
#include <ostream>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution.hpp"
#include "esp_execution/ext/callback_sender.hpp"
#include "esp_execution/freertos/isr_latch.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"
#include "esp_execution_test/expect.hpp"
#include "esp_execution_test/property.hpp"
#include "esp_execution_test/schedulers.hpp"

namespace {
namespace ex = esp::execution;
using ex::freertos::isr_latch_error;
using namespace esp_execution_test;

struct noop_mutex {
    void lock() noexcept {}
    void unlock() noexcept {}
};

struct owner_destroying_receiver {
    using receiver_concept = ex::receiver_tag;
    std::unique_ptr<ex::freertos::isr_latch<int>>* owner;
    int* value;
    int* completions;

    void set_value(int v) && noexcept {
        *value = v;
        ++(*completions);
        owner->reset();
    }
    void set_error(isr_latch_error) && noexcept {
        ++(*completions);
        FAIL_CHECK("Unexpected error during owner destruction");
        owner->reset();
    }
};

// Stateful model-based test fixtures for callback_rendezvous (latch & ignore policies).
using rendezvous_outcome = std::variant<int, ex::ext::callback_error>;

struct rendezvous_model {
    std::optional<int> latched{};
    bool waiter_active = false;
    std::vector<rendezvous_outcome> scheduled{};
    std::vector<rendezvous_outcome> delivered{};
};

template <ex::ext::callback_idle_policy Policy> struct rendezvous_sut {
    using rendezvous_type = ex::ext::callback_rendezvous<noop_mutex, int, Policy, void>;

    struct slot {
        std::vector<rendezvous_outcome>* delivered;
        bool completed = false;

        struct receiver {
            using receiver_concept = ex::receiver_tag;
            slot* owner;

            void set_value(int v) && noexcept {
                owner->completed = true;
                owner->delivered->push_back(v);
            }
            void set_error(ex::ext::callback_error e) && noexcept {
                owner->completed = true;
                owner->delivered->push_back(e);
            }
            void set_stopped() && noexcept { owner->completed = true; }
        };

        using sender_type = decltype(std::declval<rendezvous_type&>().async_wait() |
                                     ex::continues_on(std::declval<test_run_loop::scheduler>()));
        using op_type = decltype(ex::connect(std::declval<sender_type>(), receiver{nullptr}));

        op_type op;

        slot(rendezvous_type& rv, test_run_loop::scheduler sched,
             std::vector<rendezvous_outcome>* out)
            : delivered(out),
              op(ex::connect(rv.async_wait() | ex::continues_on(sched), receiver{this})) {}

        void start() & noexcept { ex::start(op); }
    };

    int active_context = 0;
    test_run_loop worker{.id = 1};
    rendezvous_type rendezvous{};
    std::vector<std::unique_ptr<slot>> slots{};
    std::vector<rendezvous_outcome> delivered{};

    void start_wait() {
        auto s =
            std::make_unique<slot>(rendezvous, worker.get_scheduler(active_context), &delivered);
        auto* ptr = s.get();
        slots.push_back(std::move(s));
        ptr->start();
    }

    auto drain_one() -> bool {
        const bool ran = worker.drain_one(active_context);
        std::erase_if(slots, [](const std::unique_ptr<slot>& s) { return s->completed; });
        return ran;
    }

    ~rendezvous_sut() {
        rendezvous.notify(0);
        worker.drain(active_context);
        slots.clear();
    }
};

template <ex::ext::callback_idle_policy Policy> struct notify_cmd {
    int value = 0;

    void generate(auto& prop) { value = prop.in_range(-100, 100); }

    void apply(rendezvous_model& m) const {
        if (m.waiter_active) {
            m.waiter_active = false;
            m.scheduled.push_back(value);
        } else if constexpr (Policy == ex::ext::callback_idle_policy::latch) {
            m.latched = value;
        }
    }

    void run(const rendezvous_model& m, rendezvous_sut<Policy>& sut, auto& prop) const {
        sut.rendezvous.notify(value);
        auto expected = m;
        apply(expected);
        prop.assert_that(sut.worker.pending() == expected.scheduled.size());
        prop.assert_that(sut.delivered == expected.delivered);
    }

    void show(std::ostream& os) const { os << "Notify(" << value << ")"; }
};

template <ex::ext::callback_idle_policy Policy> struct start_wait_cmd {
    void apply(rendezvous_model& m) const {
        if (m.waiter_active) {
            m.scheduled.push_back(ex::ext::callback_error::busy);
        } else if (m.latched.has_value()) {
            m.scheduled.push_back(*m.latched);
            m.latched.reset();
        } else {
            m.waiter_active = true;
        }
    }

    void run(const rendezvous_model& m, rendezvous_sut<Policy>& sut, auto& prop) const {
        sut.start_wait();
        auto expected = m;
        apply(expected);
        prop.assert_that(sut.worker.pending() == expected.scheduled.size());
        prop.assert_that(sut.delivered == expected.delivered);
    }

    void show(std::ostream& os) const { os << "StartWait()"; }
};

template <ex::ext::callback_idle_policy Policy> struct drain_one_cmd {
    auto precondition(const rendezvous_model& m) const -> bool { return !m.scheduled.empty(); }

    void apply(rendezvous_model& m) const {
        m.delivered.push_back(m.scheduled.front());
        m.scheduled.erase(m.scheduled.begin());
    }

    void run(const rendezvous_model& m, rendezvous_sut<Policy>& sut, auto& prop) const {
        prop.assert_that(sut.drain_one());
        auto expected = m;
        apply(expected);
        prop.assert_that(sut.worker.pending() == expected.scheduled.size());
        prop.assert_that(sut.delivered == expected.delivered);
    }

    void show(std::ostream& os) const { os << "DrainOne()"; }
};

} // namespace

TEST_CASE("Void ISR latch coalesces notifications before wait and wakes active waiter",
          "[callback][latch]") {
    ex::freertos::isr_latch<> latch;
    latch.notify();
    latch.notify();
    expect_void(latch.async_wait(ex::inline_scheduler{}));

    auto second = connect_capture<void, isr_latch_error>(latch.async_wait(ex::inline_scheduler{}));
    second.start();
    REQUIRE_FALSE(second.done());
    latch.notify();
    REQUIRE(second.valued());
    REQUIRE_FALSE(second.errored());
    REQUIRE(second.completions() == 1);
}

TEST_CASE("callback_rendezvous latch and ignore policies match reference model under interleavings",
          "[callback][latch][property]") {
    SECTION("latch idle policy") {
        constexpr auto policy = ex::ext::callback_idle_policy::latch;
        check_state_machine(
            "callback_rendezvous<latch> state machine", rendezvous_model{},
            []() { return rendezvous_sut<policy>{}; },
            command_list<notify_cmd<policy>, start_wait_cmd<policy>, drain_one_cmd<policy>>{});
    }

    SECTION("ignore idle policy") {
        constexpr auto policy = ex::ext::callback_idle_policy::ignore;
        check_state_machine(
            "callback_rendezvous<ignore> state machine", rendezvous_model{},
            []() { return rendezvous_sut<policy>{}; },
            command_list<notify_cmd<policy>, start_wait_cmd<policy>, drain_one_cmd<policy>>{});
    }
}

TEST_CASE("ISR latch delivers onto a FreeRTOS task_context", "[callback][latch][freertos]") {
    ex::freertos::task_context worker{{.name = "latch-worker", .queue_capacity = 4}};
    ex::freertos::isr_latch<int> latch;
    TaskHandle_t observed_task = nullptr;
    int observed_value = 0;
    latch.notify(99);
    auto work = latch.async_wait(worker.get_scheduler()) | ex::then([&](int value) noexcept {
                    observed_value = value;
                    observed_task = xTaskGetCurrentTaskHandle();
                }) |
                ex::upon_error([](auto) noexcept { std::abort(); }) |
                ex::upon_stopped([]() noexcept { std::abort(); });
    REQUIRE(ex::freertos::wait(std::move(work)));
    REQUIRE(observed_value == 99);
    REQUIRE(observed_task != nullptr);
    REQUIRE(observed_task != xTaskGetCurrentTaskHandle());
}

TEST_CASE("ISR latch delivery can destroy its operation or owner inline",
          "[callback][latch][lifetime]") {
    using latch_type = ex::freertos::isr_latch<int>;

    SECTION("destroying operation on notify handoff") {
        auto owner = std::make_unique<latch_type>();
        struct lifetime {
            void* operation;
            void (*destroy)(void*) noexcept;
            int value = 0;
        } record{};
        struct destroying_receiver {
            using receiver_concept = ex::receiver_tag;
            lifetime& record;
            void set_value(int value) && noexcept {
                auto& detached = record;
                detached.value = value;
                detached.destroy(std::exchange(detached.operation, nullptr));
            }
            void set_error(isr_latch_error) && noexcept { std::abort(); }
        };
        using operation = decltype(ex::connect(owner->async_wait(ex::inline_scheduler{}),
                                               destroying_receiver{record}));
        alignas(operation) std::byte storage[sizeof(operation)];
        record.operation = ::new (static_cast<void*>(storage)) operation(
            ex::connect(owner->async_wait(ex::inline_scheduler{}), destroying_receiver{record}));
        record.destroy = [](void* state) noexcept {
            std::destroy_at(static_cast<operation*>(state));
        };
        ex::start(*static_cast<operation*>(record.operation));
        owner->notify(42);
        REQUIRE(record.operation == nullptr);
        REQUIRE(record.value == 42);
    }

    SECTION("destroying latch owner on notify handoff") {
        auto owner = std::make_unique<latch_type>();
        auto* producer = owner.get();
        int value = 0;
        int completions = 0;
        auto read = ex::connect(producer->async_wait(ex::inline_scheduler{}),
                                owner_destroying_receiver{&owner, &value, &completions});
        ex::start(read);
        producer->notify(55);
        REQUIRE(owner == nullptr);
        REQUIRE(value == 55);
        REQUIRE(completions == 1);
    }

    SECTION("destroying latch owner on synchronous drain") {
        auto owner = std::make_unique<latch_type>();
        auto* producer = owner.get();
        producer->notify(77);
        int value = 0;
        int completions = 0;
        auto read = ex::connect(producer->async_wait(ex::inline_scheduler{}),
                                owner_destroying_receiver{&owner, &value, &completions});
        ex::start(read);
        REQUIRE(owner == nullptr);
        REQUIRE(value == 77);
        REQUIRE(completions == 1);
    }
}

TEST_CASE("ISR latch supports lazy activation on start and delivers onto FreeRTOS task_context",
          "[callback][latch][freertos]") {
    ex::freertos::task_context worker{{.name = "latch-activate", .queue_capacity = 4}};
    ex::freertos::isr_latch<int> latch;
    int activations = 0;
    TaskHandle_t observed_task = nullptr;
    int observed_value = 0;

    SECTION("early notification during activate completes on destination task") {
        auto work = latch.async_wait(worker.get_scheduler(),
                                     [&]() noexcept -> std::expected<void, int> {
                                         ++activations;
                                         latch.notify(123);
                                         return {};
                                     }) |
                    ex::then([&](int value) noexcept {
                        observed_value = value;
                        observed_task = xTaskGetCurrentTaskHandle();
                    }) |
                    ex::upon_error([](auto) noexcept { std::abort(); }) |
                    ex::upon_stopped([]() noexcept { std::abort(); });
        REQUIRE(activations == 0);
        REQUIRE(ex::freertos::wait(std::move(work)));
        REQUIRE(activations == 1);
        REQUIRE(observed_value == 123);
        REQUIRE(observed_task != nullptr);
        REQUIRE(observed_task != xTaskGetCurrentTaskHandle());
    }

    SECTION("synchronous error from activate reaches destination error path") {
        int observed_error = 0;
        auto work = latch.async_wait(worker.get_scheduler(),
                                     [&]() noexcept -> std::expected<void, int> {
                                         ++activations;
                                         return std::unexpected(-42);
                                     }) |
                    ex::then([](int) noexcept { std::abort(); }) |
                    ex::upon_error([&](auto error) noexcept {
                        observed_task = xTaskGetCurrentTaskHandle();
                        if constexpr (std::same_as<decltype(error), int>) {
                            observed_error = error;
                        } else {
                            std::abort();
                        }
                    }) |
                    ex::upon_stopped([]() noexcept { std::abort(); });
        REQUIRE(ex::freertos::wait(std::move(work)));
        REQUIRE(activations == 1);
        REQUIRE(observed_error == -42);
        REQUIRE(observed_task != nullptr);
        REQUIRE(observed_task != xTaskGetCurrentTaskHandle());
    }
}
