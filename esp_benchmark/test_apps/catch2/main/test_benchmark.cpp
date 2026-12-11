// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <ratio>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "esp_benchmark.hpp"

namespace {

using custom_ticks = esp::benchmark::counter_duration<"ticks">;

template <class Tag, class Duration> struct test_clock {
    using rep = typename Duration::rep;
    using duration = Duration;
    using time_point = esp::benchmark::counter_time_point<test_clock>;
    static constexpr bool is_steady = false;
    static inline rep current = 0;
    static inline unsigned reads = 0;

    static time_point now() noexcept {
        ++reads;
        return time_point{duration{current}};
    }
};

template <class Tag, class Rep = std::uint64_t> struct test_chrono_clock {
    using rep = Rep;
    using period = std::micro;
    using duration = std::chrono::duration<rep, period>;
    using time_point = std::chrono::time_point<test_chrono_clock>;
    static constexpr bool is_steady = false;
    static inline rep current = 0;
    static inline unsigned reads = 0;

    static time_point now() noexcept {
        ++reads;
        return time_point{duration{current}};
    }
};

using mock_tick_clock = test_clock<struct tick_tag, custom_ticks>;
using mock_cycle_clock = test_clock<struct cycle_tag, esp::benchmark::cycles>;
using mock_instruction_clock = test_clock<struct inst_tag, esp::benchmark::instructions>;
using mock_paired_cycle_clock =
    esp::benchmark::paired_clock<mock_cycle_clock, mock_instruction_clock>;
using mock_single_core_instruction_clock =
    test_clock<struct single_core_inst_tag, esp::benchmark::instructions>;
using mock_wall_with_single_core_instructions =
    esp::benchmark::paired_clock<mock_tick_clock, mock_single_core_instruction_clock>;

} // namespace

template <>
inline constexpr bool esp::benchmark::requires_single_core<mock_single_core_instruction_clock> =
    true;

