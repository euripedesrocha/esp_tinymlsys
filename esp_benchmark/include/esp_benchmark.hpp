// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <ranges>
#include <ratio>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "esp_platform_cpp/target.hpp"
#include "sdkconfig.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#include "esp_cpu.h"
#include "esp_timer.h"
#include "soc/soc_caps.h"
#pragma GCC diagnostic pop

namespace esp::benchmark {

using sample_count = std::uint64_t;
using instruction_count = std::uint64_t;

namespace detail {

[[nodiscard]] bool is_single_core_context() noexcept;
[[nodiscard]] int current_core_id() noexcept;

[[nodiscard]] inline std::int64_t read_esp_timer_us() noexcept {
    if constexpr (platform::active.has_esp_timer) {
        return esp_timer_get_time();
    } else {
        return 0;
    }
}

template <platform::capabilities Caps = platform::active>
[[nodiscard]] inline auto read_cpu_cycle() noexcept {
    if constexpr (Caps.cycle_counter == platform::cycle_counter_kind::riscv_zicntr_64) {
        if constexpr (platform::active.cycle_counter ==
                      platform::cycle_counter_kind::riscv_zicntr_64) {
            std::uint32_t high = 0;
            std::uint32_t low = 0;
            std::uint32_t check = 0;
            asm volatile("1:\n\t"
                         "rdcycleh %0\n\t"
                         "rdcycle  %1\n\t"
                         "rdcycleh %2\n\t"
                         "bne %0, %2, 1b"
                         : "=r"(high), "=r"(low), "=r"(check));
            return (static_cast<std::uint64_t>(high) << 32U) | static_cast<std::uint64_t>(low);
        } else {
            return std::uint64_t{0};
        }
    } else {
        if constexpr (platform::active.cycle_counter ==
                      platform::cycle_counter_kind::cpu_cycle_32) {
            return static_cast<std::uint32_t>(esp_cpu_get_cycle_count());
        } else {
            return std::uint32_t{0};
        }
    }
}

[[nodiscard]] inline std::uint64_t read_riscv_instret64() noexcept {
    if constexpr (platform::active.cycle_counter == platform::cycle_counter_kind::riscv_zicntr_64) {
        std::uint32_t high = 0;
        std::uint32_t low = 0;
        std::uint32_t check = 0;
        asm volatile("1:\n\t"
                     "rdinstreth %0\n\t"
                     "rdinstret  %1\n\t"
                     "rdinstreth %2\n\t"
                     "bne %0, %2, 1b"
                     : "=r"(high), "=r"(low), "=r"(check));
        return (static_cast<std::uint64_t>(high) << 32U) | static_cast<std::uint64_t>(low);
    } else {
        return 0;
    }
}

[[nodiscard]] inline double percentile_from_sorted(std::span<const sample_count> ordered_samples,
                                                   double percentile)
    pre(std::isfinite(percentile) && percentile >= 0.0 && percentile <= 100.0) {
    if (ordered_samples.empty()) {
        return 0.0;
    }

    const double scaled_index =
        (percentile / 100.0) * static_cast<double>(ordered_samples.size() - 1);
    const auto lower_index = static_cast<std::size_t>(std::floor(scaled_index));
    const auto upper_index = static_cast<std::size_t>(std::ceil(scaled_index));
    if (lower_index == upper_index) {
        return static_cast<double>(ordered_samples[lower_index]);
    }

    const double fraction = scaled_index - static_cast<double>(lower_index);
    const double lower = static_cast<double>(ordered_samples[lower_index]);
    const double upper = static_cast<double>(ordered_samples[upper_index]);
    return std::lerp(lower, upper, fraction);
}

template <class T>
concept counter_rep =
    std::integral<T> && std::same_as<T, std::remove_cv_t<T>> && !std::same_as<T, bool> &&
    !std::same_as<T, char> && !std::same_as<T, signed char> && !std::same_as<T, unsigned char> &&
    !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> && !std::same_as<T, char16_t> &&
    !std::same_as<T, char32_t>;

} // namespace detail

/**
 * @brief Structural compile-time unit label for `counter_duration`.
 */
template <std::size_t N> struct unit_symbol {
    char data[N]{};

    consteval unit_symbol(const char (&str)[N]) {
        if (str[N - 1] != '\0') {
            throw std::invalid_argument("unit_symbol must be a NUL-terminated string literal");
        }
        std::ranges::copy(str, data);
    }

    [[nodiscard]] constexpr std::string_view view() const noexcept { return {data, N - 1}; }
};

/**
 * @brief Strongly typed hardware event count mirroring `std::chrono::duration`.
 *
 * Formats as `<count><Unit>` for `"{}"` and `<Unit>` for `"{:%q}"`.
 */
template <unit_symbol Unit, detail::counter_rep Rep = sample_count> class counter_duration {
public:
    using rep = Rep;
    static constexpr std::string_view unit = Unit.view();

    constexpr counter_duration() noexcept = default;
    explicit constexpr counter_duration(rep count) noexcept : count_(count) {}

    template <detail::counter_rep OtherRep>
        requires(!std::same_as<OtherRep, Rep> &&
                 std::unsigned_integral<OtherRep> == std::unsigned_integral<Rep> &&
                 sizeof(OtherRep) <= sizeof(Rep))
    constexpr counter_duration(counter_duration<Unit, OtherRep> other) noexcept
        : count_(static_cast<rep>(other.count())) {}

    [[nodiscard]] constexpr rep count() const noexcept { return count_; }
    [[nodiscard]] static constexpr counter_duration zero() noexcept { return counter_duration{0}; }
    [[nodiscard]] static constexpr counter_duration min() noexcept {
        return counter_duration{std::numeric_limits<rep>::min()};
    }
    [[nodiscard]] static constexpr counter_duration max() noexcept {
        return counter_duration{std::numeric_limits<rep>::max()};
    }

    friend constexpr bool operator==(counter_duration, counter_duration) noexcept = default;
    friend constexpr auto operator<=>(counter_duration, counter_duration) noexcept = default;

    constexpr counter_duration& operator+=(counter_duration rhs) noexcept {
        count_ = static_cast<rep>(count_ + rhs.count_);
        return *this;
    }

    constexpr counter_duration& operator-=(counter_duration rhs) noexcept {
        count_ = static_cast<rep>(count_ - rhs.count_);
        return *this;
    }

    [[nodiscard]] friend constexpr counter_duration operator+(counter_duration lhs,
                                                              counter_duration rhs) noexcept {
        return counter_duration{static_cast<rep>(lhs.count_ + rhs.count_)};
    }

    [[nodiscard]] friend constexpr counter_duration operator-(counter_duration lhs,
                                                              counter_duration rhs) noexcept {
        return counter_duration{static_cast<rep>(lhs.count_ - rhs.count_)};
    }

private:
    rep count_{0};
};

using cycles = counter_duration<"cyc">;
using instructions = counter_duration<"inst">;

/**
 * @brief Counter clock timestamp mirroring `std::chrono::time_point`.
 */
template <class Clock, class Duration = Clock::duration> class counter_time_point {
public:
    using clock = Clock;
    using duration = Duration;
    using rep = duration::rep;

    constexpr counter_time_point() noexcept = default;
    explicit constexpr counter_time_point(duration since_epoch) noexcept
        : since_epoch_(since_epoch) {}

    [[nodiscard]] constexpr duration time_since_epoch() const noexcept { return since_epoch_; }

    friend constexpr bool operator==(counter_time_point, counter_time_point) noexcept = default;
    friend constexpr auto operator<=>(counter_time_point, counter_time_point) noexcept = default;

    constexpr counter_time_point& operator+=(duration delta) noexcept {
        since_epoch_ += delta;
        return *this;
    }

    constexpr counter_time_point& operator-=(duration delta) noexcept {
        since_epoch_ -= delta;
        return *this;
    }

    [[nodiscard]] friend constexpr duration operator-(counter_time_point end,
                                                      counter_time_point start) noexcept {
        return end.since_epoch_ - start.since_epoch_;
    }

    [[nodiscard]] friend constexpr counter_time_point operator+(counter_time_point point,
                                                                duration delta) noexcept {
        return counter_time_point{point.since_epoch_ + delta};
    }

    [[nodiscard]] friend constexpr counter_time_point operator+(duration delta,
                                                                counter_time_point point) noexcept {
        return counter_time_point{point.since_epoch_ + delta};
    }

    [[nodiscard]] friend constexpr counter_time_point operator-(counter_time_point point,
                                                                duration delta) noexcept {
        return counter_time_point{point.since_epoch_ - delta};
    }

private:
    duration since_epoch_{};
};

/**
 * @brief Combined primary and retired-instruction measurement returned by a paired clock.
 */
template <class Elapsed, class Retired = instructions> struct paired_measurement {
    using elapsed_type = Elapsed;
    using retired_type = Retired;

    Elapsed elapsed{};
    Retired retired{};

    [[nodiscard]] constexpr double instructions_per_cycle() const noexcept
        requires(requires {
            Elapsed::unit;
            Retired::unit;
        } && Elapsed::unit == "cyc" && Retired::unit == "inst")
    {
        const auto elapsed_ticks = elapsed.count();
        if (elapsed_ticks <= 0) {
            return 0.0;
        }
        return static_cast<double>(retired.count()) / static_cast<double>(elapsed_ticks);
    }

    friend constexpr bool operator==(const paired_measurement&,
                                     const paired_measurement&) = default;
    friend constexpr auto operator<=>(const paired_measurement&,
                                      const paired_measurement&) = default;
};

namespace detail {

template <class T> inline constexpr bool is_paired_measurement = false;

template <class Elapsed, class Retired>
inline constexpr bool is_paired_measurement<paired_measurement<Elapsed, Retired>> = true;

} // namespace detail

/**
 * @brief Strategy for timing measured iterations in `run()`.
 */
enum class timing_mode : std::uint8_t {
    sample,
    batch,
};

/**
 * @brief Iteration counts and timing mode for `run()`.
 */
struct config {
    std::size_t warmup_iterations = 100;
    std::size_t measured_iterations = 1000;
    timing_mode mode = timing_mode::sample;
};

/**
 * @brief Aggregate unit and optional instruction statistics for one benchmark workload.
 */
struct result {
    std::string unit{};
    std::size_t warmup_iterations = 0;
    std::size_t measured_iterations = 0;
    sample_count total = 0;
    sample_count min = 0;
    sample_count max = 0;
    instruction_count total_instructions = 0;
    bool has_instructions = false;
    std::vector<sample_count> samples{};

