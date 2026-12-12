// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_test_macros.hpp>

#include "esp_platform_cpp/target.hpp"

namespace {
using esp::platform::active;
using esp::platform::cpu_arch;
using esp::platform::cycle_counter_kind;
using esp::platform::target;
} // namespace

TEST_CASE("ESP builds report a consistent chip capability profile", "[target]") {
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    STATIC_REQUIRE(active.chip == target::esp32s3);
#elif defined(CONFIG_IDF_TARGET_ESP32P4)
    STATIC_REQUIRE(active.chip == target::esp32p4);
#elif defined(CONFIG_IDF_TARGET_ESP32S31)
    STATIC_REQUIRE(active.chip == target::esp32s31);
#else
    STATIC_REQUIRE(active.chip != target::unknown);
#endif
    STATIC_REQUIRE_FALSE(active.is_host());
    STATIC_REQUIRE(active.arch != cpu_arch::host);
    STATIC_REQUIRE(active.cycle_counter != cycle_counter_kind::none);
    STATIC_REQUIRE(active.has_esp_timer);
    STATIC_REQUIRE(active.core_count >= 1);
    STATIC_REQUIRE(active.has_pie == (active.simd_alignment == 16));
    STATIC_REQUIRE((!active.pie_core1_only || (active.has_pie && active.chip == target::esp32s31)));
}
