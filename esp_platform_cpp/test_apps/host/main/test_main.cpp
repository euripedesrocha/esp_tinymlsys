// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <contracts>
#include <cstdlib>

#include <catch2/catch_session.hpp>
#include <mimic++_ext/adapters/Catch2.hpp>

void handle_contract_violation(const std::contracts::contract_violation&) noexcept { std::abort(); }
extern "C" void app_main() { std::exit(Catch::Session{}.run()); }
