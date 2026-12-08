// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory_resource>
#include <new>
#include <utility>
#include <vector>

#ifdef ESP_PLATFORM
#include "esp_memory_resource.hpp"
#include "sdkconfig.h"
#endif

namespace esp::memory {

enum class pool_failure_reason : uint8_t { exhausted, unsupported_request, upstream_allocation };

struct pool_failure {
    pool_failure_reason reason;
    std::size_t bytes;
    std::size_t alignment;
};

using pool_failure_handler = void (*)(const pool_failure&);

enum class block_size : std::size_t {};
enum class number_of_blocks : std::size_t {};

[[noreturn]] inline void allocation_failure(const pool_failure& /*failure*/) {
    throw std::bad_alloc{};
}

namespace detail {
class pool_metadata_base {
protected:
    auto metadata_resource() noexcept -> std::pmr::memory_resource* {
#ifdef ESP_PLATFORM
        return &metadata_;
#else
        return std::pmr::new_delete_resource();
#endif
    }

private:
#ifdef ESP_PLATFORM
    resource metadata_{capabilities::internal | capabilities::addressable_8bit};
#endif
};
} // namespace detail

class block_pool_resource final : private detail::pool_metadata_base,
                                  public std::pmr::memory_resource {
#if !defined(ESP_PLATFORM) || !CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
#endif
    [[noreturn]] static void invoke_failure(pool_failure_handler failure,
                                            const pool_failure& details) {
        failure(details);
        std::abort(); // A user failure handler must not return.
    }
    static constexpr std::uint32_t all_available(std::size_t count) noexcept {
        return std::numeric_limits<std::uint32_t>::max() >> (32 - count);
    }
    static auto make_blocks(number_of_blocks count, std::pmr::memory_resource* metadata,
                            block_size size, std::size_t alignment, pool_failure_handler failure)
        -> std::pmr::vector<std::byte*> {
        try {
            return std::pmr::vector<std::byte*>(std::to_underlying(count), metadata);
        } catch (const std::bad_alloc&) {
            invoke_failure(failure, {pool_failure_reason::upstream_allocation,
                                     std::to_underlying(size), alignment});
        }
    }
    static auto make_available(std::pmr::memory_resource* metadata, block_size size,
                               std::size_t alignment, pool_failure_handler failure)
        -> std::pmr::vector<std::atomic<std::uint32_t>> {
        try {
            return std::pmr::vector<std::atomic<std::uint32_t>>(1, metadata);
        } catch (const std::bad_alloc&) {
            invoke_failure(failure, {pool_failure_reason::upstream_allocation,
                                     std::to_underlying(size), alignment});
        }
    }
#ifdef ESP_PLATFORM
    static std::size_t pool_alignment(block_size size, std::size_t requested,
                                      const resource& source, pool_failure_handler failure) {
        try {
            return std::max(requested, source.minimum_alignment());
        } catch (const std::bad_alloc&) {
            invoke_failure(failure, {pool_failure_reason::upstream_allocation,
                                     std::to_underlying(size), requested});
        }
    }
#endif

public:
#ifdef ESP_PLATFORM
    block_pool_resource(block_size size, number_of_blocks count, resource& source,
                        pool_failure_handler failure = allocation_failure)
        pre(std::to_underlying(size) > 0)
            pre(std::to_underlying(count) > 0 && std::to_underlying(count) <= 32)
                pre(failure != nullptr)
        : block_pool_resource(size, count, alignof(std::max_align_t), source, failure) {}

    block_pool_resource(block_size size, number_of_blocks count, std::size_t alignment,
                        resource& source, pool_failure_handler failure = allocation_failure)
        pre(std::to_underlying(size) > 0)
            pre(std::to_underlying(count) > 0 && std::to_underlying(count) <= 32)
                pre(std::has_single_bit(alignment)) pre(failure != nullptr)
        : block_pool_resource(size, count, pool_alignment(size, alignment, source, failure),
                              static_cast<std::pmr::memory_resource&>(source), failure) {}
#endif

    block_pool_resource(block_size size, number_of_blocks count, std::size_t alignment,
                        std::pmr::memory_resource& upstream,
                        pool_failure_handler failure = allocation_failure)
        pre(std::to_underlying(size) > 0)
            pre(std::to_underlying(count) > 0 && std::to_underlying(count) <= 32)
                pre(std::has_single_bit(alignment)) pre(failure != nullptr)
        : upstream_(upstream), block_bytes_(std::to_underlying(size)), alignment_(alignment),
          failure_(failure),
          blocks_(make_blocks(count, metadata_resource(), size, alignment_, failure_)),
          available_(make_available(metadata_resource(), size, alignment_, failure_)) {
        try {
            allocate_blocks();
        } catch (...) {
            release_blocks();
            throw;
        }
        available_.front().store(all_available(blocks_.size()), std::memory_order_relaxed);
    }
    ~block_pool_resource() override {
        contract_assert(available_.front().load(std::memory_order_acquire) ==
                        all_available(blocks_.size()));
        release_blocks();
    }
    block_pool_resource(const block_pool_resource&) = delete;
    block_pool_resource& operator=(const block_pool_resource&) = delete;

private:
    [[noreturn]] void fail(const pool_failure& details) { invoke_failure(failure_, details); }
    void allocate_blocks() {
        for (auto& block : blocks_) {
            block = allocate_block();
        }
    }
    void release_blocks() {
        for (auto* block : blocks_) {
            if (block != nullptr) {
                upstream_.deallocate(block, block_bytes_, alignment_);
            }
        }
    }
    auto allocate_block() -> std::byte* {
        try {
            return static_cast<std::byte*>(upstream_.allocate(block_bytes_, alignment_));
        } catch (const std::bad_alloc&) {
            fail({pool_failure_reason::upstream_allocation, block_bytes_, alignment_});
        }
    }
    auto claim() noexcept -> std::byte* {
        auto mask = available_.front().load(std::memory_order_relaxed);
        while (mask != 0) {
            const auto index = std::countr_zero(mask);
            const auto bit = std::uint32_t{1} << index;
            if (available_.front().compare_exchange_weak(
                    mask, mask & ~bit, std::memory_order_acquire, std::memory_order_relaxed)) {
                return blocks_[static_cast<std::size_t>(index)];
            }
        }
        return nullptr;
    }
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        contract_assert(std::has_single_bit(alignment));
        if (bytes > block_bytes_ || alignment > alignment_) {
            fail({pool_failure_reason::unsupported_request, bytes, alignment});
        }
        if (auto* pointer = claim(); pointer != nullptr) {
            return pointer;
        }
        fail({pool_failure_reason::exhausted, bytes, alignment});
    }
    // The parameter types and order are fixed by std::pmr::memory_resource.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    void do_deallocate(void* pointer, [[maybe_unused]] std::size_t bytes,
                       [[maybe_unused]] std::size_t alignment) noexcept override {
        const auto block = std::find(blocks_.begin(), blocks_.end(), pointer);
        contract_assert(block != blocks_.end());
        const auto index = static_cast<std::size_t>(block - blocks_.begin());
        const auto bit = std::uint32_t{1} << index;
        const auto previous = available_.front().fetch_or(bit, std::memory_order_release);
        contract_assert((previous & bit) == 0);
    }
    bool do_is_equal(const memory_resource& other) const noexcept override {
        return this == &other;
    }

    std::pmr::memory_resource& upstream_;
    std::size_t block_bytes_, alignment_;
    pool_failure_handler failure_;
    std::pmr::vector<std::byte*> blocks_;
    std::pmr::vector<std::atomic<std::uint32_t>> available_;
};
} // namespace esp::memory
