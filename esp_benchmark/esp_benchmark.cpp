// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include "esp_benchmark.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <string>

#if defined(ESP_PLATFORM) && !(defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

namespace esp::benchmark {

namespace {

struct column_widths {
    std::size_t total;
    std::size_t avg;
    std::size_t stddev;
    std::size_t min;
    std::size_t p50;
    std::size_t p95;
    std::size_t max;
};

[[nodiscard]] std::string column_label(std::string_view prefix, std::string_view unit) {
    if (unit.empty()) {
        return std::string{prefix};
    }
    return std::format("{} {}", prefix, unit);
}

[[nodiscard]] std::string format_ratio(const result& measurement, double baseline_average) {
    if (baseline_average <= 0.0 || measurement.measured_iterations == 0) {
        return "-";
    }
    return std::format("{:.2f}x", measurement.average() / baseline_average);
}

[[nodiscard]] double find_baseline_average(std::span<const entry> rows,
                                           std::string_view baseline_name) noexcept {
    if (baseline_name.empty()) {
        return 0.0;
    }
    const auto match = std::ranges::find(rows, baseline_name, &entry::name);
    if (match == rows.end()) {
        return 0.0;
    }
    return match->measurement.average();
}

[[nodiscard]] column_widths append_header(std::string& buffer, std::string_view unit) {
    const auto total_col = column_label("total", unit);
    const auto avg_col = column_label("avg", unit);
    const auto stddev_col = column_label("stddev", unit);
    const auto min_col = column_label("min", unit);
    const auto p50_col = column_label("p50", unit);
    const auto p95_col = column_label("p95", unit);
    const auto max_col = column_label("max", unit);

    const column_widths widths{
        .total = std::max<std::size_t>(14, total_col.size()),
        .avg = std::max<std::size_t>(12, avg_col.size()),
        .stddev = std::max<std::size_t>(12, stddev_col.size()),
        .min = std::max<std::size_t>(10, min_col.size()),
        .p50 = std::max<std::size_t>(10, p50_col.size()),
        .p95 = std::max<std::size_t>(10, p95_col.size()),
        .max = std::max<std::size_t>(10, max_col.size()),
    };

    std::format_to(
        std::back_inserter(buffer),
        "{:<36} {:>8} {:>10} {:>{}} {:>{}} {:>8} {:>{}} {:>{}} {:>{}} {:>{}} {:>{}} {:>12} {:>7}\n"
        "{:<36} {:>8} {:>10} {:>{}} {:>{}} {:>8} {:>{}} {:>{}} {:>{}} {:>{}} {:>{}} {:>12} {:>7}",
        "benchmark", "warmup", "iters", total_col, widths.total, avg_col, widths.avg, "rel",
        stddev_col, widths.stddev, min_col, widths.min, p50_col, widths.p50, p95_col, widths.p95,
        max_col, widths.max, "avg inst", "ipc", std::string(36, '-'), std::string(8, '-'),
        std::string(10, '-'), std::string(widths.total, '-'), widths.total,
        std::string(widths.avg, '-'), widths.avg, std::string(8, '-'),
        std::string(widths.stddev, '-'), widths.stddev, std::string(widths.min, '-'), widths.min,
        std::string(widths.p50, '-'), widths.p50, std::string(widths.p95, '-'), widths.p95,
        std::string(widths.max, '-'), widths.max, std::string(12, '-'), std::string(7, '-'));
    return widths;
}

void append_row(std::string& buffer, const entry& row, double baseline_average,
                const column_widths& widths) {
    const auto& measurement = row.measurement;
    const auto average = measurement.average();
    auto out = std::back_inserter(buffer);
    std::format_to(out, "\n{:<36} {:>8} {:>10} {:>{}} {:>{}.2f} {:>8}", row.name,
                   measurement.warmup_iterations, measurement.measured_iterations,
                   measurement.total, widths.total, average, widths.avg,
                   format_ratio(measurement, baseline_average));
    if (measurement.has_samples()) {
        const auto stats = measurement.summary();
        std::format_to(out, " {:>{}.2f} {:>{}} {:>{}.2f} {:>{}.2f} {:>{}}",
                       stats.standard_deviation, widths.stddev, measurement.min, widths.min,
                       stats.median, widths.p50, stats.p95, widths.p95, measurement.max,
                       widths.max);
    } else {
        std::format_to(out, " {:>{}} {:>{}} {:>{}} {:>{}} {:>{}}", "-", widths.stddev, "-",
                       widths.min, "-", widths.p50, "-", widths.p95, "-", widths.max);
    }
    if (measurement.has_instructions) {
        if (measurement.unit == "cyc") {
            std::format_to(out, " {:>12.2f} {:>7.2f}", measurement.average_instructions(),
                           measurement.instructions_per_cycle());
        } else {
            std::format_to(out, " {:>12.2f} {:>7}", measurement.average_instructions(), "-");
        }
    } else {
        std::format_to(out, " {:>12} {:>7}", "-", "-");
    }
}

} // namespace

namespace detail {

bool is_single_core_context() noexcept {
#if defined(ESP_PLATFORM) && !(defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX) &&     \
    !(defined(CONFIG_FREERTOS_UNICORE) && CONFIG_FREERTOS_UNICORE)
    return xPortInIsrContext() != 0 || xTaskGetCoreID(nullptr) != tskNO_AFFINITY;
#else
    return true;
#endif
}

int current_core_id() noexcept {
#if defined(ESP_PLATFORM) && !(defined(CONFIG_IDF_TARGET_LINUX) && CONFIG_IDF_TARGET_LINUX)
    return xPortGetCoreID();
#else
    return 0;
#endif
}

std::string format_table(const table& view) {
    if (view.rows.empty()) {
        return {};
    }
    const std::string_view unit = view.rows.front().measurement.unit;
    for (const auto& row : view.rows) {
        if (row.measurement.unit != unit) {
            throw std::format_error("benchmark table requires matching units");
        }
    }
    std::string rendered;
    const auto widths = append_header(rendered, unit);
    const double baseline_average = find_baseline_average(view.rows, view.baseline_name);
    for (const auto& row : view.rows) {
        append_row(rendered, row, baseline_average, widths);
    }
    return rendered;
}

} // namespace detail

} // namespace esp::benchmark
