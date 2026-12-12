// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>

#include "sdkconfig.h"

#if defined(ESP_PLATFORM) && !CONFIG_IDF_TARGET_LINUX
#include "soc/soc_caps.h"
#endif

namespace esp::platform {

enum class target : std::uint8_t {
    unknown,
    host,
    esp32,
    esp32s2,
    esp32s3,
    esp32c2,
    esp32c3,
    esp32c5,
    esp32c6,
    esp32c61,
    esp32h2,
    esp32h21,
    esp32h4,
    esp32p4,
    esp32s31,
};

enum class cpu_arch : std::uint8_t {
    unknown,
    host,
    xtensa,
    riscv,
};

enum class cycle_counter_kind : std::uint8_t {
    none,
    cpu_cycle_32,
    riscv_zicntr_64,
};

struct capabilities {
    target chip = target::unknown;
    cpu_arch arch = cpu_arch::unknown;
    cycle_counter_kind cycle_counter = cycle_counter_kind::none;
    std::size_t core_count = 1;
    std::size_t simd_alignment = 0;
    bool has_esp_timer = false;
    bool has_pie = false;
    bool pie_core1_only = false;

    [[nodiscard]] constexpr bool is_host() const noexcept { return chip == target::host; }
    [[nodiscard]] constexpr bool is_dual_core() const noexcept { return core_count > 1; }
};

namespace detail {

[[nodiscard]] consteval target detect_target() noexcept {
#if defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX
    return target::host;
#elif defined(CONFIG_IDF_TARGET_ESP32) && CONFIG_IDF_TARGET_ESP32
    return target::esp32;
#elif defined(CONFIG_IDF_TARGET_ESP32S2) && CONFIG_IDF_TARGET_ESP32S2
    return target::esp32s2;
#elif defined(CONFIG_IDF_TARGET_ESP32S3) && CONFIG_IDF_TARGET_ESP32S3
    return target::esp32s3;
#elif defined(CONFIG_IDF_TARGET_ESP32C2) && CONFIG_IDF_TARGET_ESP32C2
    return target::esp32c2;
#elif defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
    return target::esp32c3;
#elif defined(CONFIG_IDF_TARGET_ESP32C5) && CONFIG_IDF_TARGET_ESP32C5
    return target::esp32c5;
#elif defined(CONFIG_IDF_TARGET_ESP32C6) && CONFIG_IDF_TARGET_ESP32C6
    return target::esp32c6;
#elif defined(CONFIG_IDF_TARGET_ESP32C61) && CONFIG_IDF_TARGET_ESP32C61
    return target::esp32c61;
#elif defined(CONFIG_IDF_TARGET_ESP32H2) && CONFIG_IDF_TARGET_ESP32H2
    return target::esp32h2;
#elif defined(CONFIG_IDF_TARGET_ESP32H21) && CONFIG_IDF_TARGET_ESP32H21
    return target::esp32h21;
#elif defined(CONFIG_IDF_TARGET_ESP32H4) && CONFIG_IDF_TARGET_ESP32H4
    return target::esp32h4;
#elif defined(CONFIG_IDF_TARGET_ESP32P4) && CONFIG_IDF_TARGET_ESP32P4
    return target::esp32p4;
#elif defined(CONFIG_IDF_TARGET_ESP32S31) && CONFIG_IDF_TARGET_ESP32S31
    return target::esp32s31;
#elif !defined(ESP_PLATFORM)
    return target::host;
#else
    return target::unknown;
#endif
}

[[nodiscard]] consteval cpu_arch detect_arch() noexcept {
#if !defined(ESP_PLATFORM) || (defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX)
    return cpu_arch::host;
#elif defined(__XTENSA__)
    return cpu_arch::xtensa;
#elif defined(__riscv)
    return cpu_arch::riscv;
#else
    return cpu_arch::unknown;
#endif
}

[[nodiscard]] consteval cycle_counter_kind detect_cycle_counter() noexcept {
#if defined(ESP_PLATFORM) && !(defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX)
#if defined(__riscv) && !SOC_CPU_HAS_CSR_PC
    return cycle_counter_kind::riscv_zicntr_64;
#else
    return cycle_counter_kind::cpu_cycle_32;
#endif
#else
    return cycle_counter_kind::none;
#endif
}

[[nodiscard]] consteval std::size_t detect_core_count() noexcept {
#if defined(ESP_PLATFORM) && !(defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX)
#if defined(CONFIG_FREERTOS_UNICORE) && CONFIG_FREERTOS_UNICORE
    return 1;
#elif defined(SOC_CPU_CORES_NUM)
    return static_cast<std::size_t>(SOC_CPU_CORES_NUM);
#else
    return 1;
#endif
#else
    return 1;
#endif
}

[[nodiscard]] consteval capabilities detect_capabilities() noexcept {
    constexpr target detected_chip = detect_target();
    constexpr bool on_esp =
#if defined(ESP_PLATFORM) && !(defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX)
        true;
#else
        false;
#endif
    constexpr bool has_pie = detected_chip == target::esp32s3 || detected_chip == target::esp32p4 ||
                             detected_chip == target::esp32s31;
    return capabilities{
        .chip = detected_chip,
        .arch = detect_arch(),
        .cycle_counter = detect_cycle_counter(),
        .core_count = detect_core_count(),
        .simd_alignment = has_pie ? 16U : 0U,
        .has_esp_timer = on_esp,
        .has_pie = has_pie,
        .pie_core1_only = detected_chip == target::esp32s31,
    };
}

} // namespace detail

inline constexpr capabilities active = detail::detect_capabilities();

} // namespace esp::platform