    [[nodiscard]] bool has_samples() const noexcept { return !samples.empty(); }

    [[nodiscard]] double average() const noexcept {
        if (measured_iterations == 0) {
            return 0.0;
        }

        return static_cast<double>(total) / static_cast<double>(measured_iterations);
    }

    [[nodiscard]] double average_instructions() const noexcept {
        if (!has_instructions || measured_iterations == 0) {
            return 0.0;
        }

        return static_cast<double>(total_instructions) / static_cast<double>(measured_iterations);
    }

    [[nodiscard]] double instructions_per_cycle() const noexcept {
        if (!has_instructions || total == 0 || unit != "cyc") {
            return 0.0;
        }

        return static_cast<double>(total_instructions) / static_cast<double>(total);
    }

    [[nodiscard]] double standard_deviation() const noexcept {
        if (samples.size() < 2) {
            return 0.0;
        }

        double mean = 0.0;
        double squared_delta_sum = 0.0;
        std::size_t count = 0;
        for (const auto sample : samples) {
            ++count;
            const double value = static_cast<double>(sample);
            const double delta = value - mean;
            mean += delta / static_cast<double>(count);
            const double delta2 = value - mean;
            squared_delta_sum += delta * delta2;
        }

        return std::sqrt(squared_delta_sum / static_cast<double>(samples.size() - 1));
    }

