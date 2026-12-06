// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <concepts>
#include <contracts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <system_error>
#include <utility>
#include <esp_log.h>
#include <esp_system.h>
#include "esp_execution.hpp"
#include "esp_execution/ext/next.hpp"
#include "esp_execution/ext/repeat.hpp"
#include "esp_execution/ext/sequence.hpp"
#include "esp_execution/freertos/task_context.hpp"
#include "esp_execution/freertos/wait.hpp"
#include "esp_platform_cpp/i2c.hpp"
#include "lsm6ds3_fifo.hpp"

void handle_contract_violation(const std::contracts::contract_violation& violation) noexcept {
    const auto location = violation.location();
    ESP_LOGE("i2c-imu", "Contract: %s at %s:%u", violation.comment(), location.file_name(),
             static_cast<unsigned>(location.line()));
    esp_system_abort("Contract violation");
}

namespace {
namespace execution = esp::execution;
namespace platform = esp::platform;

constexpr auto interrupt_pin = GPIO_NUM_3;
constexpr std::size_t batch_limit = 0; // Zero runs continuously.

void log_error(const char* stage, auto error) noexcept {
    using error_type = decltype(error);
    if constexpr (std::same_as<error_type, std::exception_ptr>) {
        try {
            std::rethrow_exception(error);
        } catch (const std::exception& exception) {
            ESP_LOGE("i2c-imu", "%s: %s", stage, exception.what());
        } catch (...) {
            ESP_LOGE("i2c-imu", "%s: unknown exception", stage);
        }
    } else if constexpr (std::same_as<error_type, imu_example::fifo_error>) {
        const auto* message = error == imu_example::fifo_error::overrun
                                  ? "IMU FIFO overrun"
                                  : "IMU FIFO sample alignment lost";
        ESP_LOGE("i2c-imu", "%s: %s", stage, message);
    } else if constexpr (std::same_as<error_type, esp_err_t>) {
        ESP_LOGE("i2c-imu", "%s: %s", stage, esp_err_to_name(error));
    } else if constexpr (std::same_as<error_type, std::error_code>) {
        ESP_LOGE("i2c-imu", "%s: error %d", stage, error.value());
    } else {
        ESP_LOGE("i2c-imu", "%s: error %d", stage, static_cast<int>(error));
    }
}

auto make_bus() -> platform::i2c::master_bus {
    return platform::i2c::master_bus{
        {.i2c_port = I2C_NUM_0,
         .sda_io_num = GPIO_NUM_5,
         .scl_io_num = GPIO_NUM_6,
         .clk_source = I2C_CLK_SRC_DEFAULT,
         .glitch_ignore_cnt = 7,
         .intr_priority = 0,
         .trans_queue_depth = 1,
         .flags = {.enable_internal_pullup = true, .allow_pd = false}}};
}

auto process_batch(std::span<const std::byte> batch, std::size_t& batches) noexcept -> bool {
    contract_assert(!xPortInIsrContext());
    ++batches;
    const auto first =
        std::to_integer<unsigned>(batch[0]) | (std::to_integer<unsigned>(batch[1]) << 8U);
    ESP_LOGI("i2c-imu", "Batch %u: %u bytes, gyro X %d on %s", static_cast<unsigned>(batches),
             static_cast<unsigned>(batch.size()),
             static_cast<int>(static_cast<std::int16_t>(first)), pcTaskGetName(nullptr));
    return batch_limit == 0 || batches < batch_limit;
}
} // namespace

extern "C" void app_main() {
    ESP_LOGI("i2c-imu", "Acquisition limit: %u batches (0 = continuous)",
             static_cast<unsigned>(batch_limit));

    auto i2c_bus = make_bus();
    execution::freertos::task_context worker{{.name = "imu", .queue_capacity = 8}};
    imu_example::lsm6ds3_fifo sensor{i2c_bus, interrupt_pin, worker.get_scheduler()};

    std::array<std::byte, imu_example::batch_bytes> batch{};
    auto stream = sensor.batches(batch);
    std::size_t batches = 0;
    bool ok = true;

    auto acquisition =
        execution::ext::next(stream) |
        execution::then([&batches](std::optional<std::span<const std::byte>> samples) noexcept {
            return samples ? process_batch(*samples, batches) : false;
        }) |
        execution::ext::repeat_until([](bool keep_running) noexcept { return !keep_running; }) |
        execution::upon_error([&ok](auto error) noexcept {
            log_error("acquisition", error);
            ok = false;
        }) |
        execution::upon_stopped([&ok]() noexcept { ok = false; });

    auto work = execution::ext::sequence(sensor.start(), std::move(acquisition), sensor.stop()) |
                execution::upon_error([&ok](auto error) noexcept {
                    log_error("start or stop sensor", error);
                    ok = false;
                });

    const auto completed = execution::freertos::wait(std::move(work));
    ESP_ERROR_CHECK(completed && ok ? ESP_OK : ESP_FAIL);
    ESP_LOGI("i2c-imu", "IMU acquisition completed: %u batches", static_cast<unsigned>(batches));
}
