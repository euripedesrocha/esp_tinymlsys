# SPDX-FileCopyrightText: 2026 Euripedes Rocha
# SPDX-License-Identifier: Apache-2.0

idf_component_get_property(original_component_dir esp_hal_timg COMPONENT_OVERRIDEN_DIR)

idf_component_register(
    INCLUDE_DIRS "include" "${original_component_dir}/include"
    REQUIRES hal soc
)
