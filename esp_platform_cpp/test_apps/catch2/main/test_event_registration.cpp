// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <system_error>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <esp_event.h>

#include "esp_freertos_cpp/semaphore.hpp"
#include "esp_platform_cpp/error.hpp"
#include "esp_platform_cpp/event.hpp"

namespace {
using esp::freertos::binary_semaphore;
using esp::platform::event_loop;
using esp::platform::event_registration;
using namespace std::chrono_literals;

ESP_EVENT_DEFINE_BASE(registration_test_events);
constexpr std::int32_t value_event = 1;
constexpr std::int32_t fence_event = 2;

struct observation {
    std::atomic_uint calls = 0;
    std::atomic_int value = 0;
    std::atomic_bool correct_route = true;
    int multiplier = 1;
};

void record_event(void* argument, esp_event_base_t base, std::int32_t id, void* data) noexcept {
    auto& observed = *static_cast<observation*>(argument);
    if (base != registration_test_events || id != value_event || xPortInIsrContext()) {
        observed.correct_route.store(false);
    }
    observed.value.store(*static_cast<int*>(data) * observed.multiplier);
    observed.calls.fetch_add(1);
}

void signal_fence(void* argument, esp_event_base_t, std::int32_t, void*) noexcept {
    if (!static_cast<binary_semaphore*>(argument)->release()) {
        std::abort();
    }
}

struct default_loop {
    default_loop() { ESP_ERROR_CHECK(esp_event_loop_create_default()); }
    ~default_loop() { ESP_ERROR_CHECK(esp_event_loop_delete_default()); }
};

// A fence posted after the value event joins its dispatch, including all
// handlers on that event, before assertions or borrowed-state changes.
void dispatch_default(int value, binary_semaphore& fence) {
    REQUIRE(esp_event_post(registration_test_events, value_event, &value, sizeof(value),
                           pdMS_TO_TICKS(5000)) == ESP_OK);
    REQUIRE(esp_event_post(registration_test_events, fence_event, nullptr, 0,
                           pdMS_TO_TICKS(5000)) == ESP_OK);
    if (!fence.try_acquire_for(5s)) {
        std::fputs("Timed out joining the default event loop; cannot safely unwind\n", stderr);
        std::abort();
    }
}
} // namespace

TEST_CASE("Default event registration borrows an existing loop and unregisters at scope exit",
          "[idf][event_registration]") {
    default_loop loop;
    binary_semaphore fence;
    observation observed;
    event_registration barrier{registration_test_events, fence_event, signal_fence, &fence};
    {
        event_registration registration{registration_test_events, value_event, record_event,
                                        &observed};
        dispatch_default(7, fence);
        REQUIRE(observed.calls.load() == 1);
        REQUIRE(observed.value.load() == 7);
        REQUIRE(observed.correct_route.load());
    }
    // The loop and the independent fence registration remain usable.
    dispatch_default(9, fence);
    REQUIRE(observed.calls.load() == 1);
    REQUIRE(observed.value.load() == 7);
}

TEST_CASE("Custom event registrations preserve independent instances and borrowed callback state",
          "[idf][event_loop][event_registration]") {
    event_loop loop{{.queue_size = 8,
                     .task_name = nullptr,
                     .task_priority = 0,
                     .task_stack_size = 0,
                     .task_core_id = tskNO_AFFINITY}};
    const auto handle = loop.invoke([](auto handle) { return handle; });
    const auto dispatch = [&](int value) {
        REQUIRE(loop.invoke(esp_event_post_to, registration_test_events, value_event, &value,
                            sizeof(value), 0) == ESP_OK);
        REQUIRE(loop.invoke(esp_event_loop_run, 0) == ESP_OK);
    };
    observation retained;
    observation scoped;
    {
        event_registration first{handle, registration_test_events, value_event, record_event,
                                 &retained};
        {
            event_registration original{handle, registration_test_events, value_event, record_event,
                                        &scoped};
            event_registration second{std::move(original)};
            dispatch(3);
            REQUIRE(retained.calls.load() == 1);
            REQUIRE(scoped.calls.load() == 1);
            REQUIRE(retained.value.load() == 3);
            REQUIRE(scoped.value.load() == 3);
            // A later dispatch observes changes to the original argument.
            scoped.multiplier = 4;
            dispatch(5);
            REQUIRE(scoped.value.load() == 20);
            REQUIRE(scoped.calls.load() == 2);
        }
        retained.multiplier = 2;
        dispatch(8);
        REQUIRE(retained.calls.load() == 3);
        REQUIRE(retained.value.load() == 16);
        REQUIRE(scoped.calls.load() == 2);
        REQUIRE(scoped.value.load() == 20);
        REQUIRE(retained.correct_route.load());
        REQUIRE(scoped.correct_route.load());
    }
    // Registration destruction leaves the borrowed loop available to its owner.
    dispatch(11);
    REQUIRE(retained.calls.load() == 3);
    REQUIRE(scoped.calls.load() == 2);
}

TEST_CASE("Wildcard event registrations use the native base and ID filters",
          "[idf][event_loop][event_registration]") {
    ESP_EVENT_DEFINE_BASE(other_events);
    event_loop loop{{.queue_size = 8,
                     .task_name = nullptr,
                     .task_priority = 0,
                     .task_stack_size = 0,
                     .task_core_id = tskNO_AFFINITY}};
    const auto handle = loop.invoke([](auto handle) { return handle; });
    const auto dispatch = [&](esp_event_base_t base, std::int32_t id) {
        REQUIRE(loop.invoke(esp_event_post_to, base, id, nullptr, 0, 0) == ESP_OK);
        REQUIRE(loop.invoke(esp_event_loop_run, 0) == ESP_OK);
    };
    const auto count_event = [](void* argument, esp_event_base_t, std::int32_t, void*) noexcept {
        ++*static_cast<unsigned*>(argument);
    };
    unsigned base_calls = 0;
    unsigned loop_calls = 0;
    {
        event_registration base_filter{handle, registration_test_events, ESP_EVENT_ANY_ID,
                                       count_event, &base_calls};
        event_registration loop_filter{handle, ESP_EVENT_ANY_BASE, ESP_EVENT_ANY_ID, count_event,
                                       &loop_calls};

        dispatch(registration_test_events, value_event);
        dispatch(registration_test_events, fence_event);
        dispatch(other_events, value_event);
        CHECK(base_calls == 2);
        CHECK(loop_calls == 3);
    }
    dispatch(registration_test_events, value_event);
    CHECK(base_calls == 2);
    CHECK(loop_calls == 3);

    bool rejected = false;
    try {
        event_registration invalid{handle, ESP_EVENT_ANY_BASE, value_event, count_event,
                                   &loop_calls};
    } catch (const std::system_error& exception) {
        rejected = true;
        CHECK(exception.code().value() == ESP_ERR_INVALID_ARG);
        CHECK(&exception.code().category() == &esp::platform::idf_category());
    }
    REQUIRE(rejected);
}