    struct sample_summary {
        double standard_deviation;
        double median;
        double p95;
    };

    [[nodiscard]] sample_summary summary() const {
        auto ordered = samples;
        std::ranges::sort(ordered);
        return {standard_deviation(), detail::percentile_from_sorted(ordered, 50.0),
                detail::percentile_from_sorted(ordered, 95.0)};
    }

    [[nodiscard]] double percentile(double pct) const
        pre(std::isfinite(pct) && pct >= 0.0 && pct <= 100.0) {
        if (samples.empty()) {
            return 0.0;
        }

        auto working = samples;
        const double scaled_index = (pct / 100.0) * static_cast<double>(working.size() - 1);
        const auto lower_index = static_cast<std::size_t>(std::floor(scaled_index));
        const auto upper_index = static_cast<std::size_t>(std::ceil(scaled_index));
        const auto lower_it = working.begin() + static_cast<std::ptrdiff_t>(lower_index);
        std::ranges::nth_element(working, lower_it);
        if (lower_index == upper_index) {
            return static_cast<double>(*lower_it);
        }

        const auto upper_it = std::ranges::min_element(lower_it + 1, working.end());
        const double fraction = scaled_index - static_cast<double>(lower_index);
        return std::lerp(static_cast<double>(*lower_it), static_cast<double>(*upper_it), fraction);
    }

