// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <cstdlib>

#include <catch2/catch_session.hpp>
#include <mimic++_ext/adapters/Catch2.hpp>

extern "C" void app_main() { std::exit(Catch::Session{}.run()); }
