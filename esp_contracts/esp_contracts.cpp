// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include "esp_contracts.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>

#include "esp_log.h"
#include "sdkconfig.h"

#if defined(ESP_PLATFORM) && !CONFIG_IDF_TARGET_LINUX
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#endif

namespace {

constexpr std::size_t k_format_buffer_size = 256;

[[nodiscard]] const char* safe_string(const char* value) noexcept {
    return value != nullptr ? value : "<unknown>";
}

void log_formatted_violation(const char* message, const char* tag) noexcept {
    if (message == nullptr || message[0] == '\0') {
        return;
    }
#if defined(ESP_PLATFORM) && !CONFIG_IDF_TARGET_LINUX
    if (xPortInIsrContext() != 0) {
        esp_rom_printf("E (%s) %s\n", safe_string(tag), message);
        return;
    }
#endif
    ESP_LOGE(safe_string(tag), "%s", message);
}

} // namespace

namespace esp::contracts {

std::string_view format_violation(std::span<char> buffer,
                                  const std::contracts::contract_violation& violation) noexcept {
    if (buffer.empty()) {
        return {};
    }

    const auto location = violation.location();
    const auto kind = enum_name(violation.kind());
    const auto semantic = enum_name(violation.semantic());
    const auto mode = enum_name(violation.mode());

    const int written = std::snprintf(
        buffer.data(), buffer.size(),
        "ESP_CONTRACT_VIOLATION kind=%.*s semantic=%.*s mode=%.*s predicate=%s location=%s:%lu "
        "function=%s",
        static_cast<int>(kind.size()), kind.data(), static_cast<int>(semantic.size()),
        semantic.data(), static_cast<int>(mode.size()), mode.data(),
        safe_string(violation.comment()), safe_string(location.file_name()),
        static_cast<unsigned long>(location.line()), safe_string(location.function_name()));

    if (written < 0) {
        buffer[0] = '\0';
        return {};
    }

    const auto length = std::min(static_cast<std::size_t>(written), buffer.size() - 1);
    return {buffer.data(), length};
}

void log_violation(const std::contracts::contract_violation& violation, const char* tag) noexcept {
    std::array<char, k_format_buffer_size> buffer{};
    const auto message = format_violation(buffer, violation);
    if (!message.empty()) {
        log_formatted_violation(buffer.data(), tag);
    }
}

void default_handle_violation(const std::contracts::contract_violation& violation,
                              const char* tag) noexcept {
    std::array<char, k_format_buffer_size> buffer{};
    const auto message = format_violation(buffer, violation);
    if (!message.empty()) {
        log_formatted_violation(buffer.data(), tag);
    }
    if (violation.is_terminating()) {
#if defined(ESP_PLATFORM) && !CONFIG_IDF_TARGET_LINUX
        esp_system_abort(message.empty() ? "ESP_CONTRACT_VIOLATION" : buffer.data());
#else
        std::abort();
#endif
    }
}

} // namespace esp::contracts

#if CONFIG_ESP_CONTRACTS_DEFAULT_HANDLER
void handle_contract_violation(const std::contracts::contract_violation& violation) noexcept {
    esp::contracts::default_handle_violation(violation);
}
#endif