    [[nodiscard]] double median() const { return percentile(50.0); }

    [[nodiscard]] double p95() const { return percentile(95.0); }
};

/**
 * @brief Reporting row that attaches a display name to a measurement.
 */
struct entry {
    std::string_view name;
    result measurement;
};

/**
 * @brief Lightweight view over benchmark rows for `std::format` / `std::println`.
 */
struct table {
    std::span<const entry> rows;
    std::string_view baseline_name{};
};

namespace detail {

[[nodiscard]] std::string format_table(const table& view);

} // namespace detail

/**
 * @brief Concept satisfied by typed scalar measurement quantities (including
 * `std::chrono::duration`).
 */
template <class Value>
concept measurement_value = std::default_initializable<Value> && std::totally_ordered<Value> &&
                            requires(const Value& value) {
                                { value.count() } -> std::integral;
                                { Value::zero() } -> std::same_as<Value>;
                                { Value::max() } -> std::same_as<Value>;
                            } && std::formattable<Value, char>;

/**
 * @brief Concept satisfied by either a scalar `measurement_value` or a `paired_measurement`.
 */
template <class Value>
concept clock_measurement =
    measurement_value<Value> || (detail::is_paired_measurement<std::remove_cvref_t<Value>> &&
                                 measurement_value<typename Value::elapsed_type> &&
                                 measurement_value<typename Value::retired_type>);

/**
 * @brief Concept satisfied by any `std::chrono` clock or custom clock exposing `now()` and
 * `operator-`.
 */
template <class Clock>
concept benchmark_clock = requires {
    { Clock::now() };
    { Clock::now() - Clock::now() } -> clock_measurement;
};

/**
 * @brief Refinement for clocks returning a `paired_measurement` (e.g. cycles + retired
 * instructions).
 */
template <class Clock>
concept paired_benchmark_clock =
    benchmark_clock<Clock> &&
    detail::is_paired_measurement<std::remove_cvref_t<decltype(Clock::now() - Clock::now())>>;

/**
 * @brief Opt-in hardware constraint indicating that `Clock` reads per-core counters.
 *
 * Defaults to `false` for all `std::chrono` clocks and cross-core clocks.
 */
template <class Clock> inline constexpr bool requires_single_core = false;

/**
 * @brief Composes a primary scalar clock and a secondary scalar clock into one paired measurement.
 */
template <class Primary, class Secondary> struct paired_clock {
    using duration = paired_measurement<typename Primary::duration, typename Secondary::duration>;
    static constexpr bool is_steady = Primary::is_steady && Secondary::is_steady;

    struct time_point {
        Primary::time_point primary;
        Secondary::time_point secondary;

        friend constexpr bool operator==(const time_point&, const time_point&) = default;

        [[nodiscard]] friend constexpr auto
        operator-(const time_point& end,
                  const time_point& start) noexcept(noexcept(end.primary - start.primary) &&
                                                    noexcept(end.secondary - start.secondary)) {
            return paired_measurement{end.primary - start.primary, end.secondary - start.secondary};
        }
    };

    [[nodiscard]] static time_point now() noexcept(noexcept(Primary::now()) &&
                                                   noexcept(Secondary::now()))
        requires(benchmark_clock<Primary> && !paired_benchmark_clock<Primary> &&
                 benchmark_clock<Secondary> && !paired_benchmark_clock<Secondary>)
    {
        const auto primary = Primary::now();
        const auto secondary = Secondary::now();
        return {primary, secondary};
    }
};

template <class Primary, class Secondary>
inline constexpr bool requires_single_core<paired_clock<Primary, Secondary>> =
    requires_single_core<Primary> || requires_single_core<Secondary>;

/**
 * @brief Preferred CPU core for pinned microbenchmarks on the active target.
 *
 * Returns core 1 on dual-core targets whose PIE SIMD coprocessor exists only on core 1
 * (ESP32-S31), avoiding lazy core 0 -> core 1 task migration, and core 0 elsewhere.
 */
template <platform::capabilities Caps = platform::active>
[[nodiscard]] consteval int preferred_core_id() noexcept {
    if constexpr (Caps.pie_core1_only && Caps.is_dual_core()) {
        return 1;
    } else {
        return 0;
    }
}

/**
 * @brief Monotonic wall-clock `std::chrono` clock backed by `esp_timer_get_time()` (microseconds).
 *
 * Safe across multiple cores, ISRs, DMA waits, and CPU sleep (WFI). Available as a
 * `std::chrono` clock when `Caps.has_esp_timer` is true.
 */
template <platform::capabilities Caps = platform::active> struct basic_esp_timer_clock {
    using rep = std::int64_t;
    using period = std::micro;
    using duration = std::chrono::microseconds;
    using time_point = std::chrono::time_point<basic_esp_timer_clock>;
    static constexpr bool is_steady = true;

    [[nodiscard]] static time_point now() noexcept
        requires(Caps.has_esp_timer)
    {
        return time_point{duration{detail::read_esp_timer_us()}};
    }
};

/**
 * @brief Per-core retired-instruction clock (`Zicntr` 64-bit `rdinstret`).
 *
 * Satisfies `benchmark_clock` when `Caps.cycle_counter == riscv_zicntr_64`.
 */
template <platform::capabilities Caps = platform::active> struct basic_instruction_clock {
    using rep = instruction_count;
    using duration = instructions;
    using time_point = counter_time_point<basic_instruction_clock>;
    static constexpr bool is_steady = true;

    [[nodiscard]] static time_point now() noexcept
        requires(Caps.cycle_counter == platform::cycle_counter_kind::riscv_zicntr_64)
    {
        return time_point{duration{detail::read_riscv_instret64()}};
    }
};

template <platform::capabilities Caps>
inline constexpr bool requires_single_core<basic_instruction_clock<Caps>> = true;

/**
 * @brief Per-core CPU cycle clock returning `counter_duration<"cyc", rep>` without paired
 * instruction counts.
 *
 * Uses 64-bit `rdcycle` on RV32 `Zicntr` targets and wrap-safe unsigned 32-bit
 * `esp_cpu_get_cycle_count()` on other ESP targets. Satisfies `benchmark_clock` when
 * `Caps.cycle_counter != none`.
 */
template <platform::capabilities Caps = platform::active> struct basic_raw_cycle_clock {
    using rep = decltype(detail::read_cpu_cycle<Caps>());
    using duration = counter_duration<"cyc", rep>;
    using time_point = counter_time_point<basic_raw_cycle_clock>;
    static constexpr bool is_steady = std::same_as<rep, sample_count>;

    [[nodiscard]] static time_point now() noexcept
        requires(Caps.cycle_counter != platform::cycle_counter_kind::none)
    {
        return time_point{duration{detail::read_cpu_cycle<Caps>()}};
    }
};

template <platform::capabilities Caps>
inline constexpr bool requires_single_core<basic_raw_cycle_clock<Caps>> = true;

/**
 * @brief Per-core CPU cycle clock, automatically paired with `basic_instruction_clock` on `Zicntr`.
 */
template <platform::capabilities Caps = platform::active>
using basic_cycle_clock =
    std::conditional_t<Caps.cycle_counter == platform::cycle_counter_kind::riscv_zicntr_64,
                       paired_clock<basic_raw_cycle_clock<Caps>, basic_instruction_clock<Caps>>,
                       basic_raw_cycle_clock<Caps>>;

using esp_timer_clock = basic_esp_timer_clock<>;
using wall_clock = std::conditional_t<std::chrono::is_clock_v<esp_timer_clock>, esp_timer_clock,
                                      std::chrono::steady_clock>;
using instruction_clock = basic_instruction_clock<>;
using raw_cycle_clock = basic_raw_cycle_clock<>;
using cycle_clock = basic_cycle_clock<>;
using default_clock =
    std::conditional_t<platform::active.cycle_counter != platform::cycle_counter_kind::none,
                       cycle_clock, wall_clock>;

/**
 * @brief Prevents the compiler from reordering memory operations across this point.
 */
inline void clobber_memory() noexcept { asm volatile("" : : : "memory"); }

/**
 * @brief Output sink keeping a computed value observable to prevent dead-code elimination.
 *
 * Operands are read-only inputs; this does not act as a mutation barrier for register-resident
 * inputs.
 */
template <class T> inline void do_not_optimize(const T& value) noexcept {
#ifdef __aarch64__
    if constexpr (std::floating_point<T>) {
        asm volatile("" : : "w,m"(value) : "memory");
        return;
    }
#elif (defined(__x86_64__) || defined(__i386__)) && defined(__SSE2__)
    if constexpr (std::same_as<T, float> || std::same_as<T, double>) {
        asm volatile("" : : "x,m"(value) : "memory");
        return;
    }
#elif defined(__riscv) && defined(__riscv_flen)
    if constexpr (std::floating_point<T> &&
                  sizeof(T) * 8U <= static_cast<std::size_t>(__riscv_flen)) {
        asm volatile("" : : "f,r,m"(value) : "memory");
        return;
    }
#elif defined(__XTENSA__) && defined(SOC_CPU_HAS_FPU) && SOC_CPU_HAS_FPU
    if constexpr (std::same_as<T, float>) {
        asm volatile("" : : "f,r,m"(value) : "memory");
        return;
    }
#endif
    if constexpr (std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(void*)) {
        asm volatile("" : : "r,m"(value) : "memory");
    } else {
        asm volatile("" : : "g"(&value) : "memory");
    }
}

namespace detail {

inline void invoke_workload(std::invocable auto& workload) {
    if constexpr (std::is_void_v<std::invoke_result_t<decltype(workload)>>) {
        std::invoke(workload);
    } else {
        do_not_optimize(std::invoke(workload));
    }
}

[[nodiscard]] constexpr auto clamp_value(const measurement_value auto& value) noexcept(
    noexcept(std::clamp(value, std::remove_cvref_t<decltype(value)>::zero(),
                        std::remove_cvref_t<decltype(value)>::max()))) {
    using value_t = std::remove_cvref_t<decltype(value)>;
    return std::clamp(value, value_t::zero(), value_t::max());
}

[[nodiscard]] constexpr auto clamp_non_negative(const clock_measurement auto& delta) {
    using measurement_t = std::remove_cvref_t<decltype(delta)>;
    if constexpr (is_paired_measurement<measurement_t>) {
        return measurement_t{clamp_value(delta.elapsed), clamp_value(delta.retired)};
    } else {
        return clamp_value(delta);
    }
}

template <benchmark_clock Clock>
[[nodiscard]] inline auto measure_region(std::invocable auto&& workload) {
    clobber_memory();
    const auto start = Clock::now();
    clobber_memory();
    invoke_workload(workload);
    clobber_memory();
    const auto end = Clock::now();
    clobber_memory();
    return clamp_non_negative(end - start);
}

[[nodiscard]] constexpr sample_count
to_sample_count(const measurement_value auto& value) noexcept(noexcept(value.count())) {
    const auto raw = value.count();
    if constexpr (std::unsigned_integral<decltype(raw)>) {
        return static_cast<sample_count>(raw);
    } else {
        return raw > 0 ? static_cast<sample_count>(raw) : sample_count{0};
    }
}

[[nodiscard]] constexpr sample_count elapsed_ticks(const clock_measurement auto& delta) {
    using measurement_t = std::remove_cvref_t<decltype(delta)>;
    if constexpr (is_paired_measurement<measurement_t>) {
        return to_sample_count(delta.elapsed);
    } else {
        return to_sample_count(delta);
    }
}

[[nodiscard]] constexpr instruction_count retired_ticks(const clock_measurement auto& delta) {
    using measurement_t = std::remove_cvref_t<decltype(delta)>;
    if constexpr (is_paired_measurement<measurement_t>) {
        return to_sample_count(delta.retired);
    } else {
        return 0;
    }
}

template <benchmark_clock Clock> [[nodiscard]] std::string unit_label() {
    using measurement_t = std::remove_cvref_t<decltype(Clock::now() - Clock::now())>;
    if constexpr (is_paired_measurement<measurement_t>) {
        return std::format("{:%q}", typename measurement_t::elapsed_type{});
    } else {
        return std::format("{:%q}", measurement_t{});
    }
}

} // namespace detail

/**
 * @brief Invoke a workload `count` times, keeping non-void return values observable.
 */
void repeat(std::size_t count, std::invocable auto&& workload) {
    for (std::size_t i = 0; i < count; ++i) {
        detail::invoke_workload(workload);
    }
}

/**
 * @brief Time one invocation and return the clock's typed measurement directly.
 */
template <benchmark_clock Clock = default_clock>
[[nodiscard]] auto measure(std::invocable auto&& workload) -> decltype(Clock::now() - Clock::now())
    pre(!requires_single_core<Clock> || detail::is_single_core_context()) {
    int start_core = 0;
    if constexpr (requires_single_core<Clock>) {
        start_core = detail::current_core_id();
    }
    const auto delta = detail::measure_region<Clock>(workload);
    if constexpr (requires_single_core<Clock>) {
        contract_assert(detail::current_core_id() == start_core);
    }
    return delta;
}

/**
 * @brief Time each invocation separately or the whole batch as one interval.
 *
 * Each interval must fit within one counter period. Make void workload outputs
 * observable with do_not_optimize() on every invocation.
 */
template <benchmark_clock Clock = default_clock>
[[nodiscard]] result run(config cfg, std::invocable auto&& workload)
    pre(!requires_single_core<Clock> || detail::is_single_core_context()) {
    repeat(cfg.warmup_iterations, workload);
    if (cfg.measured_iterations == 0) {
        return {
            .unit = detail::unit_label<Clock>(),
            .warmup_iterations = cfg.warmup_iterations,
        };
    }

    result measurement{
        .unit = detail::unit_label<Clock>(),
        .warmup_iterations = cfg.warmup_iterations,
        .measured_iterations = cfg.measured_iterations,
        .has_instructions = paired_benchmark_clock<Clock>,
    };

    int start_core = 0;
    if constexpr (requires_single_core<Clock>) {
        start_core = detail::current_core_id();
    }
    if (cfg.mode == timing_mode::sample) {
        measurement.samples.reserve(cfg.measured_iterations);
        measurement.min = std::numeric_limits<sample_count>::max();
        repeat(cfg.measured_iterations, [&] {
            const auto delta = detail::measure_region<Clock>(workload);
            const auto elapsed = detail::elapsed_ticks(delta);
            measurement.total += elapsed;
            measurement.total_instructions += detail::retired_ticks(delta);
            measurement.samples.push_back(elapsed);
            measurement.min = std::min(measurement.min, elapsed);
            measurement.max = std::max(measurement.max, elapsed);
        });
    } else {
        const auto delta =
            detail::measure_region<Clock>([&] { repeat(cfg.measured_iterations, workload); });
        measurement.total = detail::elapsed_ticks(delta);
        measurement.total_instructions = detail::retired_ticks(delta);
    }
    if constexpr (requires_single_core<Clock>) {
        contract_assert(detail::current_core_id() == start_core);
    }
    return measurement;
}

} // namespace esp::benchmark

