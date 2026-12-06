// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

namespace esp::execution {

struct set_value_t;
struct set_error_t;
struct set_stopped_t;

template <class... Signatures> struct completion_signatures {};

} // namespace esp::execution
