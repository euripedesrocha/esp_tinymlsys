// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>

#include "sdkconfig.h"

namespace esp_execution_test {
struct host_target {};
struct embedded_target {};

#if defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX
using current_target = host_target;
#else
using current_target = embedded_target;
#endif

inline constexpr bool is_host_target = std::same_as<current_target, host_target>;

} // namespace esp_execution_test
