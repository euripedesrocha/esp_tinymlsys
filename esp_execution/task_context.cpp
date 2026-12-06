// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include "esp_execution/freertos/task_context.hpp"

#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>

namespace esp::execution::freertos {

task_context::task_context(config configuration) {
    contract_assert(!xPortInIsrContext());
    const auto capacity = configuration.queue_capacity;
    if (capacity > std::numeric_limits<UBaseType_t>::max() / 2) {
        throw std::bad_alloc{};
    }
    using queue_owner =
        std::unique_ptr<std::remove_pointer_t<QueueHandle_t>, decltype(&vQueueDelete)>;
    queue_owner work{xQueueCreate(capacity, sizeof(detail::task_job)), vQueueDelete};
    queue_owner errors{xQueueCreate(capacity, sizeof(detail::task_job)), vQueueDelete};
    queue_owner ready{xQueueCreateSet(capacity * 2), vQueueDelete};
    queue_owner completed{xSemaphoreCreateBinary(), vQueueDelete};
    if (!work || !errors || !ready || !completed) {
        throw std::bad_alloc{};
    }
    if (xQueueAddToSet(work.get(), ready.get()) != pdPASS ||
        xQueueAddToSet(errors.get(), ready.get()) != pdPASS) {
        std::abort(); // Both queues were created empty and are owned by this context.
    }
    struct queue_set_membership_guard {
        QueueHandle_t work;
        QueueHandle_t errors;
        QueueSetHandle_t set;
        bool active = true;

        ~queue_set_membership_guard() {
            if (active) {
                xQueueRemoveFromSet(work, set);
                xQueueRemoveFromSet(errors, set);
            }
        }
    } membership{work.get(), errors.get(), ready.get()};

    queue_ = work.get();
    error_queue_ = errors.get();
    queue_set_ = ready.get();
    completed_ = completed.get();

    const auto created =
        xTaskCreatePinnedToCore(task_entry, configuration.name, configuration.stack_size, this,
                                configuration.priority, &task_, configuration.core_id);
    if (created != pdPASS) {
        throw std::bad_alloc{};
    }
    membership.active = false;
    work.release();
    errors.release();
    ready.release();
    completed.release();
}

task_context::~task_context() {
    finish();
    xSemaphoreTake(completed_, portMAX_DELAY);
    vSemaphoreDelete(completed_);
    xQueueRemoveFromSet(queue_, queue_set_);
    xQueueRemoveFromSet(error_queue_, queue_set_);
    vQueueDelete(queue_set_);
    vQueueDelete(error_queue_);
    vQueueDelete(queue_);
}

void task_context::finish() noexcept {
    contract_assert(!xPortInIsrContext());
    contract_assert(task_ != xTaskGetCurrentTaskHandle());
    if (!accepting_.exchange(false)) {
        return;
    }

    const detail::task_job stop{};
    if (xQueueSend(queue_, &stop, portMAX_DELAY) != pdPASS) {
        std::abort();
    }
}

auto task_context::submit(detail::task_job job, submission_policy policy) noexcept
    -> detail::submission_result {
    const bool from_isr = xPortInIsrContext() == pdTRUE;
    if (policy.wait_ticks_ != 0) {
        contract_assert(!from_isr);
        contract_assert(task_ != xTaskGetCurrentTaskHandle());
    }

    if (from_isr) {
        submit_from_isr(job);
        return detail::submission_result::accepted;
    }
    if (!accepting_.load()) {
        return detail::submission_result::stopped;
    }
    if (xQueueSend(queue_, &job, policy.wait_ticks_) != pdPASS) {
        return policy.wait_ticks_ == 0 ? detail::submission_result::queue_full
                                       : detail::submission_result::queue_timeout;
    }

    return detail::submission_result::accepted;
}

void task_context::submit_from_isr(const detail::task_job& job) noexcept {
    if (!accepting_.load()) {
        std::abort(); // ISR producers must stop before the worker shuts down.
    }

    BaseType_t task_woken = pdFALSE;
    if (xQueueSendFromISR(queue_, &job, &task_woken) != pdPASS &&
        xQueueSendFromISR(error_queue_, &job, &task_woken) != pdPASS) {
        std::abort(); // The rejected operation has no remaining completion path.
    }
    if (task_woken != pdFALSE) {
        portYIELD_FROM_ISR(task_woken);
    }
}

void task_context::post(void* state,
                        void (&complete)(void*, detail::submission_result) noexcept) noexcept {
    const detail::task_job job{state, complete};
    if (xPortInIsrContext() == pdTRUE) {
        submit_from_isr(job);
        return;
    }
    if (!accepting_.load()) {
        std::abort();
    }
    if (xQueueSend(queue_, &job, 0) != pdPASS && xQueueSend(error_queue_, &job, 0) != pdPASS) {
        std::abort();
    }
}

void task_context::run() noexcept {
    for (;;) {
        const auto ready = xQueueSelectFromSet(queue_set_, portMAX_DELAY);
        detail::task_job job;
        if (xQueueReceive(ready, &job, 0) != pdPASS) {
            std::abort(); // This worker is the only consumer of the queue set.
        }
        if (job.complete == nullptr) {
            return;
        }
        const auto outcome = !accepting_.load()      ? detail::submission_result::stopped
                             : ready == error_queue_ ? detail::submission_result::queue_full
                                                     : detail::submission_result::accepted;
        job.complete(job.state, outcome);
    }
}

void task_context::task_entry(void* state) noexcept {
    auto& self = *static_cast<task_context*>(state);
    self.run();
    xSemaphoreGive(self.completed_);
    vTaskDelete(nullptr);
}

} // namespace esp::execution::freertos
