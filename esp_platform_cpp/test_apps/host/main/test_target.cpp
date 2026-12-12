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

TEST_CASE("Host builds report the host capability profile", "[target]") {
    STATIC_REQUIRE(active.chip == target::host);
    STATIC_REQUIRE(active.is_host());
    STATIC_REQUIRE(active.arch == cpu_arch::host);
    STATIC_REQUIRE(active.cycle_counter == cycle_counter_kind::none);
    STATIC_REQUIRE_FALSE(active.has_esp_timer);
    STATIC_REQUIRE_FALSE(active.has_pie);
    STATIC_REQUIRE(active.simd_alignment == 0);
    STATIC_REQUIRE(active.core_count == 1);
}
