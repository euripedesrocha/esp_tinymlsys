// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "esp_execution_test/target.hpp"

#if defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX
#include <rapidcheck.h>
#include <rapidcheck/state.h>
#endif

namespace esp_execution_test {

template <class... Commands> struct command_list {};

namespace detail::property {

template <class Target> struct runner {
    static void run_property(const std::string& description, auto&&) { SUCCEED(description); }

    template <class Model, class MakeSut, class... Commands>
    static void run_state_machine(const std::string& description, const Model&, MakeSut&&,
                                  command_list<Commands...>) {
        SUCCEED(description);
    }
};

#if defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX

struct host_property_context {
    template <class T> auto in_range(T lo, T hi) const -> T { return *rc::gen::inRange<T>(lo, hi); }

    auto boolean() const -> bool { return *rc::gen::arbitrary<bool>(); }

    template <class T> auto arbitrary() const -> T { return *rc::gen::arbitrary<T>(); }

    template <class First, class... Rest> auto one_of(First first, Rest... rest) const -> First {
        return *rc::gen::element(std::move(first), std::move(rest)...);
    }

    template <class T>
    auto vector_in_range(std::size_t min_len, std::size_t max_len, T lo, T hi) const
        -> std::vector<T> {
        const auto len = *rc::gen::inRange<std::size_t>(min_len, max_len + 1);
        std::vector<T> out;
        out.reserve(len);
        for (std::size_t i = 0; i < len; ++i) {
            out.push_back(*rc::gen::inRange<T>(lo, hi));
        }
        return out;
    }

    void assume(bool condition) const { RC_PRE(condition); }

    void assert_that(bool condition) const { RC_ASSERT(condition); }
};

template <class Model, class Sut, class Cmd>
struct rc_command_adapter : rc::state::Command<Model, Sut> {
    Cmd command{};

    rc_command_adapter() {
        if constexpr (requires(Cmd& c, host_property_context& prop) { c.generate(prop); }) {
            host_property_context prop{};
            command.generate(prop);
        }
    }

    void checkPreconditions(const Model& model) const override {
        if constexpr (requires(const Cmd& c, const Model& m) { c.precondition(m); }) {
            RC_PRE(command.precondition(model));
        }
    }

    void apply(Model& model) const override { command.apply(model); }

    void run(const Model& model, Sut& sut) const override {
        host_property_context prop{};
        command.run(model, sut, prop);
    }

    void show(std::ostream& os) const override { command.show(os); }
};

inline void report_rapidcheck_result(const std::string& description,
                                     const rc::detail::TestResult& result) {
    if (result.template is<rc::detail::SuccessResult>()) {
        SUCCEED(description);
        return;
    }
    std::ostringstream out;
    rc::detail::printResultMessage(result, out);
    INFO(description << "\n" << out.str());
    FAIL("RapidCheck property failed");
}

template <> struct runner<host_target> {
    static void run_property(const std::string& description, auto&& property_fn) {
        const auto result = rc::detail::checkTestable([&]() {
            host_property_context prop{};
            property_fn(prop);
        });
        report_rapidcheck_result(description, result);
    }

    template <class Model, class MakeSut, class... Commands>
    static void run_state_machine(const std::string& description, const Model& initial,
                                  MakeSut&& make_sut, command_list<Commands...>) {
        const auto result = rc::detail::checkTestable([&]() {
            auto sut = make_sut();
            using sut_type = decltype(sut);
            rc::state::check(initial, sut,
                             rc::state::gen::execOneOfWithArgs<
                                 rc_command_adapter<Model, sut_type, Commands>...>());
        });
        report_rapidcheck_result(description, result);
    }
};

#endif

} // namespace detail::property

// Dispatches via the current_target type: executes full RapidCheck PBT on host_target
// and compiles to a zero-overhead no-op on embedded_target (no RapidCheck or RTTI needed).
template <class Target = current_target>
void check_property(const std::string& description, auto&& property_fn) {
    detail::property::runner<Target>::run_property(
        description, std::forward<decltype(property_fn)>(property_fn));
}

template <class Target = current_target, class Model, class MakeSut, class... Commands>
void check_state_machine(const std::string& description, const Model& initial, MakeSut&& make_sut,
                         command_list<Commands...> commands = {}) {
    detail::property::runner<Target>::run_state_machine(description, initial,
                                                        std::forward<MakeSut>(make_sut), commands);
}

} // namespace esp_execution_test