template <esp::benchmark::unit_symbol Unit, esp::benchmark::detail::counter_rep Rep>
struct std::formatter<esp::benchmark::counter_duration<Unit, Rep>> {
    bool unit_only = false;

    constexpr auto parse(std::format_parse_context& ctx) {
        unit_only = false;
        auto pos = ctx.begin();
        if (pos == ctx.end() || *pos == '}') {
            return pos;
        }
        if (*pos == '%') {
            ++pos;
            if (pos != ctx.end() && *pos == 'q') {
                unit_only = true;
                ++pos;
                if (pos == ctx.end() || *pos == '}') {
                    return pos;
                }
            }
        }
        throw std::format_error("invalid benchmark unit format specifier");
    }

    auto format(esp::benchmark::counter_duration<Unit, Rep> value, auto& ctx) const {
        if (unit_only) {
            return std::format_to(ctx.out(), "{}", Unit.view());
        }
        return std::format_to(ctx.out(), "{}{}", value.count(), Unit.view());
    }
};

template <class Elapsed, class Retired>
    requires(std::formattable<Elapsed, char> && std::formattable<Retired, char>)
struct std::formatter<esp::benchmark::paired_measurement<Elapsed, Retired>> {
    constexpr auto parse(std::format_parse_context& ctx) {
        auto pos = ctx.begin();
        if (pos != ctx.end() && *pos != '}') {
            throw std::format_error(
                "paired_measurement formatter does not accept format specifiers");
        }
        return pos;
    }

    auto format(const esp::benchmark::paired_measurement<Elapsed, Retired>& value,
                auto& ctx) const {
        return std::format_to(ctx.out(), "{} ({})", value.elapsed, value.retired);
    }
};

template <> struct std::formatter<esp::benchmark::table> {
    constexpr auto parse(std::format_parse_context& ctx) {
        auto pos = ctx.begin();
        if (pos != ctx.end() && *pos != '}') {
            throw std::format_error("table formatter does not accept format specifiers");
        }
        return pos;
    }

    auto format(const esp::benchmark::table& view, auto& ctx) const {
        return std::ranges::copy(esp::benchmark::detail::format_table(view), ctx.out()).out;
    }
};