namespace {

using Catch::Approx;
using esp::benchmark::counter_duration;
using esp::benchmark::counter_time_point;
using esp::benchmark::cycles;
using esp::benchmark::instructions;
using esp::benchmark::paired_measurement;
using esp::benchmark::timing_mode;

struct unformattable_value {
    int value = 0;
    [[nodiscard]] constexpr int count() const noexcept { return value; }
    [[nodiscard]] static constexpr unformattable_value zero() noexcept { return {}; }
    [[nodiscard]] static constexpr unformattable_value max() noexcept {
        return {std::numeric_limits<int>::max()};
    }
    friend constexpr bool operator==(unformattable_value, unformattable_value) noexcept = default;
    friend constexpr auto operator<=>(unformattable_value, unformattable_value) noexcept = default;
};

TEST_CASE("counter_duration, counter_time_point, and paired_measurement semantics and formatting",
          "[benchmark]") {
    cycles c{42};
    c += cycles{8};
    REQUIRE(c == cycles{50});
    c -= cycles{8};
    REQUIRE(c == cycles{42});
    REQUIRE((cycles{10} + cycles{5}) == cycles{15});
    REQUIRE((cycles{10} - cycles{4}) == cycles{6});
    REQUIRE(cycles{10} < cycles{20});
    REQUIRE(cycles{20} > cycles{10});
    REQUIRE(cycles::zero() == cycles{0});
    REQUIRE(cycles::min() == cycles{0});
    REQUIRE(cycles::max().count() == std::numeric_limits<cycles::rep>::max());

    using signed_i32 = counter_duration<"delta", std::int32_t>;
    using signed_i64 = counter_duration<"delta", std::int64_t>;
    REQUIRE(signed_i32::min().count() == std::numeric_limits<std::int32_t>::min());
    const signed_i64 widened_signed = signed_i32{-5};
    REQUIRE(widened_signed.count() == -5);

    STATIC_REQUIRE_FALSE(std::convertible_to<esp::benchmark::sample_count, cycles>);
    STATIC_REQUIRE_FALSE(std::convertible_to<cycles, instructions>);
    STATIC_REQUIRE_FALSE(std::convertible_to<signed_i32, counter_duration<"delta", std::uint64_t>>);
    STATIC_REQUIRE_FALSE(std::convertible_to<counter_duration<"delta", std::uint32_t>, signed_i64>);
    constexpr auto valid_counter_rep = []<typename Rep>(std::type_identity<Rep>) {
        return requires { typename counter_duration<"bad", Rep>; };
    };
    STATIC_REQUIRE_FALSE(valid_counter_rep(std::type_identity<bool>{}));
    STATIC_REQUIRE_FALSE(valid_counter_rep(std::type_identity<char>{}));
    STATIC_REQUIRE_FALSE(valid_counter_rep(std::type_identity<const std::uint64_t>{}));

    // counter_time_point arithmetic and ordering.
    using tp = counter_time_point<mock_cycle_clock>;
    tp t0{cycles{10}};
    REQUIRE(t0.time_since_epoch() == cycles{10});
    REQUIRE((t0 + cycles{5}) == tp{cycles{15}});
    REQUIRE((cycles{5} + t0) == tp{cycles{15}});
    REQUIRE((tp{cycles{15}} - cycles{5}) == t0);
    t0 += cycles{7};
    REQUIRE(t0 == tp{cycles{17}});
    t0 -= cycles{2};
    REQUIRE(t0 == tp{cycles{15}});
    REQUIRE(tp{cycles{10}} < t0);

    // Formatting and paired_measurement IPC constraints.
    const paired_measurement<cycles, instructions> paired{cycles{100}, instructions{80}};
    REQUIRE(std::format("{}", c) == "42cyc");
    REQUIRE(std::format("{:%q}", c) == "cyc");
    REQUIRE(std::format("{}", instructions{80}) == "80inst");
    REQUIRE(std::format("{:%q}", instructions{80}) == "inst");
    REQUIRE(std::format("{}", paired) == "100cyc (80inst)");
    REQUIRE(paired.instructions_per_cycle() == Approx(0.8));
    REQUIRE(paired_measurement<cycles, instructions>{cycles{0}, instructions{10}}
                .instructions_per_cycle() == Approx(0.0));

    // Invalid format specifiers must throw std::format_error.
    REQUIRE_THROWS_AS(std::vformat("{:%x}", std::make_format_args(c)), std::format_error);
    REQUIRE_THROWS_AS(std::vformat("{:%qq}", std::make_format_args(c)), std::format_error);
    REQUIRE_THROWS_AS(std::vformat("{:bad}", std::make_format_args(paired)), std::format_error);

    // std::formattable constraint accuracy and non-cycle paired_measurement IPC exclusion.
    STATIC_REQUIRE(std::formattable<cycles, char>);
    STATIC_REQUIRE(std::formattable<paired_measurement<cycles, instructions>, char>);
    STATIC_REQUIRE(std::formattable<esp::benchmark::table, char>);
    STATIC_REQUIRE_FALSE(std::formattable<paired_measurement<cycles, unformattable_value>, char>);
    constexpr auto has_ipc = []<typename M>(std::type_identity<M>) {
        return requires(const M& m) { m.instructions_per_cycle(); };
    };
    STATIC_REQUIRE(has_ipc(std::type_identity<paired_measurement<cycles, instructions>>{}));
    STATIC_REQUIRE_FALSE(
        has_ipc(std::type_identity<paired_measurement<std::chrono::microseconds, instructions>>{}));
}

TEST_CASE("clock concepts, negative rejections, single-core constraints, and platform profiles",
          "[benchmark]") {
    using namespace esp::benchmark;

    STATIC_REQUIRE(benchmark_clock<default_clock>);
    STATIC_REQUIRE(benchmark_clock<wall_clock>);
    STATIC_REQUIRE(std::chrono::is_clock_v<wall_clock>);
    STATIC_REQUIRE(benchmark_clock<std::chrono::steady_clock>);
    STATIC_REQUIRE(benchmark_clock<mock_tick_clock>);
    STATIC_REQUIRE_FALSE(paired_benchmark_clock<mock_tick_clock>);
    STATIC_REQUIRE(paired_benchmark_clock<mock_paired_cycle_clock>);
    STATIC_REQUIRE_FALSE(paired_benchmark_clock<wall_clock>);
    STATIC_REQUIRE_FALSE(paired_benchmark_clock<std::chrono::steady_clock>);

    // Negative concept rejections: raw integers, floating durations, unformattable, nested pairs.
    STATIC_REQUIRE_FALSE(measurement_value<int>);
    STATIC_REQUIRE_FALSE(measurement_value<std::chrono::duration<double>>);
    STATIC_REQUIRE_FALSE(measurement_value<unformattable_value>);
    STATIC_REQUIRE_FALSE(benchmark_clock<int>);
    STATIC_REQUIRE_FALSE(
        benchmark_clock<paired_clock<mock_paired_cycle_clock, mock_instruction_clock>>);

    STATIC_REQUIRE_FALSE(requires_single_core<std::chrono::steady_clock>);
    STATIC_REQUIRE_FALSE(requires_single_core<wall_clock>);
    STATIC_REQUIRE_FALSE(requires_single_core<mock_tick_clock>);
    STATIC_REQUIRE_FALSE(requires_single_core<mock_paired_cycle_clock>);
    STATIC_REQUIRE(requires_single_core<mock_single_core_instruction_clock>);
    STATIC_REQUIRE(requires_single_core<mock_wall_with_single_core_instructions>);

    // Verify all typed platform capability profiles directly at compile time.
    namespace platform = esp::platform;
    constexpr platform::capabilities host_caps{.chip = platform::target::host,
                                               .arch = platform::cpu_arch::host};
    constexpr platform::capabilities esp32s3_caps{
        .chip = platform::target::esp32s3,
        .arch = platform::cpu_arch::xtensa,
        .cycle_counter = platform::cycle_counter_kind::cpu_cycle_32,
        .core_count = 2,
        .simd_alignment = 16,
        .has_esp_timer = true,
        .has_pie = true,
    };
    constexpr platform::capabilities esp32s31_caps{
        .chip = platform::target::esp32s31,
        .arch = platform::cpu_arch::riscv,
        .cycle_counter = platform::cycle_counter_kind::riscv_zicntr_64,
        .core_count = 2,
        .simd_alignment = 16,
        .has_esp_timer = true,
        .has_pie = true,
        .pie_core1_only = true,
    };
    constexpr platform::capabilities esp32s31_unicore_caps{
        .chip = platform::target::esp32s31,
        .arch = platform::cpu_arch::riscv,
        .cycle_counter = platform::cycle_counter_kind::riscv_zicntr_64,
        .core_count = 1,
        .simd_alignment = 16,
        .has_esp_timer = true,
        .has_pie = true,
        .pie_core1_only = true,
    };

    STATIC_REQUIRE(preferred_core_id<host_caps>() == 0);
    STATIC_REQUIRE(preferred_core_id<esp32s3_caps>() == 0);
    STATIC_REQUIRE(preferred_core_id<esp32s31_caps>() == 1);
    STATIC_REQUIRE(preferred_core_id<esp32s31_unicore_caps>() == 0);

    STATIC_REQUIRE_FALSE(benchmark_clock<basic_cycle_clock<host_caps>>);
    STATIC_REQUIRE_FALSE(benchmark_clock<basic_instruction_clock<host_caps>>);
    STATIC_REQUIRE_FALSE(std::chrono::is_clock_v<basic_esp_timer_clock<host_caps>>);

    STATIC_REQUIRE(benchmark_clock<basic_cycle_clock<esp32s3_caps>>);
    STATIC_REQUIRE(requires_single_core<basic_cycle_clock<esp32s3_caps>>);
    STATIC_REQUIRE(noexcept(basic_cycle_clock<esp32s3_caps>::now()));
    STATIC_REQUIRE(std::same_as<basic_cycle_clock<esp32s3_caps>::duration,
                                counter_duration<"cyc", std::uint32_t>>);
    STATIC_REQUIRE(std::convertible_to<basic_cycle_clock<esp32s3_caps>::duration, cycles>);
    STATIC_REQUIRE_FALSE(std::convertible_to<cycles, basic_cycle_clock<esp32s3_caps>::duration>);
    STATIC_REQUIRE_FALSE(basic_cycle_clock<esp32s3_caps>::is_steady);
    STATIC_REQUIRE_FALSE(paired_benchmark_clock<basic_cycle_clock<esp32s3_caps>>);
    STATIC_REQUIRE(std::chrono::is_clock_v<basic_esp_timer_clock<esp32s3_caps>>);
    STATIC_REQUIRE(std::same_as<basic_raw_cycle_clock<esp32s3_caps>::rep, std::uint32_t>);

    STATIC_REQUIRE(benchmark_clock<basic_cycle_clock<esp32s31_caps>>);
    STATIC_REQUIRE(requires_single_core<basic_cycle_clock<esp32s31_caps>>);
    STATIC_REQUIRE(noexcept(basic_cycle_clock<esp32s31_caps>::now()));
    STATIC_REQUIRE(basic_cycle_clock<esp32s31_caps>::is_steady);
    STATIC_REQUIRE(benchmark_clock<basic_instruction_clock<esp32s31_caps>>);
    STATIC_REQUIRE(requires_single_core<basic_instruction_clock<esp32s31_caps>>);
    STATIC_REQUIRE(basic_instruction_clock<esp32s31_caps>::is_steady);
    STATIC_REQUIRE(paired_benchmark_clock<basic_cycle_clock<esp32s31_caps>>);
    STATIC_REQUIRE(std::same_as<basic_cycle_clock<esp32s31_caps>::duration,
                                paired_measurement<cycles, instructions>>);
    STATIC_REQUIRE(std::same_as<basic_raw_cycle_clock<esp32s31_caps>::rep, std::uint64_t>);
}

TEST_CASE("result statistics handle empty, constant, odd, even, and instruction edge cases",
          "[benchmark]") {
    const esp::benchmark::result empty{};
    REQUIRE_FALSE(empty.has_samples());
    REQUIRE(empty.average() == Approx(0.0));
    REQUIRE(empty.standard_deviation() == Approx(0.0));
    REQUIRE(empty.median() == Approx(0.0));
    REQUIRE(empty.p95() == Approx(0.0));
    const auto empty_summary = empty.summary();
    REQUIRE(empty_summary.standard_deviation == Approx(0.0));
    REQUIRE(empty_summary.median == Approx(0.0));
    REQUIRE(empty_summary.p95 == Approx(0.0));

    const esp::benchmark::result single{
        .warmup_iterations = 2,
        .measured_iterations = 1,
        .total = 42,
        .min = 42,
        .max = 42,
        .samples = {42},
    };
    REQUIRE(single.has_samples());
    REQUIRE(single.average() == Approx(42.0));
    REQUIRE(single.standard_deviation() == Approx(0.0));
    REQUIRE(single.median() == Approx(42.0));
    REQUIRE(single.p95() == Approx(42.0));

    const esp::benchmark::result identical{.samples = {25, 25, 25, 25}};
    REQUIRE(identical.standard_deviation() == Approx(0.0));
    REQUIRE(identical.median() == Approx(25.0));

    const esp::benchmark::result even_samples{.samples = {40, 10, 30, 20}};
    REQUIRE(even_samples.median() == Approx(25.0));
    REQUIRE(even_samples.p95() == Approx(38.5));

    const esp::benchmark::result measurement{
        .unit = "cyc",
        .warmup_iterations = 5,
        .measured_iterations = 5,
        .total = 150,
        .min = 10,
        .max = 50,
        .samples = {40, 10, 50, 20, 30},
    };
    REQUIRE(measurement.average() == Approx(30.0));
    REQUIRE_FALSE(measurement.has_instructions);
    REQUIRE(measurement.average_instructions() == Approx(0.0));
    REQUIRE(measurement.instructions_per_cycle() == Approx(0.0));
    // Sample variance of {10,20,30,40,50} is (400+100+0+100+400)/4 = 250 -> stddev = sqrt(250).
    REQUIRE(measurement.standard_deviation() == Approx(15.8113883).margin(1e-5));
    REQUIRE(measurement.percentile(0.0) == Approx(10.0));
    REQUIRE(measurement.median() == Approx(30.0));
    REQUIRE(measurement.p95() == Approx(48.0));
    REQUIRE(measurement.percentile(100.0) == Approx(50.0));
    const auto stats = measurement.summary();
    REQUIRE(stats.median == measurement.median());
    REQUIRE(stats.p95 == measurement.p95());
    REQUIRE(stats.standard_deviation == measurement.standard_deviation());
    REQUIRE(measurement.samples.front() == 40);

    // Standard deviation depends only on samples, even if total/measured_iterations are unset.
    const esp::benchmark::result samples_only{.samples = {40, 10, 50, 20, 30}};
    REQUIRE(samples_only.standard_deviation() == Approx(15.8113883).margin(1e-5));

    // Instruction edge cases: zero total, zero iterations, and non-cycle unit.
    const esp::benchmark::result zero_total_inst{.unit = "cyc",
                                                 .measured_iterations = 0,
                                                 .total = 0,
                                                 .total_instructions = 50,
                                                 .has_instructions = true};
    REQUIRE(zero_total_inst.average_instructions() == Approx(0.0));
    REQUIRE(zero_total_inst.instructions_per_cycle() == Approx(0.0));

    const esp::benchmark::result non_cycle_inst{.unit = "us",
                                                .measured_iterations = 2,
                                                .total = 100,
                                                .total_instructions = 80,
                                                .has_instructions = true};
    REQUIRE(non_cycle_inst.average_instructions() == Approx(40.0));
    REQUIRE(non_cycle_inst.instructions_per_cycle() == Approx(0.0));
}

TEST_CASE("measure returns typed combined and scalar measurements and clamps negative deltas",
          "[benchmark]") {
    mock_cycle_clock::reads = mock_instruction_clock::reads = 0;
    unsigned calls = 0;
    auto workload = [&] {
        mock_cycle_clock::current += 10;
        mock_instruction_clock::current += 7;
        return ++calls;
    };

    esp::benchmark::repeat(0, workload);
    REQUIRE(calls == 0);
    const auto delta = esp::benchmark::measure<mock_paired_cycle_clock>(
        [&] { esp::benchmark::repeat(3, workload); });
    STATIC_REQUIRE(std::same_as<decltype(delta), const paired_measurement<cycles, instructions>>);
    REQUIRE(calls == 3);
    REQUIRE(delta.elapsed == cycles{30});
    REQUIRE(delta.retired == instructions{21});
    REQUIRE(std::format("{}", delta) == "30cyc (21inst)");
    REQUIRE(mock_cycle_clock::reads == 2);
    REQUIRE(mock_instruction_clock::reads == 2);

    const auto wall_delta = esp::benchmark::measure<std::chrono::steady_clock>([] { return 1; });
    STATIC_REQUIRE(std::same_as<decltype(wall_delta), const std::chrono::steady_clock::duration>);
    REQUIRE(wall_delta >= std::chrono::steady_clock::duration::zero());

    using signed_chrono_a = test_chrono_clock<struct signed_us_a, std::int64_t>;
    using signed_chrono_b = test_chrono_clock<struct signed_us_b, std::int64_t>;
    using paired_signed = esp::benchmark::paired_clock<signed_chrono_a, signed_chrono_b>;
    signed_chrono_a::current = 100;
    signed_chrono_b::current = 50;
    const auto clamped =
        esp::benchmark::measure<signed_chrono_a>([] { signed_chrono_a::current -= 50; });
    REQUIRE(clamped == signed_chrono_a::duration::zero());

    const auto paired_clamped = esp::benchmark::measure<paired_signed>([] {
        signed_chrono_a::current -= 20;
        signed_chrono_b::current -= 10;
    });
    REQUIRE(paired_clamped.elapsed == signed_chrono_a::duration::zero());
    REQUIRE(paired_clamped.retired == signed_chrono_b::duration::zero());
}

TEST_CASE("measurement propagates workload exceptions and stops repeating", "[benchmark]") {
    struct failure {};
    unsigned calls = 0;
    auto workload = [&] {
        if (++calls == 2) {
            throw failure{};
        }
    };
    REQUIRE_THROWS_AS((void)esp::benchmark::measure<mock_tick_clock>(
                          [&] { esp::benchmark::repeat(5, workload); }),
                      failure);
    REQUIRE(calls == 2);

    calls = 0;
    REQUIRE_THROWS_AS((void)esp::benchmark::run<mock_tick_clock>({0, 5}, workload), failure);
    REQUIRE(calls == 2);
}

TEST_CASE("run with a custom clock measures exact sample deltas and units", "[benchmark]") {
    mock_tick_clock::current = 0;
    std::size_t step = 0;
    const auto measurement = esp::benchmark::run<mock_tick_clock>(
        {.warmup_iterations = 2, .measured_iterations = 4}, [&] {
            ++step;
            if (step > 2) {
                mock_tick_clock::current += static_cast<std::uint64_t>(step - 2) * 10ULL;
            }
        });

    REQUIRE(measurement.unit == "ticks");
    REQUIRE(measurement.warmup_iterations == 2);
    REQUIRE(measurement.measured_iterations == 4);
    REQUIRE(measurement.samples == std::vector<esp::benchmark::sample_count>{10, 20, 30, 40});
    REQUIRE(measurement.total == 100);
    REQUIRE(measurement.min == 10);
    REQUIRE(measurement.max == 40);
    REQUIRE(measurement.average() == Approx(25.0));
    REQUIRE_FALSE(measurement.has_instructions);
}

TEST_CASE("sample and batch modes agree on totals with different counter read counts",
          "[benchmark]") {
    auto workload = [] {
        mock_cycle_clock::current += 100;
        mock_instruction_clock::current += 80;
    };
    mock_cycle_clock::current = 0;
    mock_instruction_clock::current = 0;
    mock_cycle_clock::reads = mock_instruction_clock::reads = 0;
    esp::benchmark::config cfg{.warmup_iterations = 1, .measured_iterations = 4};
    const auto sampled = esp::benchmark::run<mock_paired_cycle_clock>(cfg, workload);

    REQUIRE(sampled.unit == "cyc");
    REQUIRE(mock_cycle_clock::reads == 8);
    REQUIRE(mock_instruction_clock::reads == 8);
    REQUIRE(sampled.samples.size() == 4);
    REQUIRE(sampled.min == 100);
    REQUIRE(sampled.max == 100);
    REQUIRE(sampled.has_instructions);
    REQUIRE(sampled.total == 400);
    REQUIRE(sampled.total_instructions == 320);
    REQUIRE(sampled.average_instructions() == Approx(80.0));
    REQUIRE(sampled.instructions_per_cycle() == Approx(0.8));

    mock_cycle_clock::current = 0;
    mock_instruction_clock::current = 0;
    mock_cycle_clock::reads = mock_instruction_clock::reads = 0;
    cfg.mode = timing_mode::batch;
    const auto batched = esp::benchmark::run<mock_paired_cycle_clock>(cfg, workload);

    REQUIRE_FALSE(batched.has_samples());
    REQUIRE(batched.min == 0);
    REQUIRE(batched.max == 0);
    REQUIRE(batched.standard_deviation() == Approx(0.0));
    REQUIRE(mock_cycle_clock::reads == 2);
    REQUIRE(mock_instruction_clock::reads == 2);
    REQUIRE(batched.average() == sampled.average());
    REQUIRE(batched.average_instructions() == sampled.average_instructions());
    REQUIRE(batched.has_instructions);
    REQUIRE(batched.total == sampled.total);
    REQUIRE(batched.total_instructions == sampled.total_instructions);
    REQUIRE(batched.instructions_per_cycle() == sampled.instructions_per_cycle());
}

TEST_CASE("run executes sample and batch modes with default, wall, and steady clocks",
          "[benchmark]") {
    std::size_t calls = 0;
    const auto measurement =
        esp::benchmark::run({.warmup_iterations = 4, .measured_iterations = 12}, [&] {
            ++calls;
            return calls * 3U;
        });

    REQUIRE(calls == 16);
    REQUIRE_FALSE(measurement.unit.empty());
    REQUIRE(measurement.has_samples());
    REQUIRE(measurement.samples.size() == 12);
    REQUIRE(measurement.max >= measurement.min);
    REQUIRE(measurement.median() >= static_cast<double>(measurement.min));
    REQUIRE(measurement.p95() >= measurement.median());
    REQUIRE(static_cast<double>(measurement.max) >= measurement.p95());
    if constexpr (esp::benchmark::paired_benchmark_clock<esp::benchmark::default_clock>) {
        REQUIRE(measurement.has_instructions);
        REQUIRE(measurement.total_instructions > 0);
        REQUIRE(measurement.instructions_per_cycle() > 0.0);
    } else {
        REQUIRE_FALSE(measurement.has_instructions);
    }

    std::size_t batch_calls = 0;
    const auto batch = esp::benchmark::run(
        {.warmup_iterations = 2, .measured_iterations = 10, .mode = timing_mode::batch},
        [&] { esp::benchmark::do_not_optimize(++batch_calls); });
    REQUIRE(batch_calls == 12);
    REQUIRE_FALSE(batch.has_samples());
    if constexpr (esp::benchmark::paired_benchmark_clock<esp::benchmark::default_clock>) {
        REQUIRE(batch.has_instructions);
        REQUIRE(batch.total_instructions > 0);
    } else {
        REQUIRE_FALSE(batch.has_instructions);
    }

    std::size_t wall_calls = 0;
    const auto wall_measurement = esp::benchmark::run<esp::benchmark::wall_clock>(
        {.warmup_iterations = 1, .measured_iterations = 4}, [&] { ++wall_calls; });
    REQUIRE(wall_calls == 5);
    REQUIRE(wall_measurement.samples.size() == 4);
    REQUIRE((wall_measurement.unit == "us" || wall_measurement.unit == "ns"));
    REQUIRE_FALSE(wall_measurement.has_instructions);

    std::size_t steady_calls = 0;
    const auto steady_measurement = esp::benchmark::run<std::chrono::steady_clock>(
        {.warmup_iterations = 1, .measured_iterations = 3}, [&] { ++steady_calls; });
    REQUIRE(steady_calls == 4);
    REQUIRE(steady_measurement.samples.size() == 3);
    REQUIRE_FALSE(steady_measurement.unit.empty());
}

TEST_CASE("std::formatter formats benchmark tables with custom units, ratios, and edge cases",
          "[benchmark]") {
    mock_tick_clock::current = 0;
    const esp::benchmark::config cfg{.warmup_iterations = 1, .measured_iterations = 3};
    std::vector<esp::benchmark::entry> rows{
        {
            .name = "fast",
            .measurement = esp::benchmark::run<mock_tick_clock>(
                {1, 3, timing_mode::batch}, [&] { mock_tick_clock::current += 10; }),
        },
        {
            .name = "slow",
            .measurement =
                esp::benchmark::run<mock_tick_clock>(cfg, [&] { mock_tick_clock::current += 30; }),
        },
        {
            .name = "zero",
            .measurement = esp::benchmark::run<mock_tick_clock>(cfg, [] {}),
        },
    };

    const auto rendered = std::format("{}", esp::benchmark::table{rows, "fast"});
    const auto header_end = rendered.find('\n');
    REQUIRE(header_end != std::string::npos);
    const auto separator_end = rendered.find('\n', header_end + 1);
    REQUIRE(separator_end != std::string::npos);
    REQUIRE(header_end == separator_end - header_end - 1);
    REQUIRE(rendered.contains("total ticks"));
    REQUIRE(rendered.contains("avg ticks"));
    REQUIRE(rendered.contains("stddev ticks"));
    REQUIRE(rendered.contains("1.00x"));
    REQUIRE(rendered.contains("3.00x"));
    REQUIRE(rendered.contains("0.00x"));

    const auto fast_row_start = rendered.find("\nfast");
    REQUIRE(fast_row_start != std::string::npos);
    const auto fast_row_end = rendered.find('\n', fast_row_start + 1);
    const auto fast_row =
        std::string_view{rendered}.substr(fast_row_start + 1, fast_row_end - fast_row_start - 1);
    REQUIRE(fast_row.size() == header_end);
    REQUIRE(fast_row.contains("           -          -          -          -          -"));

    // Empty baseline, missing baseline, and zero-average baseline all render "-" for rel.
    for (const auto& base :
         {std::string_view{}, std::string_view{"nonexistent"}, std::string_view{"zero"}}) {
        const auto no_ratio = std::format("{}", esp::benchmark::table{rows, base});
        REQUIRE_FALSE(no_ratio.contains("1.00x"));
        REQUIRE_FALSE(no_ratio.contains("3.00x"));
    }

    // Cycle-based instruction row reports avg inst + IPC; non-cycle instruction row prints "-" IPC.
    mock_cycle_clock::current = 0;
    mock_instruction_clock::current = 0;
    const std::vector<esp::benchmark::entry> inst_rows{
        {
            .name = "kernel",
            .measurement = esp::benchmark::run<mock_paired_cycle_clock>(
                {.warmup_iterations = 0, .measured_iterations = 2},
                [] {
                    mock_cycle_clock::current += 100;
                    mock_instruction_clock::current += 80;
                }),
        },
        {
            .name = "plain",
            .measurement = esp::benchmark::run<mock_cycle_clock>(
                {.warmup_iterations = 0, .measured_iterations = 2},
                [] { mock_cycle_clock::current += 50; }),
        },
    };
    const auto inst_rendered = std::format("{}", esp::benchmark::table{inst_rows, "kernel"});
    REQUIRE(inst_rendered.contains("       80.00    0.80"));
    REQUIRE(inst_rendered.contains("           -       -"));

    const std::vector<esp::benchmark::entry> non_cycle_inst_rows{
        {
            .name = "wall_inst",
            .measurement = {.unit = "cycles",
                            .measured_iterations = 2,
                            .total = 100,
                            .total_instructions = 80,
                            .has_instructions = true},
        },
    };
    const auto long_unit_rendered =
        std::format("{}", esp::benchmark::table{non_cycle_inst_rows, "wall_inst"});
    const auto long_hdr_end = long_unit_rendered.find('\n');
    const auto long_sep_end = long_unit_rendered.find('\n', long_hdr_end + 1);
    REQUIRE(long_hdr_end == long_sep_end - long_hdr_end - 1);
    REQUIRE(long_unit_rendered.contains("stddev cycles"));
    REQUIRE(long_unit_rendered.contains("       40.00       -"));

    // Empty unit omits trailing spaces in column headers.
    const std::vector<esp::benchmark::entry> unitless_rows{
        {.name = "raw", .measurement = {.unit = "", .measured_iterations = 1, .total = 5}},
    };
    const auto unitless = std::format("{}", esp::benchmark::table{unitless_rows});
    REQUIRE(unitless.contains("iters          total          avg      rel"));

    rows.back().measurement.unit = "us";
    REQUIRE_THROWS_AS(std::format("{}", esp::benchmark::table{rows, "fast"}), std::format_error);

    const auto empty_rendered = std::format("{}", esp::benchmark::table{{}});
    REQUIRE(empty_rendered.empty());
}

TEST_CASE("native 32-bit deltas survive rollover and accumulate into 64 bits", "[benchmark]") {
    using cycles32_t = counter_duration<"cyc", std::uint32_t>;
    using counter_clock = test_clock<struct cycles32, cycles32_t>;
    counter_clock::current = 0xfffffff0U;
    const auto delta =
        esp::benchmark::measure<counter_clock>([] { counter_clock::current += 32U; });
    STATIC_REQUIRE(std::same_as<decltype(delta), const cycles32_t>);
    REQUIRE(delta == cycles{32});
    REQUIRE(cycles{32} == delta);
    const cycles widened = delta;
    REQUIRE(widened == cycles{32});
    counter_clock::current = 0xfffffff0U;
    const auto batch = esp::benchmark::run<counter_clock>({0, 2, timing_mode::batch},
                                                          [] { counter_clock::current += 16U; });
    REQUIRE(batch.total == 32);
    const auto sampled =
        esp::benchmark::run<counter_clock>({0, 2}, [] { counter_clock::current += 0x80000000U; });
    REQUIRE(sampled.total == 0x100000000ULL);
    REQUIRE(sampled.min == 0x80000000U);

    using chrono32 = test_chrono_clock<struct us32, std::uint32_t>;
    chrono32::current = 0xfffffff0U;
    const auto chrono_delta = esp::benchmark::measure<chrono32>([] { chrono32::current += 32U; });
    REQUIRE(chrono_delta == chrono32::duration{32U});
}

TEST_CASE("zero measured iterations warm up without reading counters", "[benchmark]") {
    mock_cycle_clock::reads = mock_instruction_clock::reads = 0;
    unsigned calls = 0;
    const auto sampled_zero = esp::benchmark::run<mock_paired_cycle_clock>(
        {3, 0, timing_mode::sample}, [&] { return ++calls; });
    REQUIRE(calls == 3);
    REQUIRE(mock_cycle_clock::reads == 0);
    REQUIRE(mock_instruction_clock::reads == 0);
    REQUIRE(sampled_zero.unit == "cyc");
    REQUIRE_FALSE(sampled_zero.has_samples());
    REQUIRE_FALSE(sampled_zero.has_instructions);
    REQUIRE(sampled_zero.total == 0);
    REQUIRE(sampled_zero.min == 0);
    REQUIRE(sampled_zero.max == 0);
    REQUIRE(sampled_zero.average() == Approx(0.0));
    REQUIRE(sampled_zero.total_instructions == 0);

    calls = 0;
    const auto batch_zero = esp::benchmark::run<mock_paired_cycle_clock>({2, 0, timing_mode::batch},
                                                                         [&] { return ++calls; });
    REQUIRE(calls == 2);
    REQUIRE(mock_cycle_clock::reads == 0);
    REQUIRE(mock_instruction_clock::reads == 0);
    REQUIRE_FALSE(batch_zero.has_instructions);
}

unsigned tick_once() {
    mock_tick_clock::current += 2;
    return 2;
}

TEST_CASE("non-copyable lvalues, temporaries, const callables, and free functions run cleanly",
          "[benchmark]") {
    struct workload {
        workload() = default;
        workload(const workload&) = delete;
        unsigned n = 0;
        unsigned operator()() {
            mock_tick_clock::current += ++n;
            return n;
        }
    };
    REQUIRE(esp::benchmark::measure<mock_tick_clock>(workload{}) == custom_ticks{1});
    mock_tick_clock::current = 0;
    esp::benchmark::repeat(3, workload{});
    REQUIRE(mock_tick_clock::current == 6);
    REQUIRE(esp::benchmark::run<mock_tick_clock>({1, 2}, workload{}).total == 5);
    REQUIRE(esp::benchmark::run<mock_tick_clock>({1, 2, timing_mode::batch}, workload{}).total ==
            5);

    // Non-copyable lvalue mutates in-place across warmup + measured iterations.
    workload persistent{};
    const auto lvalue_res = esp::benchmark::run<mock_tick_clock>({1, 3}, persistent);
    REQUIRE(persistent.n == 4);
    REQUIRE(lvalue_res.samples == std::vector<esp::benchmark::sample_count>{2, 3, 4});

    const auto const_fn = [] {
        mock_tick_clock::current += 3;
        return 3;
    };
    REQUIRE(esp::benchmark::measure<mock_tick_clock>(const_fn) == custom_ticks{3});
    REQUIRE(esp::benchmark::measure<mock_tick_clock>(tick_once) == custom_ticks{2});
    REQUIRE(esp::benchmark::run<mock_tick_clock>({1, 2}, tick_once).total == 4);
}

TEST_CASE("floating-point and aggregate workloads compile and produce expected values",
          "[benchmark]") {
    struct large_value {
        std::uint64_t words[4];
    };
    float f_acc = 1.5F;
    double d_acc = 2.5;
    large_value last_agg{};
    mock_tick_clock::current = 0;
    mock_single_core_instruction_clock::current = 0;
    const auto f_delta = esp::benchmark::measure<mock_wall_with_single_core_instructions>([&] {
        mock_tick_clock::current += 5;
        mock_single_core_instruction_clock::current += 12;
        f_acc = f_acc * 1.25F + 0.5F;
        return f_acc;
    });
    REQUIRE(f_delta.elapsed == custom_ticks{5});
    REQUIRE(f_delta.retired == instructions{12});
    REQUIRE(f_acc == Approx(2.375F));

    const auto d_result = esp::benchmark::run<mock_tick_clock>({1, 2}, [&] {
        mock_tick_clock::current += 3;
        d_acc = d_acc * 2.0 + 0.5;
        return d_acc;
    });
    REQUIRE(d_result.total == 6);
    REQUIRE(d_acc == Approx(23.5));

    const auto agg_result = esp::benchmark::run<mock_tick_clock>({0, 2, timing_mode::batch}, [&] {
        mock_tick_clock::current += 4;
        last_agg = {{1, 2, 3, ++last_agg.words[3]}};
        return last_agg;
    });
    REQUIRE(agg_result.total == 8);
    REQUIRE(last_agg.words[3] == 2);
}

} // namespace
