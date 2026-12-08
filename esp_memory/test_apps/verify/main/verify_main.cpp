// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include <contracts>
#include <cstddef>
#include <cstdlib>
#include <memory_resource>
#include <vector>

#include "esp_memory_block_pool_resource.hpp"
#include "esp_memory_resource.hpp"

void handle_contract_violation(const std::contracts::contract_violation& /*violation*/) noexcept {
    std::abort();
}

extern "C" void app_main(void) {
    using esp::memory::accelerator_capabilities;
    using esp::memory::accelerator_resource;
    using esp::memory::block_pool_resource;
    using esp::memory::block_size;
    using esp::memory::capabilities;
    using esp::memory::number_of_blocks;

    auto caps = capabilities::dma | capabilities::internal;
    caps |= accelerator_capabilities();

    accelerator_resource resource(caps);
    std::pmr::vector<std::byte> buffer(&resource);
    buffer.resize(32);

    block_pool_resource pool{block_size{64}, number_of_blocks{2}, resource};
    auto* block = pool.allocate(32, alignof(std::max_align_t));
    pool.deallocate(block, 32, alignof(std::max_align_t));
}
